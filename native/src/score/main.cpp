// UTC Score (native C++) — scoreboard multi-olahraga untuk vMix / OBS
//   /  panel kontrol   /overlay  grafis   /arena  /turnamen  /hp   /events (SSE)
//   /api/ping|state|lib|presets|flat|cmd   /data.json|xml|csv   /logo/home.png  /lib/logo/:id
#include <regex>
#include <set>
#include <thread>
#include "../core/app.hpp"

using namespace klm;
using ojson = nlohmann::ordered_json;

static const char* PIXEL_B64 = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==";

struct Score {
  std::string data, pub, state_file, lib_file, preset_file;
  int port = 0;
  std::mutex mu;
  json state;            // null bila belum ada
  ojson flat = ojson::object();
  std::string lib_raw;   // isi library.json
  bool lib_loaded = false;
  json lib_cache;
  std::weak_ptr<SseClient> last_control;
  SseHub hub;
  std::atomic<bool> dirty{false};

  void init(const std::string& d, const std::string& assets, int p) {
    data = d; pub = path_join(assets, "pub"); port = p;
    state_file = path_join(data, "state.json"); lib_file = path_join(data, "library.json"); preset_file = path_join(data, "presets.json");
    make_dirs(data);
    migrate_old();
    std::string s;
    if (read_file(state_file, s)) { json j = json::parse(strip_bom(s), nullptr, false); if (!j.is_discarded()) state = j; }
    std::thread([this] {
      int t = 0;
      for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        if (dirty.exchange(false)) { std::string dump; { std::lock_guard<std::mutex> l(mu); dump = state.dump(); } write_file_atomic(state_file, dump); }
        if (++t % 25 == 0) hub.send(ev("time", {{"now", now_ms()}}));
      }
    }).detach();
  }
  void migrate_old() {
    if (file_exists(state_file) || file_exists(lib_file)) return;
#ifdef _WIN32
    std::string h = getenv("USERPROFILE") ? getenv("USERPROFILE") : "", la = getenv("LOCALAPPDATA") ? getenv("LOCALAPPDATA") : path_join(h, "AppData/Local");
    std::vector<std::string> dirs = {path_join(la, "Programs/UTC KLM/data"), path_join(la, "Programs/UTC-KLM/data"), path_join(h, "Desktop/UTC-KLM/data"), path_join(h, "Desktop/UTC KLM/data"), path_join(h, "OneDrive/Desktop/UTC-KLM/data"), path_join(h, "UTC-KLM/data"), path_join(h, "Documents/UTC-KLM/data"),
                                     path_join(getenv("APPDATA") ? getenv("APPDATA") : "", "UTC Score/score")};
    std::string best; int64_t bt = 0;
    for (auto& d : dirs) for (auto f : {"state.json", "library.json", "presets.json"}) { int64_t t = file_mtime_ms(path_join(d, f)); if (t > bt) { bt = t; best = d; } }
    if (!best.empty()) for (auto f : {"state.json", "library.json", "presets.json"}) { std::string b; if (read_file(path_join(best, f), b)) write_file(path_join(data, f), b); }
#endif
  }
  static std::string ev(const std::string& name, const json& d) { return "event: " + name + "\ndata: " + d.dump() + "\n\n"; }
  json& lib() {
    if (!lib_loaded) { lib_loaded = true; std::string s; if (read_file(lib_file, s)) { json j = json::parse(strip_bom(s), nullptr, false); if (!j.is_discarded()) lib_cache = j; } }
    return lib_cache;
  }
  static bool data_url(const std::string& s, std::string& mime, std::string& bin) {
    static const std::regex re("^data:(image/[\\w+.-]+);base64,");
    std::smatch m; if (!std::regex_search(s.begin(), s.begin() + std::min<size_t>(s.size(), 64), m, re)) return false;
    mime = m[1]; bin = b64dec(s.substr(m.length(0))); return true;
  }
  ojson with_host(const Request& q) {
    std::string host = "http://" + (q.header("host").empty() ? "127.0.0.1:" + std::to_string(port) : q.header("host"));
    ojson o; { std::lock_guard<std::mutex> l(mu); o = flat; }
    for (auto k : {"HomeLogo", "AwayLogo"}) if (o.contains(k) && o[k].is_string() && starts_with(o[k].get<std::string>(), "/")) o[k] = host + o[k].get<std::string>();
    return o;
  }
  static std::string sval(const ojson& v) { if (v.is_null()) return ""; if (v.is_string()) return v.get<std::string>(); return v.dump(); }
  static std::string xesc(const std::string& s) { std::string o; for (char c : s) switch (c) { case '<': o += "&lt;"; break; case '>': o += "&gt;"; break; case '&': o += "&amp;"; break; case '\'': o += "&apos;"; break; case '"': o += "&quot;"; break; default: o += c; } return o; }

  json cmd(std::string c) {
    c = replace_all(c, " ", "+");
    if (c.empty()) return {{"ok", false}, {"error", "perintah kosong"}};
    auto t = last_control.lock();
    if (!t || !t->alive()) { t.reset(); for (auto& x : hub.list()) if (x->tags["role"] == "control") t = x; }
    if (!t) return {{"ok", false}, {"error", "Panel scoreboard belum dibuka"}};
    t->write(ev("cmd", {{"c", c}}));
    return {{"ok", true}, {"cmd", c}};
  }

  void send_file(Response& res, const std::string& f, const std::string& cache = "") { res.file = f; res.headers["Access-Control-Allow-Origin"] = "*"; res.headers["Cache-Control"] = cache.empty() ? "no-store" : cache; }

  bool handle(Request& req, Response& res) {
    std::string p = req.path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p.empty()) p = "/";
    const std::string& M = req.method;
    res.headers["Access-Control-Allow-Origin"] = "*";
    if (req.header("service-worker") == "script") {
      res.text("self.addEventListener('install',()=>self.skipWaiting());self.addEventListener('activate',e=>{e.waitUntil((async()=>{try{const ks=await caches.keys();await Promise.all(ks.map(k=>caches.delete(k)))}catch(_){}await self.registration.unregister()})())})", 200, "text/javascript; charset=utf-8");
      return true;
    }
    if (M == "OPTIONS") { res.status = 204; res.headers["Access-Control-Allow-Methods"] = "GET,POST"; res.headers["Access-Control-Allow-Headers"] = "Content-Type"; return true; }
    if (p == "/manifest.webmanifest") {
      res.text(R"J({"name":"UTC KLM Scoreboard","short_name":"UTC KLM","start_url":"/hp","scope":"/","display":"standalone","orientation":"portrait","background_color":"#090C13","theme_color":"#090C13","icons":[{"src":"/icon-192.png","sizes":"192x192","type":"image/png","purpose":"any maskable"},{"src":"/icon-512.png","sizes":"512x512","type":"image/png","purpose":"any maskable"}]})J", 200, "application/manifest+json; charset=utf-8");
      return true;
    }
    if (p == "/icon-192.png" || p == "/icon-512.png" || p == "/favicon.ico") { send_file(res, path_join(pub, p == "/icon-512.png" ? "icon-512.png" : "icon-192.png"), "public, max-age=604800"); res.headers["Content-Type"] = "image/png"; return true; }
    static const std::set<std::string> VIEWS = {"/", "/control", "/overlay", "/arena", "/turnamen", "/hp", "/index.html"};
    if (VIEWS.count(p)) { send_file(res, path_join(pub, "index.html")); res.headers["Content-Type"] = "text/html; charset=utf-8"; return true; }
    if (p == "/fonts-builtin/builtin.css") { res.text("/* huruf ada di fonts/fonts.css */", 200, "text/css; charset=utf-8"); res.headers["Cache-Control"] = "public, max-age=86400"; return true; }
    auto nostore = [&] { res.headers["Cache-Control"] = "no-store"; };
    auto body_json = [&](size_t lim, json& out) { if (!req.read_body(lim)) return false; out = json::parse(req.body, nullptr, false); return !out.is_discarded(); };
    if (p == "/api/ping") {
      json ips = json::array(), nets = json::array();
      for (auto& i : local_ips()) { ips.push_back(i.address); nets.push_back({{"ip", i.address}, {"name", ""}, {"virt", false}}); }
      res.json(json({{"app", "UTC KLM"}, {"host", "KLM"}, {"now", now_ms()}, {"port", port}, {"ips", ips}, {"nets", nets}, {"clients", hub.size()}, {"native", true}}).dump()); nostore(); return true;
    }
    if (p == "/api/state" && M == "GET") { std::lock_guard<std::mutex> l(mu); res.json(json({{"state", state}}).dump()); nostore(); return true; }
    if (p == "/api/state" && M == "POST") {
      json b; if (!body_json(8 << 20, b) || !b.is_object()) { res.json(R"J({"ok":false,"error":"JSON tidak valid"})J", 400); return true; }
      if (!b.contains("state") || b["state"].is_null()) { res.json(R"J({"ok":false,"error":"state kosong"})J", 400); return true; }
      std::string from = b.contains("from") && b["from"].is_string() ? b["from"].get<std::string>() : "";
      std::string msg;
      {
        std::lock_guard<std::mutex> l(mu);
        state = b["state"];
        if (b.contains("flat") && b["flat"].is_object()) { ojson o = ojson::parse(req.body, nullptr, false); if (o.is_object() && o.contains("flat")) flat = o["flat"]; }
        msg = ev("state", {{"from", b.contains("from") ? b["from"] : json()}, {"state", state}, {"now", now_ms()}});
      }
      if (!from.empty()) for (auto& c : hub.list()) if (c->tags["id"] == from && c->tags["role"] == "control") last_control = c;
      hub.send(msg); dirty = true;
      res.json(R"J({"ok":true})J"); nostore(); return true;
    }
    if (p == "/api/lib" && M == "GET") {
      std::string s; json lb; if (read_file(lib_file, s)) { lb = json::parse(strip_bom(s), nullptr, false); if (lb.is_discarded()) lb = nullptr; }
      res.json(json({{"lib", lb}}).dump()); nostore(); return true;
    }
    if (p == "/api/lib" && M == "POST") {
      json b; if (!body_json(40 << 20, b) || !b.is_object() || !b.contains("lib") || !b["lib"].is_object() || !b["lib"].contains("teams") || !b["lib"]["teams"].is_array()) { res.json(R"J({"ok":false,"error":"data turnamen tidak valid"})J", 400); return true; }
      write_file_atomic(lib_file, b["lib"].dump());
      { std::lock_guard<std::mutex> l(mu); lib_cache = b["lib"]; lib_loaded = true; }
      hub.send(ev("lib", {{"from", b.value("from", "")}}), [](SseClient& c) { auto r = c.tags["role"]; return r == "control" || r == "turnamen" || r == "hp"; });
      res.json(R"J({"ok":true})J"); return true;
    }
    if (p == "/api/presets" && M == "GET") {
      std::string s; json pr = json::array(); if (read_file(preset_file, s)) { pr = json::parse(strip_bom(s), nullptr, false); if (!pr.is_array()) pr = json::array(); }
      res.json(json({{"presets", pr}}).dump()); nostore(); return true;
    }
    if (p == "/api/presets" && M == "POST") {
      json b; if (!body_json(200 << 20, b) || !b.is_object() || !b.contains("presets") || !b["presets"].is_array()) { res.json(R"J({"ok":false,"error":"data preset tidak valid"})J", 400); return true; }
      write_file_atomic(preset_file, b["presets"].dump());
      hub.send(ev("presets", {{"from", b.value("from", "")}}), [](SseClient& c) { auto r = c.tags["role"]; return r == "control" || r == "hp"; });
      res.json(R"J({"ok":true})J"); return true;
    }
    if (p == "/api/flat" && M == "POST") {
      json b; if (!body_json(256 << 10, b)) { res.json(R"J({"ok":false})J", 400); return true; }
      if (b.is_object() && b.contains("flat") && b["flat"].is_object()) { ojson o = ojson::parse(req.body, nullptr, false); std::lock_guard<std::mutex> l(mu); if (o.is_object()) flat = o["flat"]; }
      res.json(R"J({"ok":true})J"); return true;
    }
    if (starts_with(p, "/api/cmd")) {
      std::string c = req.q("c"); if (c.empty() && p.size() > 9) c = p.substr(9);
      json r = cmd(c);
      res.json(r.dump(), r["ok"].get<bool>() ? 200 : (r["error"] == "perintah kosong" ? 400 : 409)); return true;
    }
    if (p == "/events") {
      auto c = HttpServer::begin_sse(req, res);
      c->tags["id"] = req.q("id"); c->tags["role"] = req.q("role").empty() ? "overlay" : req.q("role");
      std::string first = "retry: 1500\n\n" + ev("time", {{"now", now_ms()}});
      { std::lock_guard<std::mutex> l(mu); if (!state.is_null()) first += ev("state", {{"from", "server"}, {"state", state}, {"now", now_ms()}}); }
      c->write(first);
      if (c->tags["role"] == "control") last_control = c;
      hub.add(c);
      return true;
    }
    if (p == "/data.json") { ojson a = ojson::array(); a.push_back(with_host(req)); res.json(a.dump()); nostore(); return true; }
    if (p == "/data.xml") {
      ojson f = with_host(req);
      std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<utcklm>\n  <scoreboard>\n";
      for (auto& [k, v] : f.items()) x += "    <" + k + ">" + xesc(sval(v)) + "</" + k + ">\n";
      res.text(x + "  </scoreboard>\n</utcklm>\n", 200, "application/xml; charset=utf-8"); nostore(); return true;
    }
    if (p == "/data.csv") {
      ojson f; { std::lock_guard<std::mutex> l(mu); f = flat; }
      std::string h, v; bool first = true;
      for (auto& [k, val] : f.items()) { if (!first) { h += ","; v += ","; } first = false; h += k; v += "\"" + replace_all(sval(val), "\"", "\"\"") + "\""; }
      res.text(h + "\n" + v + "\n", 200, "text/csv; charset=utf-8"); nostore(); return true;
    }
    if (starts_with(p, "/lib/logo/")) {
      std::string id = p.substr(10); if (ends_with(id, ".png")) id = id.substr(0, id.size() - 4);
      std::string mime, bin; bool ok = false;
      { std::lock_guard<std::mutex> l(mu); json& lb = lib(); if (lb.is_object() && lb.contains("teams") && lb["teams"].is_array()) for (auto& t : lb["teams"]) if (t.value("id", "") == id && t.contains("logo") && t["logo"].is_string()) { ok = data_url(t["logo"], mime, bin); break; } }
      if (!ok) { res.text("Logo tidak ada", 404); return true; }
      res.headers["Content-Type"] = mime; res.headers["Cache-Control"] = "public, max-age=86400"; res.body = bin; return true;
    }
    if (p == "/logo/home.png" || p == "/logo/away.png") {
      std::string mime, bin; bool ok = false;
      { std::lock_guard<std::mutex> l(mu); int i = p == "/logo/home.png" ? 0 : 1;
        if (state.is_object() && state.contains("teams") && state["teams"].is_array() && (int)state["teams"].size() > i && state["teams"][i].is_object() && state["teams"][i].contains("logo") && state["teams"][i]["logo"].is_string()) ok = data_url(state["teams"][i]["logo"], mime, bin); }
      if (!ok) { mime = "image/png"; bin = b64dec(PIXEL_B64); }
      res.headers["Content-Type"] = mime; res.headers["Cache-Control"] = "no-store"; res.body = bin; return true;
    }
    for (auto& base : {pub, data}) {
      if (ends_with(lower(p), ".json")) break;
      std::string f = safe_join(base, p);
      if (f.empty() || !file_exists(f) || is_dir(f)) continue;
      std::string e = ext_lower(f);
      send_file(res, f, (e == ".woff2" || e == ".woff" || e == ".ttf") ? "public, max-age=604800" : "no-cache");
      return true;
    }
    return false;
  }
};

