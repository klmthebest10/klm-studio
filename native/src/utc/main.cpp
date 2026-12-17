// UTC Acara (native C++) — server grafis acara untuk vMix / OBS
//   /utc  panel kontrol     /utc/overlay  overlay 1920x1080 transparan     /utc/events  SSE
//   /utc/api/info|state|presets|upload|upload-video|oc/end|uploads/*|sw*|klm/cmd|klm/status
#include <atomic>
#include <condition_variable>
#include <regex>
#include <thread>
#include "../core/app.hpp"

using namespace klm;

static const char* VMIX_TRANS[] = {"Fade", "Merge", "Wipe", "Slide", "Fly", "CrossZoom", "FlyRotate", "Cube", "CubeZoom", "VerticalWipe", "VerticalSlide", "Zoom", "Stinger1", "Stinger2"};
struct Quality { int w; double q; int obsq; };
static Quality quality_of(const std::string& n) { if (n == "hemat") return {480, 0.5, 45}; if (n == "tajam") return {1280, 0.8, 80}; return {854, 0.65, 60}; }
static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool is_local_host(const std::string& h) {
  if (starts_with(h, "127.") || h == "localhost" || h == "::1") return true;
  for (auto& i : local_ips()) if (i.address == h) return true;
  return false;
}

// ======================= Switcher (vMix / OBS) =======================
class Switcher {
 public:
  Switcher(std::string dataDir, std::function<void(const json&)> onStatus) : dir_(std::move(dataDir)), on_status_(std::move(onStatus)) {
    C = {{"type", "vmix"}, {"obs", {{"host", "127.0.0.1"}, {"port", 4455}, {"password", ""}}}, {"vmix", {{"host", "127.0.0.1"}, {"port", 8088}}}, {"quality", "hemat"}, {"fps", 4}, {"trans", "Fade"}, {"dur", 500}};
    std::string s;
    if (read_file(path_join(dir_, "switcher.json"), s)) {
      json j = json::parse(s, nullptr, false);
      if (j.is_object()) { for (auto& [k, v] : j.items()) if (k != "obs" && k != "vmix") C[k] = v; if (j.contains("obs")) C["obs"].update(j["obs"]); if (j.contains("vmix")) C["vmix"].update(j["vmix"]); }
    }
    if (C["type"] == "klm") C["type"] = "vmix";
    start();
  }
  ~Switcher() { stop(); }

  json status() { std::lock_guard<std::mutex> l(mu_); return S; }
  json public_config() {
    std::lock_guard<std::mutex> l(mu_);
    return {{"type", C["type"]}, {"obs", {{"host", C["obs"]["host"]}, {"port", C["obs"]["port"]}, {"hasPass", !C["obs"].value("password", "").empty()}}}, {"vmix", {{"host", C["vmix"]["host"]}, {"port", C["vmix"]["port"]}}},
            {"quality", C["quality"]}, {"fps", C["fps"]}, {"trans", C["trans"]}, {"dur", C["dur"]}};
  }
  json set_config(const json& b) {
    bool restart = b.value("reconnect", false);
    {
      std::lock_guard<std::mutex> l(mu_);
      std::string t = b.value("type", "");
      if (!t.empty() && t != C["type"].get<std::string>() && (t == "obs" || t == "vmix" || t == "none" || t == "klm")) { C["type"] = t == "klm" ? "vmix" : t; restart = true; }
      if (b.contains("obs") && b["obs"].is_object()) {
        auto& o = b["obs"];
        if (!o.value("host", "").empty()) C["obs"]["host"] = o["host"];
        if (o.contains("port")) { int p = o["port"].is_number() ? o["port"].get<int>() : std::atoi(o["port"].get<std::string>().c_str()); if (p) C["obs"]["port"] = p; }
        if (!o.value("password", "").empty()) C["obs"]["password"] = o["password"];
        else if (o.contains("password") && o.value("clearPass", false)) C["obs"]["password"] = "";
      }
      if (b.contains("vmix") && b["vmix"].is_object()) {
        auto& o = b["vmix"];
        if (!o.value("host", "").empty()) C["vmix"]["host"] = o["host"];
        if (o.contains("port")) { int p = o["port"].is_number() ? o["port"].get<int>() : std::atoi(o["port"].get<std::string>().c_str()); if (p) C["vmix"]["port"] = p; }
      }
      std::string q = b.value("quality", ""); if (q == "hemat" || q == "normal" || q == "tajam") C["quality"] = q;
      if (b.contains("fps") && b["fps"].is_number()) C["fps"] = std::max(1, std::min(25, b["fps"].get<int>()));
      if (b.contains("trans") && b["trans"].is_string()) C["trans"] = b["trans"];
      if (b.contains("dur") && b["dur"].is_number()) C["dur"] = std::max(0, std::min(20000, b["dur"].get<int>()));
      write_file(path_join(dir_, "switcher.json"), C.dump(1));
    }
    if (restart) start(); else emit();
    return public_config();
  }

  void command(const json& c) {
    std::string type;
    { std::lock_guard<std::mutex> l(mu_);
      type = C["type"];
      if (type == "none") throw std::runtime_error("Switcher tidak dipakai");
      if (!S.value("connected", false)) throw std::runtime_error(S.value("error", "").empty() ? "Switcher belum terhubung" : S.value("error", ""));
      if (c.contains("trans") && c["trans"].is_string()) C["trans"] = c["trans"];
      if (c.contains("dur") && c["dur"].is_number()) C["dur"] = c["dur"];
    }
    std::string act = c.value("act", ""), id = c.value("id", "");
    if (type == "vmix") {
      std::string tr, dur; { std::lock_guard<std::mutex> l(mu_); tr = C.value("trans", "Fade"); dur = std::to_string(C.value("dur", 500)); }
      if (act == "preview") vfn("PreviewInput", {{"Input", id}});
      else if (act == "program") vfn(tr, {{"Input", id}, {"Duration", dur}});
      else if (act == "take") vfn(tr, {{"Duration", dur}});
      else if (act == "cut") vfn("Cut", {});
      else if (act == "ftb") vfn("FadeToBlack", {});
      else throw std::runtime_error("Perintah tidak dikenal");
      poke_ = true;
      return;
    }
    if (type == "obs") obs_cmd(c);
  }

