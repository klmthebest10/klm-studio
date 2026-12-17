// KLMCAM (native C++) — HP jadi kamera wireless untuk vMix, OBS & aplikasi lain
//   /  panel   /out/N  keluaran kamera N (vMix Web Browser / OBS Browser Source)   /ws  sinyal WebRTC
// Video mengalir langsung HP → halaman keluaran lewat WebRTC (LAN). Server hanya meneruskan sinyal.
#include <regex>
#include <thread>
#include "../core/app.hpp"
#include "../core/tls.hpp"

using namespace klm;

struct Client {
  std::shared_ptr<WsConn> ws;
  std::string role = "unknown", prio = "dash", name, ip, tally = "off", rx;
  int slot = 0;
  json meta = json::object(), info, zoom;
  int64_t joined = 0, manual_tally = 0;
};

struct Cam {
  std::string data, phone, ui, cfg_file;
  int port = 0, https_port = 0;
  std::string https_err;
  TlsProxy tls;
  std::recursive_mutex mu;
  json CFG;
  int next_id = 1;
  std::map<std::string, std::shared_ptr<Client>> clients;
  std::map<int, std::string> owner;
  std::atomic<int64_t> snap_due{0};
  std::string last_xml;

  void init(const std::string& d, const std::string& assets, int p) {
    data = d; phone = path_join(assets, "phone"); ui = path_join(assets, "ui"); port = p;
    cfg_file = path_join(data, "klmcam.json");
    CFG = {{"slots", 4}, {"quality", json::object()}, {"vmixTally", true}, {"vmixHost", "127.0.0.1:8088"}, {"names", json::object()}};
    std::string s; if (read_file(cfg_file, s)) { json j = json::parse(strip_bom(s), nullptr, false); if (j.is_object()) for (auto& [k, v] : j.items()) CFG[k] = v; }
    if (!CFG["quality"].is_object()) CFG["quality"] = json::object();
    // https untuk kamera lewat browser HP (tanpa aplikasi) — browser hanya mengizinkan kamera di halaman https
    if (tls.start(port + 1, port, data, https_err)) https_port = tls.port();
    else log("[KLMCAM] https tidak aktif: " + https_err);
    std::thread([this] { loop_snap(); }).detach();
    std::thread([this] { loop_tally(); }).detach();
    std::thread([this] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(15)); std::vector<std::shared_ptr<Client>> cs; { std::lock_guard<std::recursive_mutex> l(mu); for (auto& kv : clients) cs.push_back(kv.second); } for (auto& c : cs) c->ws->ping(); } }).detach();
  }
  void save_cfg() { write_file(cfg_file, CFG.dump(1)); }
  static void send(const std::shared_ptr<Client>& c, const json& m) { if (c && c->ws && c->ws->alive()) c->ws->send_text(m.dump()); }
  std::shared_ptr<Client> get(const std::string& id) { auto i = clients.find(id); return i == clients.end() ? nullptr : i->second; }

  json snapshot() {
    json cams = json::array(), outs = json::object(), outst = json::object();
    for (auto& [id, c] : clients) if (c->role == "camera")
      cams.push_back({{"id", id}, {"slot", c->slot}, {"name", c->name}, {"ip", c->ip}, {"info", c->info}, {"zoom", c->zoom}, {"tally", c->tally}, {"ua", c->meta.is_object() ? c->meta.value("ua", "") : ""}});
    for (auto& [slot, vid] : owner) { auto v = get(vid); if (v) { outs[std::to_string(slot)] = v->prio; if (v->prio == "out") outst[std::to_string(slot)] = v->rx; } }
    json ips = json::array(); for (auto& i : local_ips()) ips.push_back({{"name", i.name}, {"address", i.address}, {"virt", i.virt}});
    return {{"t", "snap"}, {"cams", cams}, {"outs", outs}, {"outst", outst}, {"cfg", CFG}, {"ips", ips}, {"ports", {{"http", port}, {"https", https_port}}}};
  }
  void push_snap() { int64_t z = 0; snap_due.compare_exchange_strong(z, now_ms() + 60); }
  void loop_snap() {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      int64_t d = snap_due.load(); if (!d || now_ms() < d) continue;
      snap_due = 0;
      std::lock_guard<std::recursive_mutex> l(mu);
      json s = snapshot();
      for (auto& [id, c] : clients) if (c->role == "dash") send(c, s);
    }
  }

  // penerima slot: keluaran vMix/OBS (out) diutamakan di atas pratinjau panel (dash)
  void elect(int slot) {
    std::string cur = owner.count(slot) ? owner[slot] : "";
    std::string best; std::shared_ptr<Client> bv;
    for (auto& [id, v] : clients) if (v->role == "viewer" && v->slot == slot)
      if (!bv || (v->prio == "out" && bv->prio != "out") || (v->prio == bv->prio && v->joined > bv->joined)) { best = id; bv = v; }
    if (best == cur) return;
    if (!cur.empty() && get(cur)) send(get(cur), {{"t", "standby"}, {"reason", bv && bv->prio == "out" ? "out" : "other"}});
    if (!best.empty()) owner[slot] = best; else owner.erase(slot);
    for (auto& [cid, cam] : clients) if (cam->role == "camera" && cam->slot == slot) {
      send(cam, {{"t", "mixer-gone"}});
      if (!best.empty()) { send(cam, {{"t", "welcome"}, {"id", cid}, {"mixer", true}}); send(bv, {{"t", "peer-join"}, {"id", cid}, {"role", "camera"}, {"slot", slot}, {"name", cam->name}, {"meta", cam->meta}}); }
    }
    if (bv) send(bv, {{"t", "owner"}});
    // penonton lain di slot ini (mis. pratinjau panel saat vMix/OBS memakai kamera) diberi tahu → tampil gambar kecil
    for (auto& [vid2, v2] : clients) if (v2->role == "viewer" && v2->slot == slot && vid2 != best && vid2 != cur)
      send(v2, {{"t", "standby"}, {"reason", bv && bv->prio == "out" ? "out" : "other"}});
    push_snap();
  }

  static int to_int(const json& v, int def) { if (v.is_number()) return v.get<int>(); if (v.is_string()) { int n = std::atoi(v.get<std::string>().c_str()); return n ? n : def; } return def; }

  void on_message(const std::string& id, const std::string& raw) {
    json m = json::parse(raw, nullptr, false);
    if (!m.is_object()) return;
    std::lock_guard<std::recursive_mutex> l(mu);
    auto me = get(id); if (!me) return;
    std::string t = m.value("t", "");
    if (t == "hello") {
      me->role = m.value("role", ""); me->slot = to_int(m.value("slot", json(1)), 1);
      me->name = m.contains("name") && m["name"].is_string() ? m["name"].get<std::string>().substr(0, 40) : "";
      me->meta = m.contains("meta") && m["meta"].is_object() ? m["meta"] : json::object();
      me->prio = m.value("prio", "") == "out" ? "out" : "dash";
      if (me->role == "camera") {
        std::string vid = owner.count(me->slot) ? owner[me->slot] : "";
        send(me, {{"t", "welcome"}, {"id", id}, {"mixer", !vid.empty()}});
        if (!vid.empty()) send(get(vid), {{"t", "peer-join"}, {"id", id}, {"role", "camera"}, {"slot", me->slot}, {"name", me->name}, {"meta", me->meta}});
        push_snap();
      } else if (me->role == "viewer") {
        send(me, {{"t", "welcome"}, {"id", id}}); elect(me->slot);
        if (owner.count(me->slot) && owner[me->slot] != id) { auto o = get(owner[me->slot]); send(me, {{"t", "standby"}, {"reason", o && o->prio == "out" ? "out" : "other"}}); }
      }
      else if (me->role == "dash") send(me, snapshot());
      return;
    }
    if (me->role == "camera") {
      if (t == "cam-info") { me->info = m.value("info", json()); push_snap(); }
      if (t == "cam-zoom") { me->zoom = {{"z", m.value("z", json())}, {"hw", m.value("hw", json())}, {"min", m.value("min", json())}, {"max", m.value("max", json())}}; push_snap(); }
      if (t == "cam-quality") { CFG["quality"][std::to_string(me->slot)] = m.value("quality", json()); save_cfg(); push_snap(); }
      if (!owner.count(me->slot)) return;
      json f = m; f["from"] = id;
      // HP bisa menyembunyikan IP-nya dengan nama ".local" (mDNS) yang sering gagal dicari di Windows / vMix / OBS
      // → ganti dengan IP HP yang terlihat server agar PC bisa menyambung langsung (juga membuka jalur firewall).
      if (t == "signal" && m.contains("data") && m["data"].is_object() && m["data"].contains("ice") && m["data"]["ice"].is_object() && m["data"]["ice"].contains("candidate") && m["data"]["ice"]["candidate"].is_string() &&
          !me->ip.empty() && !starts_with(me->ip, "127.") && me->ip != "::1") {
        static const std::regex rl(" ([0-9a-fA-F-]{36}\\.local) ");
        std::string cand = m["data"]["ice"]["candidate"]; std::smatch mm;
        if (std::regex_search(cand, mm, rl)) f["data"]["ice"]["candidate"] = replace_all(cand, mm[1].str(), me->ip);
      }
      send(get(owner[me->slot]), f);
      return;
    }
    if (me->role == "viewer") {
      if (!owner.count(me->slot) || owner[me->slot] != id) return;
      // keadaan + gambar kecil dari halaman keluaran vMix/OBS → panel KLMCAM
      if (t == "rx-state" || t == "rx-thumb") {
        json out;
        if (t == "rx-state") { me->rx = m.value("state", ""); push_snap(); out = {{"t", "out-state"}, {"slot", me->slot}, {"state", me->rx}}; }
        else { std::string d = m.value("d", ""); if (d.size() > 400000 || !starts_with(d, "data:image/")) return; out = {{"t", "out-thumb"}, {"slot", me->slot}, {"d", d}}; }
        std::string txt = out.dump();
        for (auto& [cid, c] : clients) if (c->role == "dash" && c->ws && c->ws->alive()) c->ws->send_text(txt);
        return;
      }
      auto to = get(m.value("to", ""));
      if (!(to && to->role == "camera" && to->slot == me->slot)) return;
      json f = m; f["from"] = id;
      // vMix/OBS menyembunyikan IP asli di balik nama acak ".local" (mDNS) yang sering tak bisa dicari HP → ganti IP LAN.
      if (t == "signal" && m.contains("data") && m["data"].is_object() && m["data"].contains("ice") && m["data"]["ice"].is_object() && m["data"]["ice"].contains("candidate") && m["data"]["ice"]["candidate"].is_string()) {
        std::string cand = m["data"]["ice"]["candidate"];
        static const std::regex re(" ([0-9a-fA-F-]{36}\\.local) ");
        std::smatch mm;
        if (std::regex_search(cand, mm, re)) {
          std::vector<std::string> src;
          std::string myip = me->ip;
          if (!myip.empty() && !starts_with(myip, "127.") && myip != "::1") src.push_back(myip);
          else {   // semua IPv4 PC, adapter fisik dulu (adapter "virtual" kadang jalur LAN yang asli: Hyper-V / WSL)
            for (auto& i : local_ips()) if (!i.virt && i.address.find(':') == std::string::npos) src.push_back(i.address);
            for (auto& i : local_ips()) if (i.virt && i.address.find(':') == std::string::npos) src.push_back(i.address);
          }
          for (auto& ip : src) { json g = f; g["data"]["ice"]["candidate"] = replace_all(cand, mm[1].str(), ip); send(to, g); }
          return;
        }
      }
      send(to, f);
      return;
    }
    if (me->role == "dash") {
      if (t == "cfg") {
        if (m.contains("slots")) CFG["slots"] = std::max(1, std::min(8, to_int(m["slots"], 4)));
        if (m.contains("vmixTally") && m["vmixTally"].is_boolean()) CFG["vmixTally"] = m["vmixTally"];
        if (m.contains("vmixHost") && m["vmixHost"].is_string()) { std::string h = m["vmixHost"]; if (starts_with(h, "http://")) h = h.substr(7); if (starts_with(h, "https://")) h = h.substr(8); CFG["vmixHost"] = h.substr(0, 60); }
        int sl = m.contains("slot") ? to_int(m["slot"], 0) : 0;
        bool q = m.contains("quality") && !m["quality"].is_null() && sl;
        if (q) CFG["quality"][std::to_string(sl)] = m["quality"];
        save_cfg(); push_snap();
        if (q && owner.count(sl)) send(get(owner[sl]), {{"t", "quality"}, {"quality", m["quality"]}});
        return;
      }
      auto to = get(m.value("to", ""));
      if (to && to->role == "camera" && (t == "cam-ctl" || t == "tally")) {
        if (t == "tally") { to->tally = m.value("state", "off"); to->manual_tally = now_ms(); push_snap(); }
        send(to, m);
      }
    }
  }
  void on_close(const std::string& id) {
    std::lock_guard<std::recursive_mutex> l(mu);
    auto me = get(id); if (!me) return;
    clients.erase(id);
    if (me->role == "viewer") { if (owner.count(me->slot) && owner[me->slot] == id) owner.erase(me->slot); elect(me->slot); }
    if (me->role == "camera" && owner.count(me->slot)) send(get(owner[me->slot]), {{"t", "peer-leave"}, {"id", id}});
    push_snap();
  }

  // ---------- tally otomatis dari vMix ----------
  void loop_tally() {
    static const std::regex re_in("<input ([^>]*)>([\\s\\S]*?)</input>|<input ([^>]*)/>"), re_num("number=\"(\\d+)\""), re_title("title=\"([^\"]*)\""),
        re_slot("/out/(\\d+)|KLMCAM\\s*(\\d+)", std::regex::icase), re_ov("<overlay number=\"\\d+\"[^>]*>(\\d+)</overlay>");
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(700));
      std::string host; int vp = 8088;
      {
        std::lock_guard<std::recursive_mutex> l(mu);
        if (!CFG.value("vmixTally", true)) continue;
        bool any = false; for (auto& kv : clients) if (kv.second->role == "camera") any = true;
        if (!any) continue;
        std::string h = CFG.value("vmixHost", "127.0.0.1:8088"); auto c = h.rfind(':');
        host = c == std::string::npos ? h : h.substr(0, c); if (c != std::string::npos) vp = std::atoi(h.c_str() + c + 1); if (!vp) vp = 8088;
      }
      auto r = http_get(host, vp, "/api", 800);
      if (r.status != 200 || r.body == last_xml) continue;
      last_xml = r.body;
      const std::string& b = r.body;
      auto tagv = [&](const char* n) { std::smatch m; std::regex re(std::string("<") + n + ">(\\d+)</" + n + ">"); return std::regex_search(b, m, re) ? m[1].str() : std::string(); };
      std::string act = tagv("active"), pv = tagv("preview");
      std::vector<std::string> ov; for (auto it = std::sregex_iterator(b.begin(), b.end(), re_ov); it != std::sregex_iterator(); ++it) ov.push_back((*it)[1]);
      std::map<int, std::string> st;
      for (auto it = std::sregex_iterator(b.begin(), b.end(), re_in); it != std::sregex_iterator(); ++it) {
        std::string a = (*it)[1].matched ? (*it)[1].str() : (*it)[3].str(), body = (*it)[2].matched ? (*it)[2].str() : "";
        std::smatch mn, mt, ms;
        std::string num = std::regex_search(a, mn, re_num) ? mn[1].str() : "";
        std::string title = (std::regex_search(a, mt, re_title) ? mt[1].str() : "") + " " + body;
        if (!std::regex_search(title, ms, re_slot)) continue;
        int slot = std::atoi((ms[1].matched ? ms[1] : ms[2]).str().c_str());
        std::string s = (num == act || std::find(ov.begin(), ov.end(), num) != ov.end()) ? "program" : num == pv ? "preview" : "off";
        if (!st.count(slot) || s == "program" || (s == "preview" && st[slot] == "off")) st[slot] = s;
      }
      std::lock_guard<std::recursive_mutex> l(mu);
      for (auto& [id, c] : clients) {
        if (c->role != "camera") continue;
        if (c->manual_tally && now_ms() - c->manual_tally < 10000) continue;
        std::string s = st.count(c->slot) ? st[c->slot] : "off";
        if (s != c->tally) { c->tally = s; send(c, {{"t", "tally"}, {"state", s}}); push_snap(); }
      }
    }
  }

  void serve(Response& res, const std::string& f) { res.file = f; res.headers["Cache-Control"] = "no-cache"; }
  bool handle(Request& req, Response& res) {
    std::string p = req.path; while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p == "/ws" || starts_with(p, "/ws?")) {
      auto ws = HttpServer::accept_ws(req, res);
      if (!ws) { res.text("Butuh WebSocket", 400); return true; }
      auto c = std::make_shared<Client>();
      c->ws = ws; c->joined = now_ms();
      c->ip = req.remote; if (starts_with(c->ip, "::ffff:")) c->ip = c->ip.substr(7);
      if (c->ip.size() > 2 && c->ip[0] == '[') c->ip = c->ip.substr(1, c->ip.find(']') - 1);
      std::string id;
      { std::lock_guard<std::recursive_mutex> l(mu); id = "c" + std::to_string(next_id++); clients[id] = c; }
      ws->on_message = [this, id](const std::string& m) { on_message(id, m); };
      ws->on_close = [this, id] { on_close(id); };
      return true;
    }
    if (p == "/" || p == "/index.html") {
      std::string h;
      if (!read_file(path_join(ui, "dash.html"), h)) { res.text("Tidak ditemukan", 404); return true; }
      res.text(h, 200, "text/html; charset=utf-8"); res.headers["Cache-Control"] = "no-cache"; return true;
    }
    if (p == "/out" || p == "/out.html" || (starts_with(p, "/out/") && p.size() > 5 && std::all_of(p.begin() + 5, p.end(), ::isdigit))) { serve(res, path_join(ui, "out.html")); return true; }
    if (p == "/qr.js") { std::string f = safe_join(path_join(path_join(ui, ".."), "klm"), "qr.js"); serve(res, f); return true; }
    if (p == "/cam" || p == "/camera" || p == "/hp") { serve(res, path_join(phone, "camera.html")); return true; }
    if (p == "/api/info") {
      json ips = json::array(); for (auto& i : local_ips()) ips.push_back(i.address);
      res.json(json({{"app", "KLMCAM"}, {"ports", {{"http", port}, {"https", https_port}}}, {"ips", ips}, {"native", true}}).dump()); return true;
    }
    std::string bn = base_name(p);
    if (!bn.empty() && bn != "." && bn != "..") {
      std::string f = path_join(phone, bn); if (file_exists(f) && !is_dir(f)) { serve(res, f); return true; }
      f = path_join(ui, bn); if (file_exists(f) && !is_dir(f)) { serve(res, f); return true; }
    }
    return false;
  }
};