static Score SC;

#ifdef _WIN32
int klm_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
  AppSpec s;
  s.name = "UTC Score"; s.data_name = "UTC Score"; s.want_port = 7171; s.control_path = "/"; s.bg = "#090C13";
  s.lead = "Cara tercepat: buka vMix atau OBS, lalu tekan <b>➕ vMix</b> atau <b>➕ OBS</b> — input scoreboard dibuat otomatis. vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable). OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable).";
  s.setup = [](const std::string& data, const std::string& assets, int port) {
    SC.init(data, assets, port);
    return std::function<bool(Request&, Response&)>([](Request& q, Response& r) { return SC.handle(q, r); });
  };
  s.links = [](int port) {
    std::string b = "http://{host}:" + std::to_string(port);
    return std::vector<ConnectLink>{
      {"Overlay scoreboard (vMix / OBS)", b + "/overlay", "Ukuran 1920×1080, latar transparan.", "UTC Score", true, false, false},
      {"Layar arena (TV / proyektor)", b + "/arena", "Tampilan papan skor penuh untuk penonton.", "UTC Score Arena", true, false, false},
      {"Data skor (vMix Data Source / Title)", b + "/data.xml", "vMix → Data Sources → XML. Tersedia juga /data.json dan /data.csv.", "", false, false, false},
      {"Panel kontrol dari HP / tablet", b + "/hp", "HP harus satu WiFi dengan komputer ini. Atau pakai aplikasi UTC Score untuk Android.", "", false, true, true}};
  };
  return run_app(s, argc, argv);
}