  // gambar monitor Preview/Program (long-poll)
  struct Frame { int seq = 0; std::string buf; int64_t at = 0; bool busy = false; };
  bool frame(const std::string& ch, int since, std::string& out, int& seq) {
    if (ch != "pvw" && ch != "pgm") { sleep_ms(800); return false; }
    { std::lock_guard<std::mutex> l(mu_); if (!S.value("connected", false) || C["type"] == "none") { sleep_ms(800); return false; } }
    Frame* f; int fps; bool vm;
    { std::lock_guard<std::mutex> l(fmu_); f = &frames_[ch]; }
    { std::lock_guard<std::mutex> l(mu_); fps = C.value("fps", 12); vm = C["type"] == "vmix"; }
    { std::lock_guard<std::mutex> l(fmu_); if (!f->buf.empty() && f->seq > since && now_ms() - f->at < 1500) { out = f->buf; seq = f->seq; return true; } }
    // gambar monitor panel diambil dari vMix/OBS — terlalu sering membuat vMix/OBS ikut tersendat
    // (vMix menulis JPEG penuh tiap SnapshotInput, OBS menunggu GPU tiap GetSourceScreenshot) → dibatasi ketat
    int gap = 1000 / std::max(1, std::min(vm ? 2 : 5, fps));
    int64_t wait; { std::lock_guard<std::mutex> l(fmu_); wait = f->at + gap - now_ms(); }
    if (wait > 0) sleep_ms((int)wait);
    bool mine = false;
    { std::lock_guard<std::mutex> l(fmu_); if (!f->buf.empty() && f->seq > since) { out = f->buf; seq = f->seq; return true; } if (!f->busy) { f->busy = true; mine = true; } }
    if (mine) {
      std::string b; try { b = shot(ch, ""); } catch (...) {}
      std::lock_guard<std::mutex> l(fmu_);
      if (!b.empty()) { f->seq++; f->buf = b; }
      f->at = now_ms(); f->busy = false;
    } else { for (int i = 0; i < 50; i++) { { std::lock_guard<std::mutex> l(fmu_); if (!f->busy) break; } sleep_ms(20); } }
    std::lock_guard<std::mutex> l(fmu_);
    if (f->buf.empty() || f->seq <= since) { return false; }
    out = f->buf; seq = f->seq; return true;
  }
  struct Thumb { std::string v, buf; int64_t at = 0; };
  bool thumb(const std::string& id, std::string& out, std::string& v) {
    if (id.empty()) return false;
    { std::lock_guard<std::mutex> l(mu_); if (!S.value("connected", false)) return false; }
    { std::lock_guard<std::mutex> l(fmu_); auto it = thumbs_.find(id); if (it != thumbs_.end() && now_ms() - it->second.at < 15000) { out = it->second.buf; v = it->second.v; return true; } }
    std::string b; try { b = shot("", id); } catch (...) {}
    std::lock_guard<std::mutex> l(fmu_);
    if (!b.empty()) thumbs_[id] = {hex(sha256_raw(b)).substr(0, 10), b, now_ms()};
    auto it = thumbs_.find(id); if (it == thumbs_.end()) return false;
    out = it->second.buf; v = it->second.v; return true;
  }

 private:
  void blank() {
    S = {{"type", C["type"]}, {"connected", false}, {"error", ""}, {"version", ""}, {"inputs", json::array()}, {"transitions", json::array()}, {"trans", C["trans"]}, {"dur", C["dur"]}, {"preview", ""}, {"program", ""}, {"snap", false}, {"studio", false}};
  }
  void emit() {
    json snap;
    { std::lock_guard<std::mutex> l(mu_); S["type"] = C["type"]; S["trans"] = C["trans"]; S["dur"] = C["dur"]; snap = S; }
    std::string j = snap.dump();
    { std::lock_guard<std::mutex> l(emu_); if (j == last_) return; last_ = j; }
    on_status_(snap);
  }
  void stop() {
    run_ = false; gen_++;
    if (obs_) { obs_->close(); }
    if (th_.joinable()) th_.join();
    obs_.reset();
  }
  void start() {
    stop();
    { std::lock_guard<std::mutex> l(mu_); blank(); }
    { std::lock_guard<std::mutex> l(fmu_); frames_.clear(); thumbs_.clear(); }
    run_ = true;
    std::string t; { std::lock_guard<std::mutex> l(mu_); t = C["type"]; }
    if (t == "vmix") th_ = std::thread(&Switcher::vmix_loop, this);
    else if (t == "obs") th_ = std::thread(&Switcher::obs_loop, this);
    emit();
  }

