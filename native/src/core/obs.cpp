#include "obs.hpp"
#include <chrono>
#include <cstdlib>
#include <regex>
#include <stdexcept>
#include <thread>
#include "util.hpp"

namespace klm {

ObsClient::~ObsClient() { if (ws_) { ws_->close(); ws_.reset(); } }

bool ObsClient::open(const std::string& host, int port, const std::string& password, uint32_t events, std::string& err, bool& need_pass, int timeout_ms) {
  need_pass = false;
  ws_ = std::make_shared<WsClient>();
  ws_->on_message = [this, password, events](const std::string& raw) {
    json m = json::parse(raw, nullptr, false);
    if (m.is_discarded() || !m.contains("op")) return;
    int op = m["op"].get<int>();
    const json& d = m.contains("d") ? m["d"] : json::object();
    if (op == 0) {
      json idf = {{"rpcVersion", 1}, {"eventSubscriptions", events}};
      obs_ws_version = d.value("obsWebSocketVersion", "");
      if (d.contains("authentication")) {
        if (password.empty()) { std::lock_guard<std::mutex> l(mu_); hello_ = true; hello_d_ = d; close_code_ = -1; cv_.notify_all(); return; }
        std::string sec = b64enc(sha256_raw(password + d["authentication"].value("salt", "")));
        idf["authentication"] = b64enc(sha256_raw(sec + d["authentication"].value("challenge", "")));
      }
      ws_->send_text(json({{"op", 1}, {"d", idf}}).dump());
    } else if (op == 2) {
      std::lock_guard<std::mutex> l(mu_); identified_ = true; cv_.notify_all();
    } else if (op == 7) {
      std::lock_guard<std::mutex> l(mu_);
      auto it = waits_.find(d.value("requestId", ""));
      if (it == waits_.end()) return;
      auto w = it->second; waits_.erase(it);
      w->done = true;
      w->ok = d.contains("requestStatus") && d["requestStatus"].value("result", false);
      w->data = d.contains("responseData") ? d["responseData"] : json::object();
      if (!w->ok) w->err = d.contains("requestStatus") ? d["requestStatus"].value("comment", "Perintah OBS gagal") : "Perintah OBS gagal";
      cv_.notify_all();
    } else if (op == 5) {
      if (on_event) on_event(d.value("eventType", ""), d.contains("eventData") ? d["eventData"] : json::object());
    }
  };
  ws_->on_close = [this](int code) {
    { std::lock_guard<std::mutex> l(mu_); close_code_ = code ? code : 1006; identified_ = false; for (auto& w : waits_) { w.second->done = true; w.second->err = "OBS terputus"; } waits_.clear(); cv_.notify_all(); }
    if (on_close) on_close(code);
  };
  std::string e;
  if (!ws_->connect(host, port, "/", timeout_ms, e)) {
    err = "OBS belum terbuka, atau WebSocket Server OBS belum aktif (OBS → Tools → WebSocket Server Settings → centang Enable WebSocket server, port " + std::to_string(port) + ").";
    return false;
  }
  std::unique_lock<std::mutex> l(mu_);
  cv_.wait_for(l, std::chrono::milliseconds(timeout_ms), [this] { return identified_ || close_code_ != 0; });
  if (identified_) return true;
  if (close_code_ == -1) { need_pass = true; err = "OBS meminta password WebSocket. Lihat di OBS → Tools → WebSocket Server Settings → Show Connect Info."; }
  else if (close_code_ == 4009) { need_pass = true; err = "Password WebSocket OBS salah."; }
  else err = close_code_ ? "Sambungan OBS tertutup" : "OBS tidak menjawab";
  l.unlock(); close();
  return false;
}

json ObsClient::request(const std::string& type, const json& data, int timeout_ms) {
  if (!alive()) throw std::runtime_error("OBS belum terhubung");
  auto w = std::make_shared<Wait>();
  std::string id;
  { std::lock_guard<std::mutex> l(mu_); id = "k" + std::to_string(rid_++); waits_[id] = w; }
  ws_->send_text(json({{"op", 6}, {"d", {{"requestType", type}, {"requestId", id}, {"requestData", data}}}}).dump());
  std::unique_lock<std::mutex> l(mu_);
  cv_.wait_for(l, std::chrono::milliseconds(timeout_ms), [&] { return w->done; });
  if (!w->done) { waits_.erase(id); throw std::runtime_error("OBS tidak menjawab"); }
  if (!w->ok) throw std::runtime_error(w->err.empty() ? "Perintah OBS gagal" : w->err);
  return w->data;
}
void ObsClient::close() { if (ws_) { auto w = ws_; w->close(); } }

HttpResult vmix_get(const std::string& host, int port, const std::string& q, int timeout_ms) { return http_get(host, port, "/api/" + q, timeout_ms); }
std::string xml_unescape(const std::string& s) {
  return replace_all(replace_all(replace_all(replace_all(replace_all(s, "&lt;", "<"), "&gt;", ">"), "&quot;", "\""), "&apos;", "'"), "&amp;", "&");
}
static std::string tag(const std::string& x, const std::string& n) {
  size_t a = x.find("<" + n + ">"); if (a == std::string::npos) return "";
  a += n.size() + 2; size_t b = x.find("</" + n + ">", a); return b == std::string::npos ? "" : xml_unescape(x.substr(a, b - a));
}
static size_t count_inputs(const std::string& x) { size_t n = 0, p = 0; while ((p = x.find("<input ", p)) != std::string::npos) { n++; p += 7; } return n; }

// ---------- halaman sambung ----------
static std::string esc(const std::string& s) { std::string o; for (char c : s) { if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c; } return o; }

static std::string page_html(const ConnectPage& cp) {
  auto ips = local_ips();
  std::string ip = ips.empty() ? "127.0.0.1" : ips[0].address;
  std::string rows;
  for (auto& l : cp.links()) {
    std::string local = replace_all(l.url, "{host}", "127.0.0.1"), lan = replace_all(l.url, "{host}", ip);
    std::string main = l.lan_only ? lan : local;
    rows += "<div class=card><h3>" + esc(l.title) + "</h3>" + (l.hint.empty() ? "" : "<p>" + l.hint + "</p>");
    rows += "<div class=u><code>" + esc(main) + "</code><button data-c=\"" + esc(main) + "\">Salin</button>";
    if (l.input) rows += "<button class=vm data-add=vmix data-u=\"" + esc(local) + "\" data-t=\"" + esc(l.input_name) + "\">➕ vMix</button>" + (cp.obs ? "<button class=ob data-add=obs data-u=\"" + esc(local) + "\" data-t=\"" + esc(l.input_name) + "\">➕ OBS</button>" : "");
    rows += "</div>";
    if (!l.lan_only) rows += "<div class='u sub'><span>Dari PC lain di WiFi yang sama:</span><code>" + esc(lan) + "</code><button data-c=\"" + esc(lan) + "\">Salin</button></div>";
    if (l.qr) rows += "<div class=qr data-qr=\"" + esc(lan) + "\"></div>";
    rows += "</div>";
  }
  std::string iplist; for (auto& x : ips) iplist += (iplist.empty() ? "" : " · ") + esc(x.address) + (x.virt ? " (virtual)" : "");
  return R"HTML(<!DOCTYPE html><html lang="id"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>)HTML" + esc(cp.app) + R"HTML( — Sambungkan ke vMix / OBS</title>
<style>body{margin:0;font:14px/1.5 'Segoe UI',system-ui,sans-serif;background:#0f1218;color:#e8ebf2;padding:22px}h1{font-size:20px;margin:0 0 4px}
.lead{color:#9aa3b5;margin:0 0 18px}.card{background:#171b23;border:1px solid #283040;border-radius:12px;padding:14px 16px;margin-bottom:12px}
.card h3{margin:0 0 4px;font-size:15px}.card p{margin:0 0 8px;color:#aab2c3;font-size:13px}.u{display:flex;gap:8px;align-items:center;margin-top:6px;flex-wrap:wrap}
.u.sub span{color:#8790a2;font-size:12px;width:100%}code{flex:1;min-width:0;background:#0b0e13;border:1px solid #283040;border-radius:8px;padding:8px 10px;font:13px Consolas,monospace;color:#7fe0c4;overflow-wrap:anywhere}
button{background:#1f6feb;border:0;color:#fff;border-radius:8px;padding:8px 14px;font-weight:700;cursor:pointer}button:active{opacity:.7}button:disabled{opacity:.5}
button.vm{background:#0e7a43}button.ob{background:#5b3fd6}.st{display:grid;grid-template-columns:1fr 1fr;gap:12px;margin-bottom:12px}.st .card{margin:0}
.badge{display:inline-block;padding:2px 9px;border-radius:20px;font-size:12px;font-weight:700;margin-left:6px;background:#3a3f4b}.badge.ok{background:#14532d;color:#86efac}.badge.no{background:#4c1d1d;color:#fca5a5}
.msg{font-size:12.5px;color:#aab2c3;margin:6px 0 0}input[type=password]{background:#0b0e13;border:1px solid #283040;border-radius:8px;color:#e8ebf2;padding:7px 10px;flex:1;min-width:140px}
.qr svg{width:160px;height:160px;background:#fff;border-radius:8px;margin-top:10px}.ips{color:#8790a2;font-size:12px;margin-top:14px}
#toast{position:fixed;left:50%;bottom:18px;transform:translateX(-50%);background:#111827;border:1px solid #374151;padding:10px 16px;border-radius:10px;display:none;max-width:90%}
@media(max-width:640px){.st{grid-template-columns:1fr}})HTML" + std::string(cp.obs ? "" : ".st{grid-template-columns:1fr}") + R"HTML(</style></head><body>
<h1>)HTML" + esc(cp.app) + (cp.obs ? " — Sambungkan ke vMix / OBS" : " — Sambungkan ke vMix") + R"HTML(</h1><p class=lead>)HTML" + cp.lead + R"HTML(</p>
<div class=st>
 <div class=card><h3>vMix <span class=badge id=bv>memeriksa…</span></h3><p class=msg id=mv></p><p class=msg>Tekan <b>➕ vMix</b> di bawah untuk menambah input otomatis.</p></div>
 <div class=card)HTML" + std::string(cp.obs ? "" : " style=\"display:none\"") + R"HTML(><h3>OBS Studio <span class=badge id=bo>memeriksa…</span></h3><p class=msg id=mo></p>
  <div class=u><input type=password id=op placeholder="Password WebSocket OBS (bila ada)"><button id=ok2>Sambung</button></div></div>
</div>
<div class=u style="margin:-4px 0 14px"><button id=re>🔄 Periksa lagi</button><span class=msg>Boleh dibuka nanti — panel tetap jalan.</span></div>
)HTML" + rows + R"HTML(<div class=ips>IP komputer ini: )HTML" + (iplist.empty() ? "tidak ada jaringan" : iplist) + R"HTML(</div><div id=toast></div>
<script src="/klm/qr.js"></script><script>
const $=i=>document.getElementById(i);
const toast=(t,ms)=>{const e=$('toast');e.textContent=t;e.style.display='block';clearTimeout(e._t);e._t=setTimeout(()=>e.style.display='none',ms||5000)};
const badge=(el,ok,t)=>{el.className='badge '+(ok?'ok':'no');el.textContent=t};
const post=(u,b)=>fetch(u,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b||{})}).then(r=>r.json()).catch(e=>({ok:false,error:String(e)}));
async function check(){$('bv').textContent=$('bo').textContent='memeriksa…';$('bv').className=$('bo').className='badge';
 const r=await post('/klm/api/check',{obsPass:$('op').value});
 badge($('bv'),r.vmix.ok,r.vmix.ok?'Terhubung':'Belum');$('mv').textContent=r.vmix.ok?r.vmix.version+' · '+r.vmix.inputs+' input':r.vmix.error;
 badge($('bo'),r.obs.ok,r.obs.ok?'Terhubung':(r.obs.needPass?'Perlu password':'Belum'));$('mo').textContent=r.obs.ok?r.obs.version:r.obs.error;}
document.addEventListener('click',async e=>{
 const b=e.target.closest('button[data-c]');
 if(b){navigator.clipboard.writeText(b.dataset.c).then(()=>{b.textContent='Tersalin ✓';setTimeout(()=>b.textContent='Salin',1500)});return}
 const a=e.target.closest('button[data-add]');if(!a)return;const old=a.textContent;a.disabled=true;a.textContent='…';
 const r=await post('/klm/api/add-'+a.dataset.add,{url:a.dataset.u,name:a.dataset.t,pass:$('op').value});a.disabled=false;a.textContent=old;
 if(r.ok)toast(r.already?'Sudah ada di '+(a.dataset.add==='vmix'?'vMix':'OBS')+' ✓':(a.dataset.add==='vmix'?'Ditambahkan ke vMix sebagai input "'+a.dataset.t+'" ✓':'Ditambahkan ke OBS (scene "'+r.scene+'") ✓'));
 else toast('Gagal: '+r.error,9000);check();});
$('re').onclick=check;$('ok2').onclick=check;
document.querySelectorAll('[data-qr]').forEach(d=>{try{d.innerHTML=KMQR.svg(d.dataset.qr,{border:2})}catch(e){}});
fetch('/klm/api/obs-pass').then(r=>r.json()).then(j=>{if(j.pass)$('op').value=j.pass;check()}).catch(check);
</script></body></html>)HTML";
}

static std::string obs_cfg_file(const ConnectPage& cp) { return path_join(cp.data_dir, "obs.json"); }
static json obs_cfg(const ConnectPage& cp) { std::string s; if (read_file(obs_cfg_file(cp), s)) { json j = json::parse(s, nullptr, false); if (!j.is_discarded()) return j; } return json::object(); }

bool connect_routes(const ConnectPage& cp, Request& req, Response& res) {
  const std::string& p = req.path;
  if (p == "/klm/connect" || p == "/klm/connect/") { res.text(page_html(cp), 200, "text/html; charset=utf-8"); return true; }
  if (p == "/klm/qr.js") { std::string base = getenv("KLM_ASSETS") ? getenv("KLM_ASSETS") : exe_dir(); res.file = path_join(path_join(base, "klm"), "qr.js"); res.headers["Content-Type"] = "application/javascript"; if (!file_exists(res.file)) res.file = path_join(base, "qr.js"); return true; }
  if (p == "/klm/api/obs-pass") { res.json(json({{"pass", obs_cfg(cp).value("password", "")}}).dump()); return true; }
  if (!starts_with(p, "/klm/api/")) return false;
  req.read_body(1 << 20);
  json b = json::parse(req.body.empty() ? "{}" : req.body, nullptr, false); if (b.is_discarded()) b = json::object();
  json oc = obs_cfg(cp);
  std::string ohost = oc.value("host", "127.0.0.1"); int oport = oc.value("port", 4455);
  auto pass_of = [&](const std::string& k) { std::string v = b.value(k, ""); return v.empty() ? oc.value("password", "") : v; };
  auto save_pass = [&](const std::string& v) { if (v.empty()) return; oc["password"] = v; write_file(obs_cfg_file(cp), oc.dump()); };

  if (p == "/klm/api/check") {
    json out;
    auto r = vmix_get("127.0.0.1", 8088, "", 2500);
    if (r.status == 200) out["vmix"] = {{"ok", true}, {"version", trim("vMix " + tag(r.body, "version") + " " + tag(r.body, "edition"))}, {"inputs", count_inputs(r.body)}};
    else out["vmix"] = {{"ok", false}, {"error", r.status ? "vMix menjawab " + std::to_string(r.status) : "vMix belum terbuka, atau Web Controller vMix belum aktif (vMix → Settings → Web Controller → centang Enable, port 8088)."}};
    ObsClient oc2; std::string err; bool np = false; std::string pw = pass_of("obsPass");
    if (!cp.obs) out["obs"] = {{"ok", false}, {"needPass", false}, {"error", "tidak dipakai"}};
    else if (oc2.open(ohost, oport, pw, 0, err, np)) {
      std::string v; try { v = oc2.request("GetVersion").value("obsVersion", ""); } catch (...) {}
      out["obs"] = {{"ok", true}, {"version", "OBS " + v}};
      if (!b.value("obsPass", "").empty()) save_pass(pw);
    } else out["obs"] = {{"ok", false}, {"needPass", np}, {"error", err}};
    res.json(out.dump()); return true;
  }
  if (p == "/klm/api/add-vmix") {
    std::string url = b.value("url", ""), name = b.value("name", "");
    auto before = vmix_get("127.0.0.1", 8088, "", 2500);
    if (before.status != 200) { res.json(json({{"ok", false}, {"error", "vMix tidak terhubung. Aktifkan Web Controller: vMix → Settings → Web Controller → Enable (port 8088)."}}).dump()); return true; }
    if (before.body.find(url) != std::string::npos) { res.json(R"J({"ok":true,"already":true})J"); return true; }
    size_t bn = count_inputs(before.body);
    vmix_get("127.0.0.1", 8088, "?Function=AddInput&Value=" + url_encode("Browser|" + url));
    std::string num;
    for (int i = 0; i < 12 && num.empty(); i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
      auto x = vmix_get("127.0.0.1", 8088, "");
      if (x.status == 200 && count_inputs(x.body) > bn) {
        size_t last = x.body.rfind("<input ");
        std::smatch m; std::string seg = x.body.substr(last, 300);
        if (std::regex_search(seg, m, std::regex("number=\"(\\d+)\""))) num = m[1];
      }
    }
    if (!num.empty() && !name.empty()) vmix_get("127.0.0.1", 8088, "?Function=SetInputName&Input=" + num + "&Value=" + url_encode(name));
    res.json(json({{"ok", true}, {"input", num}}).dump()); return true;
  }
  if (p == "/klm/api/add-obs") {
    std::string url = b.value("url", ""), name = b.value("name", "Browser"), pw = pass_of("pass");
    ObsClient o; std::string err; bool np = false;
    if (!o.open(ohost, oport, pw, 0, err, np)) { res.json(json({{"ok", false}, {"error", err}, {"needPass", np}}).dump()); return true; }
    try {
      json sc = o.request("GetCurrentProgramScene");
      std::string scene = sc.value("currentProgramSceneName", sc.value("sceneName", ""));
      json list = json::object(); try { list = o.request("GetInputList", {{"inputKind", "browser_source"}}); } catch (...) {}
      bool has = false; if (list.contains("inputs")) for (auto& x : list["inputs"]) if (x.value("inputName", "") == name) has = true;
      json st = {{"url", url}, {"width", 1920}, {"height", 1080}};
      if (has) { o.request("SetInputSettings", {{"inputName", name}, {"inputSettings", st}}); save_pass(pw); res.json(json({{"ok", true}, {"already", true}, {"scene", scene}}).dump()); return true; }
      st["fps"] = 30; st["reroute_audio"] = true; st["shutdown"] = false; st["restart_when_active"] = false;
      o.request("CreateInput", {{"sceneName", scene}, {"inputName", name}, {"inputKind", "browser_source"}, {"inputSettings", st}, {"sceneItemEnabled", true}});
      save_pass(pw);
      res.json(json({{"ok", true}, {"scene", scene}, {"name", name}}).dump());
    } catch (std::exception& e) { res.json(json({{"ok", false}, {"error", e.what()}}).dump()); }
    return true;
  }
  res.json(R"J({"error":"Tidak ditemukan"})J", 404);
  return true;
}

}  // namespace klm