static Cam C;

#ifdef _WIN32
int klm_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
  AppSpec s;
  s.name = "KLMCAM"; s.data_name = "KLMCAM"; s.want_port = 8640; s.control_path = "/"; s.bg = "#0b0d12";
  s.lead = "Buka vMix atau OBS, lalu tekan <b>➕ vMix</b> atau <b>➕ OBS</b> pada kamera yang dipakai — input dibuat otomatis (nama \"KLMCAM 1/2/…\"). vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable); OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable). HP cukup <b>scan QR</b> di bawah (tanpa aplikasi), atau pakai aplikasi KLMCAM Android.";
  s.help = "vMix: tekan F2 → ➕ vMix. Manual: Add Input → Web Browser → http://127.0.0.1:8640/out/1 (1920×1080), judul input \"KLMCAM 1\" agar tally ikut vMix.\nOBS: tekan F2 → ➕ OBS. Manual: Sources → Browser → alamat yang sama, 1920×1080.\nHP tanpa aplikasi: scan QR di menu Sambungkan HP, pilih Lanjutkan saat browser memberi peringatan sertifikat, izinkan kamera.\nHP dan komputer harus satu WiFi.";
  s.setup = [](const std::string& data, const std::string& assets, int port) {
    C.init(data, assets, port);
    return std::function<bool(Request&, Response&)>([](Request& q, Response& r) { return C.handle(q, r); });
  };
  s.links = [](int port) {
    std::string b = "http://{host}:" + std::to_string(port);
    std::vector<ConnectLink> v;
    int n = 4; { std::lock_guard<std::recursive_mutex> l(C.mu); n = C.CFG.value("slots", 4); }
    for (int i = 1; i <= n; i++) v.push_back({"Kamera " + std::to_string(i) + " (vMix / OBS)", b + "/out/" + std::to_string(i), i == 1 ? "Video penuh 1920×1080 dari HP CAM " + std::to_string(i) + ". Nama input otomatis \"KLMCAM " + std::to_string(i) + "\" (di vMix lampu tally HP ikut menyala)." : "", "KLMCAM " + std::to_string(i), true, false, false});
    if (C.https_port) v.push_back({"HP tanpa aplikasi: scan QR ini", "https://{host}:" + std::to_string(C.https_port) + "/cam", "Buka kamera HP → scan QR → pilih <b>Lanjutkan / Advanced → Proceed</b> saat muncul peringatan sertifikat → izinkan kamera → pilih CAM → Mulai. Android & iPhone.", "", false, true, true});
    v.push_back({"Alamat untuk aplikasi KLMCAM Android", "{host}:" + std::to_string(port), "Buka aplikasi KLMCAM → Cari otomatis, atau ketik alamat ini.", "", false, true, false});
    return v;
  };
  return run_app(s, argc, argv);
}