  // ---------- vMix ----------
  std::string vhost() { std::lock_guard<std::mutex> l(mu_); return C["vmix"].value("host", "127.0.0.1"); }
  int vport() { std::lock_guard<std::mutex> l(mu_); return C["vmix"].value("port", 8088); }
  std::string vfn(const std::string& name, const std::vector<std::pair<std::string, std::string>>& p) {
    std::string q = "?Function=" + url_encode(name);
    for (auto& kv : p) q += "&" + kv.first + "=" + url_encode(kv.second);
    auto r = vmix_get(vhost(), vport(), q, 2500);
    if (r.status == 0) throw std::runtime_error("vMix tidak menjawab");
    if (r.status >= 400) throw std::runtime_error("vMix: " + std::to_string(r.status));
    return r.body;
  }
  void vmix_loop() {
    int fails = 0;
    static const std::regex re_in("<input\\s+([^>]*?)(?:/>|>([\\s\\S]*?)</input>)"), re_at("(\\w+)=\"([^\"]*)\"");
    while (run_) {
      auto r = vmix_get(vhost(), vport(), "", 2500);
      bool ok = r.status > 0 && r.status < 400;
      {
        std::lock_guard<std::mutex> l(mu_);
        if (ok) {
          const std::string& x = r.body;
          json inputs = json::array();
          for (auto it = std::sregex_iterator(x.begin(), x.end(), re_in); it != std::sregex_iterator(); ++it) {
            std::string attrs = (*it)[1]; std::map<std::string, std::string> at;
            for (auto a = std::sregex_iterator(attrs.begin(), attrs.end(), re_at); a != std::sregex_iterator(); ++a) at[(*a)[1]] = xml_unescape((*a)[2]);
            if (at.count("key") && at.count("number")) {
              std::string nm = at.count("title") && !at["title"].empty() ? at["title"] : (at.count("shortTitle") ? at["shortTitle"] : "Input " + at["number"]);
              inputs.push_back({{"id", at["key"]}, {"name", nm}, {"num", std::atoi(at["number"].c_str())}});
            }
          }
          auto tagv = [&](const std::string& n) { size_t a = x.find("<" + n + ">"); if (a == std::string::npos) return std::string(); a += n.size() + 2; size_t b = x.find("</" + n + ">", a); return b == std::string::npos ? std::string() : xml_unescape(x.substr(a, b - a)); };
          auto byNum = [&](const std::string& n) { int k = std::atoi(n.c_str()); for (auto& i : inputs) if (i["num"] == k) return i["id"].get<std::string>(); return std::string(); };
          S["connected"] = true; S["error"] = "";
          std::string ed = tagv("edition"); S["version"] = "vMix " + tagv("version") + (ed.empty() ? "" : " " + ed);
          S["inputs"] = inputs; S["program"] = byNum(tagv("active")); S["preview"] = byNum(tagv("preview"));
          json tr = json::array(); for (auto t : VMIX_TRANS) tr.push_back(t); S["transitions"] = tr;
          bool known = false; for (auto t : VMIX_TRANS) if (C.value("trans", "") == t) known = true; if (!known) C["trans"] = "Fade";
          S["snap"] = is_local_host(C["vmix"].value("host", "127.0.0.1"));
          fails = 0;
        } else {
          fails++;
          S["connected"] = false;
          S["error"] = "Tidak terhubung ke vMix (" + C["vmix"].value("host", "127.0.0.1") + ":" + std::to_string(C["vmix"].value("port", 8088)) + ") — aktifkan Settings → Web Controller";
        }
      }
      emit();
      int wait = ok ? 500 : std::min(5000, 1000 * fails);
      for (int t = 0; t < wait && run_ && !poke_; t += 20) sleep_ms(20);
      if (poke_) { poke_ = false; sleep_ms(120); }
    }
  }
  std::string vmix_shot(const std::string& ch, const std::string& id) {
    std::string key;
    { std::lock_guard<std::mutex> l(mu_); if (!S.value("snap", false)) return ""; key = !id.empty() ? id : S.value(ch == "pgm" ? "program" : "preview", ""); }
    if (key.empty()) return "";
    std::string dir = path_join(temp_dir(), "klm-utc-vmix"); make_dirs(dir);
    std::string clean; for (char c : key) if (isalnum((unsigned char)c) || c == '-' || c == '_') clean += c;
    std::string f = path_join(dir, (id.empty() ? ch + "_" : std::string("t_")) + clean + ".jpg");
    remove_file(f);
    vfn("SnapshotInput", {{"Input", key}, {"Value", f}});
    for (int i = 0; i < 20; i++) {
      sleep_ms(60);
      std::string b; if (read_file(f, b) && b.size() > 100 && (uint8_t)b.back() == 0xd9) return b;
    }
    return "";
  }

  // ---------- OBS ----------
  void obs_loop() {
    while (run_) {
      std::string host, pass; int port;
      { std::lock_guard<std::mutex> l(mu_); host = C["obs"].value("host", "127.0.0.1"); port = C["obs"].value("port", 4455); pass = C["obs"].value("password", ""); }
      auto o = std::make_shared<ObsClient>();
      std::atomic<bool> closed{false};
      o->on_event = [this](const std::string& e, const json& d) { obs_event(e, d); };
      o->on_close = [&closed](int) { closed = true; };
      std::string err; bool np = false;
      if (o->open(host, port, pass, 1 | 4 | 16 | 1024, err, np)) {
        { std::lock_guard<std::mutex> l(mu_); obs_ = o; S["connected"] = true; S["error"] = ""; S["snap"] = true; S["version"] = "OBS WebSocket " + o->obs_ws_version; }
        try { auto v = o->request("GetVersion"); std::lock_guard<std::mutex> l(mu_); S["version"] = "OBS " + v.value("obsVersion", ""); } catch (...) {}
        obs_refresh();
        while (run_ && !closed && o->alive()) sleep_ms(100);
        { std::lock_guard<std::mutex> l(mu_); obs_.reset(); S["connected"] = false; if (run_) S["error"] = "OBS terputus — mencoba lagi…"; }
        emit();
      } else {
        { std::lock_guard<std::mutex> l(mu_); S["connected"] = false; S["error"] = np ? err : "Tidak terhubung ke OBS (" + host + ":" + std::to_string(port) + ") — " + err; }
        emit();
      }
      for (int t = 0; t < 3000 && run_; t += 50) sleep_ms(50);
    }
  }
  std::shared_ptr<ObsClient> obs() { std::lock_guard<std::mutex> l(mu_); return obs_; }
  json oreq(const std::string& t, const json& d = json::object(), int to = 4000) { auto o = obs(); if (!o) throw std::runtime_error("OBS belum terhubung"); return o->request(t, d, to); }
  void obs_refresh() {
    try {
      json sl = oreq("GetSceneList"), sm = oreq("GetStudioModeEnabled"), tl = oreq("GetSceneTransitionList");
      std::lock_guard<std::mutex> l(mu_);
      std::vector<json> scenes; if (sl.contains("scenes")) for (auto& s : sl["scenes"]) scenes.push_back(s);
      std::sort(scenes.begin(), scenes.end(), [](const json& a, const json& b) { return a.value("sceneIndex", 0) > b.value("sceneIndex", 0); });
      json inputs = json::array(); int i = 1; for (auto& s : scenes) inputs.push_back({{"id", s.value("sceneName", "")}, {"name", s.value("sceneName", "")}, {"num", i++}});
      S["inputs"] = inputs; S["studio"] = sm.value("studioModeEnabled", false);
      S["program"] = sl.value("currentProgramSceneName", "");
      if (S["studio"].get<bool>()) S["preview"] = sl.value("currentPreviewSceneName", "");
      else {
        bool has = false; for (auto& x : inputs) if (x["id"] == pvw_) has = true;
        if (!has) { pvw_ = ""; for (auto& x : inputs) if (x["id"] != S["program"]) { pvw_ = x["id"]; break; } }
        S["preview"] = pvw_;
      }
      json tr = json::array(); if (tl.contains("transitions")) for (auto& t : tl["transitions"]) tr.push_back(t.value("transitionName", ""));
      S["transitions"] = tr;
      bool known = false; for (auto& t : tr) if (t == C["trans"]) known = true;
      if (!known) C["trans"] = tl.value("currentSceneTransitionName", tr.empty() ? std::string("Fade") : tr[0].get<std::string>());
    } catch (...) {}
    emit();
  }
  void obs_event(const std::string& e, const json& d) {
    if (e == "CurrentProgramSceneChanged") { { std::lock_guard<std::mutex> l(mu_); S["program"] = d.value("sceneName", ""); } emit(); }
    else if (e == "CurrentPreviewSceneChanged") { bool st; { std::lock_guard<std::mutex> l(mu_); st = S.value("studio", false); if (st) S["preview"] = d.value("sceneName", ""); } if (st) emit(); }
    else if (e == "SceneListChanged" || e == "SceneCreated" || e == "SceneRemoved" || e == "SceneNameChanged" || e == "StudioModeStateChanged" || e == "SceneTransitionCreated" || e == "SceneTransitionRemoved" || e == "SceneTransitionNameChanged") std::thread([this] { obs_refresh(); }).detach();
    else if (e == "ExitStarted") { { std::lock_guard<std::mutex> l(mu_); S["connected"] = false; S["error"] = "OBS ditutup"; } emit(); }
  }
  void obs_cmd(const json& c) {
    std::string act = c.value("act", ""), id = c.value("id", "");
    bool studio; std::string trans; int dur;
    { std::lock_guard<std::mutex> l(mu_); studio = S.value("studio", false); trans = c.value("trans", C.value("trans", "")); dur = c.contains("dur") && c["dur"].is_number() ? c["dur"].get<int>() : C.value("dur", 500); }
    auto setTr = [&] { if (!trans.empty()) { try { oreq("SetCurrentSceneTransition", {{"transitionName", trans}}); } catch (...) {} } if (dur >= 50) { try { oreq("SetCurrentSceneTransitionDuration", {{"transitionDuration", dur}}); } catch (...) {} } };
    if (act == "preview") {
      if (studio) oreq("SetCurrentPreviewScene", {{"sceneName", id}});
      else { { std::lock_guard<std::mutex> l(mu_); pvw_ = id; S["preview"] = id; } emit(); }
      return;
    }
    if (act == "program") {
      setTr();
      if (studio) { oreq("SetCurrentPreviewScene", {{"sceneName", id}}); oreq("TriggerStudioModeTransition"); }
      else { std::string old; { std::lock_guard<std::mutex> l(mu_); old = S.value("program", ""); } oreq("SetCurrentProgramScene", {{"sceneName", id}}); { std::lock_guard<std::mutex> l(mu_); if (pvw_ == id) { pvw_ = old; S["preview"] = old; } } emit(); }
      return;
    }
    if (act == "take" || act == "cut") {
      std::string conf; { std::lock_guard<std::mutex> l(mu_); conf = C.value("trans", ""); }
      if (act == "cut") {
        std::string tr; { std::lock_guard<std::mutex> l(mu_); for (auto& x : S["transitions"]) { std::string s = x; if (lower(s) == "cut" || s == "Potong") { tr = s; break; } } }
        if (!tr.empty()) { try { oreq("SetCurrentSceneTransition", {{"transitionName", tr}}); } catch (...) {} }
      } else setTr();
      if (studio) oreq("TriggerStudioModeTransition");
      else {
        std::string pv, old; { std::lock_guard<std::mutex> l(mu_); pv = S.value("preview", ""); old = S.value("program", ""); }
        if (pv.empty()) throw std::runtime_error("Pilih scene Preview dulu");
        oreq("SetCurrentProgramScene", {{"sceneName", pv}});
        { std::lock_guard<std::mutex> l(mu_); pvw_ = old; S["preview"] = old; } emit();
      }
      if (act == "cut" && !conf.empty()) std::thread([this, conf] { sleep_ms(400); try { oreq("SetCurrentSceneTransition", {{"transitionName", conf}}); } catch (...) {} }).detach();
      return;
    }
    if (act == "studio") { oreq("SetStudioModeEnabled", {{"studioModeEnabled", c.value("on", false)}}); return; }
    if (act == "ftb") throw std::runtime_error("OBS tidak punya Fade to Black bawaan");
    throw std::runtime_error("Perintah tidak dikenal");
  }
  std::string obs_shot(const std::string& ch, const std::string& id) {
    std::string name; Quality q;
    { std::lock_guard<std::mutex> l(mu_); name = !id.empty() ? id : S.value(ch == "pgm" ? "program" : "preview", ""); q = quality_of(C.value("quality", "normal")); }
    if (name.empty()) return "";
    json r = oreq("GetSourceScreenshot", {{"sourceName", name}, {"imageFormat", "jpg"}, {"imageWidth", id.empty() ? q.w : 320}, {"imageCompressionQuality", q.obsq}}, 5000);
    std::string d = r.value("imageData", ""); size_t c = d.find("base64,");
    return c == std::string::npos ? "" : b64dec(d.substr(c + 7));
  }
  std::string shot(const std::string& ch, const std::string& id) {
    std::string t; { std::lock_guard<std::mutex> l(mu_); t = C["type"]; }
    if (t == "vmix") return vmix_shot(ch, id);
    if (t == "obs") return obs_shot(ch, id);
    return "";
  }

  std::string dir_;
  std::function<void(const json&)> on_status_;
  std::mutex mu_, emu_, fmu_;
  json C, S;
  std::string last_, pvw_;
  std::thread th_;
  std::atomic<bool> run_{false}, poke_{false};
  std::atomic<int> gen_{0};
  std::shared_ptr<ObsClient> obs_;
  std::map<std::string, Frame> frames_;
  std::map<std::string, Thumb> thumbs_;
};

// ======================= UTC server =======================
struct Utc {
  std::string data, pub, pre, up;
  int port = 0;
  std::mutex mu;
  json state;  // null bila belum ada
  int rev = 0;
  std::atomic<bool> dirty{false};
  SseHub sse, swhub;
  std::unique_ptr<Switcher> sw;

  void init(const std::string& d, const std::string& assets, int p) {
    data = d; pub = path_join(assets, "pub"); pre = path_join(data, "presets"); up = path_join(data, "uploads"); port = p;
    make_dirs(pre); make_dirs(up);
    std::string s;
    if (read_file(path_join(data, "state.json"), s)) { json j = json::parse(strip_bom(s), nullptr, false); if (!j.is_discarded()) state = j; }
    sw = std::make_unique<Switcher>(data, [this](const json& st) { swhub.send("data: " + st.dump() + "\n\n"); });
    std::thread([this] {
      int tick = 0;
      for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (dirty.exchange(false)) { std::string dump; { std::lock_guard<std::mutex> l(mu); dump = state.dump(); } write_file_atomic(path_join(data, "state.json"), dump); }
        if (++tick % 60 == 0) { sse.send(": ka\n\n"); swhub.send(": ka\n\n"); }
      }
    }).detach();
  }
  std::string state_msg(const std::string& from) { std::lock_guard<std::mutex> l(mu); return "data: " + json({{"rev", rev}, {"from", from}, {"state", state}}).dump() + "\n\n"; }
  void changed(const std::string& from) {
    { std::lock_guard<std::mutex> l(mu); rev++; }
    dirty = true;
    sse.send(state_msg(from.empty() ? "server" : from));
  }

  static std::string safe_name(const std::string& s) { std::string o; for (char c : s) if (isalnum((unsigned char)c) || c == '_' || c == '-' || c == ' ') o += c; o = trim(o); return o.substr(0, 60); }
  static std::string base_of(const std::string& name, const std::string& def, size_t max) {
    std::string b = base_name(name); auto d = b.rfind('.'); if (d != std::string::npos) b = b.substr(0, d);
    b = replace_all(safe_name(b), " ", "_"); if (b.empty()) b = def; return b.substr(0, max);
  }

  json status_json() {
    std::lock_guard<std::mutex> l(mu);
    if (state.is_null() || !state.contains("events")) return {{"eventType", ""}, {"visible", json::object()}, {"rev", rev}};
    std::string et = state.value("eventType", "");
    json ev = state["events"].contains(et) ? state["events"][et] : json::object();
    auto act = [&](const std::string& k) -> std::string {
      if (!ev.contains(k) || !ev[k].contains("items")) return "";
      for (auto& x : ev[k]["items"]) if (x.value("id", "") == ev[k].value("activeId", "")) for (auto f : {"name", "title", "place", "label"}) if (x.contains(f) && x[f].is_string() && !x[f].get<std::string>().empty()) return x[f];
      return "";
    };
    json vis = json::object(); for (auto k : {"lt", "tt", "tk", "bug", "loc", "soc"}) vis[k] = ev.contains(k) && ev[k].value("visible", false);
    json lists = {{"lt", json::array()}, {"tt", json::array()}};
    if (ev.contains("lt") && ev["lt"].contains("items")) for (auto& x : ev["lt"]["items"]) lists["lt"].push_back({{"id", x.value("id", "")}, {"label", x.value("label", "")}, {"name", x.value("name", "")}, {"role", x.value("role", "")}});
    if (ev.contains("tt") && ev["tt"].contains("items")) for (auto& x : ev["tt"]["items"]) lists["tt"].push_back({{"id", x.value("id", "")}, {"label", x.value("label", "")}, {"title", x.value("title", "")}});
    json aid = json::object(); for (auto k : {"lt", "tt", "loc", "soc"}) aid[k] = ev.contains(k) ? ev[k].value("activeId", "") : "";
    return {{"eventType", et}, {"eventName", et}, {"visible", vis}, {"active", {{"lt", act("lt")}, {"tt", act("tt")}, {"loc", act("loc")}, {"soc", act("soc")}}}, {"lists", lists}, {"activeId", aid}, {"rev", rev}};
  }

  json klm_cmd(const json& c) {
    static const std::map<std::string, std::string> KEYS = {{"lt", "lt"}, {"lowerthird", "lt"}, {"title", "tt"}, {"tt", "tt"}, {"judul", "tt"}, {"ticker", "tk"}, {"tk", "tk"}, {"runningtext", "tk"}, {"running", "tk"}, {"logo", "bug"}, {"bug", "bug"}, {"loc", "loc"}, {"lokasi", "loc"}, {"soc", "soc"}, {"sosmed", "soc"}, {"social", "soc"}};
    std::string cmd = lower(c.value("cmd", ""));
    if (cmd == "status") return {{"ok", true}, {"status", status_json()}};
    {
      std::lock_guard<std::mutex> l(mu);
      if (state.is_null() || !state.contains("events")) return {{"ok", false}, {"msg", "Buka panel UTC Acara sekali dulu"}};
      std::string et = state.value("eventType", "");
      if (!state["events"].contains(et)) return {{"ok", false}, {"msg", "Acara aktif tidak ada"}};
      json& ev = state["events"][et];
      std::string tg; for (char ch : lower(c.value("target", c.value("Value", "")))) if (ch >= 'a' && ch <= 'z') tg += ch;
      std::string key = KEYS.count(tg) ? KEYS.at(tg) : "";
      auto items = [&](const std::string& k) -> json& { static json empty = json::array(); if (!ev.contains(k) || !ev[k].contains("items")) return empty; return ev[k]["items"]; };
      if (cmd == "show" || cmd == "hide" || cmd == "toggle") {
        if (key.empty() || !ev.contains(key)) return {{"ok", false}, {"msg", "Elemen tidak dikenal (lt/title/ticker/logo/loc/soc)"}};
        bool v = cmd == "toggle" ? !ev[key].value("visible", false) : cmd == "show";
        ev[key]["visible"] = v;
        if (v && (key == "lt" || key == "tt" || key == "loc" || key == "soc") && ev[key].value("activeId", "").empty() && !items(key).empty()) ev[key]["activeId"] = items(key)[0].value("id", "");
      } else if (cmd == "next" || cmd == "prev" || cmd == "previous") {
        std::string k = key.empty() ? "lt" : key; json& it = items(k); if (it.empty()) return {{"ok", false}, {"msg", "Daftar kosong"}};
        int cur = 0; for (size_t i = 0; i < it.size(); i++) if (it[i].value("id", "") == ev[k].value("activeId", "")) cur = (int)i;
        int n = (int)it.size(), i = ((cur + (cmd == "next" ? 1 : -1)) % n + n) % n;
        ev[k]["activeId"] = it[i].value("id", ""); if (c.value("show", false)) ev[k]["visible"] = true;
      } else if (cmd == "select") {
        std::string k = key.empty() ? "lt" : key; std::string q = lower(trim(c.value("name", c.value("Name", ""))));
        json& it = items(k); int found = -1;
        for (size_t i = 0; i < it.size() && found < 0; i++) { if (std::to_string(i + 1) == q) found = (int)i; for (auto f : {"label", "name", "title", "place", "handle"}) if (it[i].contains(f) && it[i][f].is_string() && lower(it[i][f]) == q) found = (int)i; }
        for (size_t i = 0; i < it.size() && found < 0; i++) for (auto f : {"label", "name", "title", "place"}) if (it[i].contains(f) && it[i][f].is_string() && lower(it[i][f]).find(q) != std::string::npos) found = (int)i;
        if (found < 0) return {{"ok", false}, {"msg", "Item \"" + q + "\" tidak ditemukan"}};
        ev[k]["activeId"] = it[found].value("id", ""); ev[k]["visible"] = true;
      } else if (cmd == "settext") {
        std::string k = key.empty() ? "lt" : key; json& it = items(k); if (it.empty()) return {{"ok", false}, {"msg", "Daftar kosong"}};
        json* t = &it[0]; for (auto& x : it) if (x.value("id", "") == ev[k].value("activeId", "")) t = &x;
        (*t)[c.value("field", c.value("Name", "name"))] = c.contains("text") && c["text"].is_string() ? c["text"].get<std::string>() : "";
      } else if (cmd == "hideall") {
        for (auto k : {"lt", "tt", "tk", "bug", "loc", "soc"}) if (ev.contains(k)) ev[k]["visible"] = false;
        if (ev.contains("oc")) { ev["oc"]["active"] = nullptr; ev["oc"]["done"] = false; }
      } else if (cmd == "opening" || cmd == "closing") {
        if (!ev.contains("oc")) return {{"ok", false}, {"msg", "Opening/closing tidak tersedia"}};
        ev["oc"]["active"] = cmd; ev["oc"]["run"] = rand_id(8); ev["oc"]["done"] = false;
      } else if (cmd == "ocoff") {
        if (ev.contains("oc")) { ev["oc"]["active"] = nullptr; ev["oc"]["done"] = false; }
      } else if (cmd == "event") {
        std::string id = lower(c.value("name", c.value("Name", c.value("Value", ""))));
        if (!state["events"].contains(id)) return {{"ok", false}, {"msg", "Jenis acara belum pernah dibuka di panel: " + id}};
        state["eventType"] = id;
      } else if (cmd == "preset") {
        std::string name = safe_name(c.value("name", c.value("Name", c.value("Value", "")))), s;
        if (!read_file(path_join(pre, name + ".json"), s)) return {{"ok", false}, {"msg", "Preset \"" + name + "\" tidak ditemukan"}};
        json p = json::parse(strip_bom(s), nullptr, false);
        if (p.is_discarded() || !p.contains("config") || !p.contains("eventType")) return {{"ok", false}, {"msg", "Preset tidak valid"}};
        for (auto k : {"lt", "tt", "tk", "bug", "loc", "soc"}) if (p["config"].contains(k)) p["config"][k]["visible"] = false;
        if (p["config"].contains("oc")) { p["config"]["oc"]["active"] = nullptr; p["config"]["oc"]["done"] = false; }
        state["eventType"] = p["eventType"]; state["events"][p["eventType"].get<std::string>()] = p["config"];
      } else return {{"ok", false}, {"msg", "Perintah tidak dikenal: " + cmd}};
    }
    changed("klm");
    return {{"ok", true}, {"status", status_json()}};
  }

  bool handle(Request& req, Response& res) {
    const std::string& p = req.path; const std::string& M = req.method;
    if (M == "OPTIONS") { res.status = 204; res.headers["Access-Control-Allow-Methods"] = "GET,POST,DELETE"; res.headers["Access-Control-Allow-Headers"] = "Content-Type"; return true; }
    if (p == "/" || p == "/index.html") { res.status = 302; res.headers["Location"] = "/utc"; return true; }
    if (p == "/overlay") { res.status = 302; res.headers["Location"] = "/utc/overlay" + (req.query_str.empty() ? "" : "?" + req.query_str); return true; }
    if (p == "/favicon.ico") { res.file = path_join(pub, "icons/icon-192.png"); return true; }
    if (starts_with(p, "/uploads/")) { std::string f = safe_join(up, base_name(p.substr(9))); if (f.empty()) res.text("Tidak ditemukan", 404); else { res.file = f; res.headers["Cache-Control"] = "no-cache"; } return true; }
    if (p == "/utc" || p == "/utc/" || p == "/utc/control") { res.file = path_join(pub, "control.html"); res.headers["Cache-Control"] = "no-cache"; return true; }
    if (p == "/utc/overlay") { res.file = path_join(pub, "overlay.html"); res.headers["Cache-Control"] = "no-cache"; return true; }
    if (!starts_with(p, "/utc/")) return false;
    if (!starts_with(p, "/utc/api/") && p != "/utc/events") {
      std::string f = safe_join(pub, p.substr(5));
      if (f.empty() || !file_exists(f)) res.text("Tidak ditemukan", 404); else { res.file = f; res.headers["Cache-Control"] = "no-cache"; }
      return true;
    }
    std::string a = p.substr(4);
    auto bodyJson = [&](size_t lim) { if (!req.read_body(lim)) throw std::runtime_error("Terlalu besar"); json j = json::parse(strip_bom(trim(req.body)).empty() ? "{}" : strip_bom(trim(req.body)), nullptr, false); if (j.is_discarded()) throw std::runtime_error("JSON tidak valid"); return j; };
    try {
      if (a == "/api/info") {
        json ips = json::array(); for (auto& i : local_ips()) ips.push_back(i.address);
        res.json(json({{"app", "UTC KLM Acara"}, {"host", "UTC Acara"}, {"port", port}, {"ips", ips}, {"dataDir", data}, {"imported", json::array()}, {"klm", false}, {"native", true}}).dump()); return true;
      }
      if (a == "/api/state" && M == "GET") { std::lock_guard<std::mutex> l(mu); res.json(json({{"rev", rev}, {"state", state}}).dump()); return true; }
      if (a == "/api/state" && M == "POST") {
        json b = bodyJson(25 << 20);
        if (!b.contains("state") || !b["state"].is_object()) { res.json(R"J({"error":"state kosong"})J", 400); return true; }
        { std::lock_guard<std::mutex> l(mu); state = b["state"]; }
        changed(b.contains("from") && b["from"].is_string() ? b["from"].get<std::string>() : "");
        std::lock_guard<std::mutex> l(mu); res.json(json({{"rev", rev}}).dump()); return true;
      }
      if (a == "/events") { auto c = HttpServer::begin_sse(req, res); c->write("retry: 1500\n" + state_msg("")); sse.add(c); return true; }
      if (a == "/api/sw" && M == "GET") { res.json(json({{"config", sw->public_config()}, {"status", sw->status()}}).dump()); return true; }
      if (a == "/api/sw/config" && M == "POST") { res.json(sw->set_config(bodyJson(1 << 20)).dump()); return true; }
      if (a == "/api/sw/cmd" && M == "POST") {
        json b = bodyJson(1 << 20);
        try { sw->command(b); res.json(R"J({"ok":true})J"); } catch (std::exception& e) { res.json(json({{"ok", false}, {"error", e.what()}}).dump()); }
        return true;
      }
      if (a == "/api/sw/events") { auto c = HttpServer::begin_sse(req, res); c->write("retry: 1500\ndata: " + sw->status().dump() + "\n\n"); swhub.add(c); return true; }
      if (starts_with(a, "/api/sw/frame/")) {
        std::string buf; int seq = 0;
        if (!sw->frame(a.substr(14), std::atoi(req.q("since").c_str()), buf, seq)) { res.status = 204; return true; }
        res.status = 200; res.headers["Content-Type"] = "image/jpeg"; res.headers["X-Seq"] = std::to_string(seq); res.headers["Access-Control-Expose-Headers"] = "X-Seq"; res.body = buf; return true;
      }
      if (a == "/api/sw/thumb") {
        std::string buf, v;
        if (!sw->thumb(req.q("id"), buf, v) || v == req.q("v")) { res.status = 204; return true; }
        res.headers["Content-Type"] = "image/jpeg"; res.headers["X-V"] = v; res.headers["Access-Control-Expose-Headers"] = "X-V"; res.body = buf; return true;
      }
      if (a == "/api/presets" && M == "GET") {
        std::vector<json> list;
        for (auto& f : list_dir(pre)) {
          if (!ends_with(lower(f), ".json")) continue;
          std::string fp = path_join(pre, f), s, ev, logo; json used = json::array();
          if (read_file(fp, s)) {
            json j = json::parse(strip_bom(s), nullptr, false);
            if (j.is_object()) {
              ev = j.value("eventType", "");
              if (j.contains("logos") && j["logos"].is_array()) for (auto& lg : j["logos"]) {
                if (!lg.is_object()) continue;
                if (j.contains("defaultLogo") && lg.value("id", "") == (j["defaultLogo"].is_string() ? j["defaultLogo"].get<std::string>() : std::string("\x01")) && lg.contains("url") && lg["url"].is_string()) logo = lg["url"];
                if (lg.contains("file") && lg["file"].is_string() && !lg["file"].get<std::string>().empty()) used.push_back(lg["file"]);
              }
            }
          }
          list.push_back({{"name", f.substr(0, f.size() - 5)}, {"eventType", ev}, {"mtime", file_mtime_ms(fp)}, {"logo", logo}, {"used", used}});
        }
        std::sort(list.begin(), list.end(), [](const json& x, const json& y) { return x["mtime"].get<int64_t>() > y["mtime"].get<int64_t>(); });
        res.json(json(list).dump()); return true;
      }
      if (starts_with(a, "/api/presets/")) {
        std::string name = safe_name(url_decode(a.substr(13)));
        if (name.empty()) { res.json(R"J({"error":"nama tidak valid"})J", 400); return true; }
        std::string fp = path_join(pre, name + ".json");
        if (M == "GET") { std::string s; if (read_file(fp, s)) { res.json(s); res.headers["Cache-Control"] = "no-cache"; } else res.json(R"J({"error":"tidak ada"})J", 404); return true; }
        if (M == "POST") { json b = bodyJson(25 << 20); write_file(fp, b.dump()); res.json(json({{"ok", true}, {"name", name}}).dump()); return true; }
        if (M == "DELETE") { remove_file(fp); res.json(R"J({"ok":true})J"); return true; }
      }
      if (a == "/api/upload" && M == "POST") {
        json b = bodyJson(25 << 20);
        std::string d = b.value("data", "");
        std::smatch m;
        static const std::regex re("^data:image/(png|jpe?g|gif|webp|svg\\+xml);base64,");
        if (!std::regex_search(d, m, re)) { res.json(R"J({"error":"Format gambar tidak didukung (PNG/JPG/WEBP/GIF/SVG)"})J", 400); return true; }
        std::string t = m[1]; std::string ext = t == "svg+xml" ? "svg" : (t == "jpeg" ? "jpg" : t);
        std::string file = base_of(b.value("name", "logo"), "logo", 30) + "_" + base36((uint64_t)now_ms()) + "." + ext;
        write_file(path_join(up, file), b64dec(d.substr(m.length(0))));
        res.json(json({{"url", "/uploads/" + file}, {"file", file}}).dump()); return true;
      }
      if (a == "/api/upload-video" && M == "POST") {
        std::string orig = req.q("name").empty() ? "video.mp4" : req.q("name"), ext = ext_lower(orig);
        if (ext != ".mp4" && ext != ".m4v" && ext != ".webm" && ext != ".mov" && ext != ".ogv" && ext != ".ogg") { req.drain(); res.json(R"J({"error":"Format video harus MP4 / WEBM / MOV"})J", 400); return true; }
        std::string file = base_of(orig, "video", 40) + "_" + base36((uint64_t)now_ms()) + ext;
        int64_t n = req.body_to_file(path_join(up, file), 4000000000LL);
        if (n == -2) { res.json(R"J({"error":"Video terlalu besar (maks 4 GB)"})J", 413); res.headers["Connection"] = "close"; return true; }
        if (n < 0) { res.json(R"J({"error":"Unggah gagal"})J", 500); return true; }
        res.json(json({{"url", "/uploads/" + file}, {"file", file}, {"size", n}}).dump()); return true;
      }
      if (a == "/api/oc/end" && M == "POST") {
        json b = bodyJson(1 << 20); bool ch = false;
        {
          std::lock_guard<std::mutex> l(mu);
          std::string evn = b.contains("ev") ? (b["ev"].is_string() ? b["ev"].get<std::string>() : b["ev"].dump()) : "";
          if (state.is_object() && state.contains("events") && state["events"].contains(evn) && state["events"][evn].contains("oc")) {
            json& oc = state["events"][evn]["oc"];
            std::string kind = b.value("kind", ""), run = b.contains("run") ? (b["run"].is_string() ? b["run"].get<std::string>() : b["run"].dump()) : "";
            std::string orun = oc.contains("run") ? (oc["run"].is_string() ? oc["run"].get<std::string>() : oc["run"].dump()) : "";
            if (!kind.empty() && oc.contains("active") && oc["active"].is_string() && oc["active"] == kind && orun == run && !oc.value("done", false)) {
              oc["done"] = true;
              bool autoOff = !(oc.contains("opening") && oc["opening"].is_object() && oc["opening"].contains("autoOff") && oc["opening"]["autoOff"] == false);
              if (kind == "opening" && autoOff) oc["active"] = nullptr;
              ch = true;
            }
          }
        }
        if (ch) changed("server");
        res.json(R"J({"ok":true})J"); return true;
      }
      if (starts_with(a, "/api/uploads/") && M == "DELETE") { std::string f = safe_join(up, base_name(url_decode(a.substr(13)))); if (!f.empty()) remove_file(f); res.json(R"J({"ok":true})J"); return true; }
      if (a == "/api/klm/cmd" && M == "POST") { res.json(klm_cmd(bodyJson(1 << 20)).dump()); return true; }
      if (a == "/api/diag") {
        static std::mutex dm; static std::string last = "{}";
        if (M == "POST") { req.read_body(1 << 16); std::lock_guard<std::mutex> l(dm); last = req.body; res.json(R"J({"ok":true})J"); }
        else { std::lock_guard<std::mutex> l(dm); res.json(last); }
        return true;
      }
      if (a == "/api/klm/status") { res.json(status_json().dump()); return true; }
      if (a == "/api/klm/import" && M == "POST") { res.json(R"J({"ok":true,"msg":"Impor otomatis tidak tersedia di versi ini. Salin isi folder presets & uploads lama ke folder data (menu Aplikasi → Buka folder data)."})J"); return true; }
      res.json(R"J({"error":"Tidak ditemukan"})J", 404); return true;
    } catch (std::exception& e) { res.json(json({{"error", e.what()}}).dump(), 500); return true; }
  }
};

static Utc U;

#ifdef _WIN32
int klm_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
  AppSpec s;
  s.name = "UTC Acara"; s.data_name = "UTC Acara"; s.want_port = 8630; s.control_path = "/utc"; s.bg = "#0b0d12";
  s.lead = "Cara tercepat: buka vMix atau OBS, lalu tekan <b>➕ vMix</b> atau <b>➕ OBS</b> — input overlay dibuat otomatis. vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable). OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable).";
  s.help = "vMix: Add Input → Web Browser → http://127.0.0.1:8630/utc/overlay (1920×1080).\nOBS: Sources → Browser → alamat yang sama, 1920×1080.\nAtau tekan F2 lalu ➕ vMix / ➕ OBS.";
  s.setup = [](const std::string& data, const std::string& assets, int port) {
    U.init(data, assets, port);
    return std::function<bool(Request&, Response&)>([](Request& q, Response& r) { return U.handle(q, r); });
  };
  s.links = [](int port) {
    std::string b = "http://{host}:" + std::to_string(port);
    return std::vector<ConnectLink>{
      {"Overlay grafis (vMix / OBS)", b + "/utc/overlay", "Ukuran 1920×1080, latar transparan.", "UTC Acara", true, false, false},
      {"Panel kontrol dari HP / tablet", b + "/utc", "HP harus satu WiFi dengan komputer ini. Atau pakai aplikasi UTC Acara untuk Android.", "", false, true, true}};
  };
  return run_app(s, argc, argv);
}
