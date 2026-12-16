#include "net.hpp"
#include "util.hpp"
#include <cstring>
#include <sstream>

#ifdef _WIN32
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
typedef int socklen_t;
#define SOCKERR WSAGetLastError()
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#define INVALID_SOCKET (-1)
#define SOCKERR errno
#endif

namespace klm {

void net_init() {
#ifdef _WIN32
  static bool done = false; if (done) return; done = true;
  WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
  signal(SIGPIPE, SIG_IGN);
#endif
}
void sock_close(sock_t s) {
#ifdef _WIN32
  shutdown(s, SD_BOTH); closesocket(s);
#else
  shutdown(s, SHUT_RDWR); ::close(s);
#endif
}
static void set_timeout(sock_t s, int ms) {
#ifdef _WIN32
  DWORD t = ms; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
#else
  timeval tv{ms / 1000, (ms % 1000) * 1000}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}
static void set_nodelay(sock_t s) { int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one)); }
bool send_all(sock_t s, const char* d, size_t n) {
  while (n > 0) {
#ifdef _WIN32
    int r = ::send(s, d, (int)std::min<size_t>(n, 1 << 20), 0);
#else
    ssize_t r = ::send(s, d, n, MSG_NOSIGNAL);
#endif
    if (r <= 0) return false;
    d += r; n -= (size_t)r;
  }
  return true;
}
static int recv_some(sock_t s, char* b, int n) {
#ifdef _WIN32
  return ::recv(s, b, n, 0);
#else
  return (int)::recv(s, b, (size_t)n, 0);
#endif
}

std::map<std::string, std::string> parse_query(const std::string& q) {
  std::map<std::string, std::string> m; size_t i = 0;
  while (i < q.size()) {
    size_t a = q.find('&', i); if (a == std::string::npos) a = q.size();
    std::string kv = q.substr(i, a - i); size_t e = kv.find('=');
    if (!kv.empty()) m[url_decode(e == std::string::npos ? kv : kv.substr(0, e))] = e == std::string::npos ? "" : url_decode(kv.substr(e + 1));
    i = a + 1;
  }
  return m;
}

// ---------- Request body ----------
bool Request::read_body(size_t limit) {
  if (body_read) return true;
  body_read = true;
  if (content_length <= 0) { body = pending; pending.clear(); return true; }
  if ((size_t)content_length > limit) return false;
  body.swap(pending); body.reserve((size_t)content_length);
  char buf[65536];
  set_timeout(sock, 30000);
  while ((int64_t)body.size() < content_length) {
    int r = recv_some(sock, buf, (int)std::min<int64_t>(sizeof(buf), content_length - (int64_t)body.size()));
    if (r <= 0) return false;
    body.append(buf, (size_t)r);
  }
  if ((int64_t)body.size() > content_length) body.resize((size_t)content_length);
  return true;
}
int64_t Request::body_to_file(const std::string& path, int64_t limit) {
  body_read = true;
  if (content_length > limit) return -2;
  FILE* f = nullptr;
#ifdef _WIN32
  std::wstring w; { int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0); w.resize(n); MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &w[0], n); }
  f = _wfopen(w.c_str(), L"wb");
#else
  f = fopen(path.c_str(), "wb");
#endif
  if (!f) return -1;
  int64_t got = (int64_t)pending.size(); fwrite(pending.data(), 1, pending.size(), f); pending.clear();
  char buf[1 << 16];
  set_timeout(sock, 60000);
  while (got < content_length) {
    int r = recv_some(sock, buf, (int)std::min<int64_t>(sizeof(buf), content_length - got));
    if (r <= 0) { fclose(f); remove_file(path); return -1; }
    fwrite(buf, 1, (size_t)r, f); got += r;
  }
  fclose(f);
  return got;
}
void Request::drain() {
  if (body_read) return;
  body_read = true;
  if (content_length <= 0) return;
  int64_t left = content_length - (int64_t)pending.size(); pending.clear();
  char buf[65536];
  while (left > 0) { int r = recv_some(sock, buf, (int)std::min<int64_t>(sizeof(buf), left)); if (r <= 0) break; left -= r; }
}

// ---------- SSE ----------
bool SseClient::write(const std::string& data) {
  if (!alive_) return false;
  std::lock_guard<std::mutex> l(mu_);
  if (!send_all(s_, data)) { alive_ = false; return false; }
  return true;
}
void SseClient::close() { if (alive_.exchange(false)) { std::lock_guard<std::mutex> l(mu_); sock_close(s_); } }

// ---------- WebSocket (server) ----------
bool WsConn::send_frame(int op, const std::string& d) {
  if (!alive_) return false;
  std::string h; h += (char)(0x80 | op);
  if (d.size() < 126) h += (char)d.size();
  else if (d.size() < 65536) { h += (char)126; h += (char)(d.size() >> 8); h += (char)(d.size() & 0xff); }
  else { h += (char)127; for (int i = 7; i >= 0; i--) h += (char)(((uint64_t)d.size() >> (i * 8)) & 0xff); }
  std::lock_guard<std::mutex> l(mu_);
  if (!send_all(s_, h) || !send_all(s_, d)) { alive_ = false; return false; }
  return true;
}
bool WsConn::send_text(const std::string& t) { return send_frame(1, t); }
void WsConn::ping() { send_frame(9, ""); }
void WsConn::close(int code) {
  if (!alive_) return;
  std::string p; p += (char)(code >> 8); p += (char)(code & 0xff);
  send_frame(8, p); alive_ = false; sock_close(s_);
}

// baca satu frame; mask=true bila frame dari klien (bermasker)
static bool read_exact(sock_t s, std::string& buf, size_t n) {
  char tmp[65536];
  while (buf.size() < n) { int r = recv_some(s, tmp, (int)std::min<size_t>(sizeof(tmp), n - buf.size() + 65536 / 2)); if (r <= 0) return false; buf.append(tmp, (size_t)r); }
  return true;
}
static bool ws_read_frame(sock_t s, std::string& buf, int& op, bool& fin, std::string& payload) {
  if (!read_exact(s, buf, 2)) return false;
  uint8_t b0 = (uint8_t)buf[0], b1 = (uint8_t)buf[1];
  fin = b0 & 0x80; op = b0 & 0x0f; bool masked = b1 & 0x80; uint64_t len = b1 & 0x7f; size_t hl = 2;
  if (len == 126) { if (!read_exact(s, buf, 4)) return false; len = ((uint8_t)buf[2] << 8) | (uint8_t)buf[3]; hl = 4; }
  else if (len == 127) { if (!read_exact(s, buf, 10)) return false; len = 0; for (int i = 0; i < 8; i++) len = (len << 8) | (uint8_t)buf[2 + i]; hl = 10; }
  if (len > (64u << 20)) return false;
  size_t mk = masked ? 4 : 0;
  if (!read_exact(s, buf, hl + mk + (size_t)len)) return false;
  payload = buf.substr(hl + mk, (size_t)len);
  if (masked) { const char* m = buf.data() + hl; for (size_t i = 0; i < payload.size(); i++) payload[i] ^= m[i % 4]; }
  buf.erase(0, hl + mk + (size_t)len);
  return true;
}

// ---------- server ----------
int HttpServer::listen(int want, int tries) {
  net_init();
  for (int p = want; p < want + tries; p++) {
    std::vector<sock_t> got;
    // IPv6 dual-stack (menerima juga IPv4)
    sock_t s6 = ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    bool ok6 = false;
    if (s6 != INVALID_SOCKET) {
      int no = 0; setsockopt(s6, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&no, sizeof(no));
#ifdef _WIN32
      int ex = 1; setsockopt(s6, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&ex, sizeof(ex));
#else
      int one = 1; setsockopt(s6, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
#endif
      sockaddr_in6 a{}; a.sin6_family = AF_INET6; a.sin6_addr = in6addr_any; a.sin6_port = htons((uint16_t)p);
      if (::bind(s6, (sockaddr*)&a, sizeof(a)) == 0 && ::listen(s6, 64) == 0) { ok6 = true; got.push_back(s6); }
      else sock_close(s6);
    }
    if (!ok6) {
      sock_t s4 = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      if (s4 == INVALID_SOCKET) continue;
#ifdef _WIN32
      int ex = 1; setsockopt(s4, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&ex, sizeof(ex));
#else
      int one = 1; setsockopt(s4, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
#endif
      sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = INADDR_ANY; a.sin_port = htons((uint16_t)p);
      if (::bind(s4, (sockaddr*)&a, sizeof(a)) == 0 && ::listen(s4, 64) == 0) got.push_back(s4);
      else { sock_close(s4); continue; }
    }
    ls_ = got; port_ = p; return p;
  }
  return 0;
}

void HttpServer::run_async() {
  for (sock_t l : ls_) {
    std::thread([this, l] {
      while (!stop_) {
        sockaddr_storage ss{}; socklen_t sl = sizeof(ss);
        sock_t c = ::accept(l, (sockaddr*)&ss, &sl);
        if (c == INVALID_SOCKET) { if (stop_) break; std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
        char ip[64] = {0};
        if (ss.ss_family == AF_INET6) inet_ntop(AF_INET6, &((sockaddr_in6*)&ss)->sin6_addr, ip, sizeof(ip));
        else inet_ntop(AF_INET, &((sockaddr_in*)&ss)->sin_addr, ip, sizeof(ip));
        std::string r = ip; if (starts_with(r, "::ffff:")) r = r.substr(7);
        std::thread(&HttpServer::serve, this, c, r).detach();
      }
    }).detach();
  }
}
void HttpServer::stop() { stop_ = true; for (sock_t l : ls_) sock_close(l); }

static const char* reason(int c) {
  switch (c) { case 101: return "Switching Protocols"; case 200: return "OK"; case 204: return "No Content"; case 206: return "Partial Content"; case 302: return "Found";
    case 400: return "Bad Request"; case 403: return "Forbidden"; case 404: return "Not Found"; case 409: return "Conflict"; case 413: return "Payload Too Large"; case 416: return "Range Not Satisfiable";
    case 500: return "Internal Server Error"; case 503: return "Service Unavailable"; default: return "OK"; }
}

std::shared_ptr<SseClient> HttpServer::begin_sse(Request& req, Response& res) {
  std::string h = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-cache, no-store\r\nConnection: keep-alive\r\nAccess-Control-Allow-Origin: *\r\nX-Accel-Buffering: no\r\n\r\n";
  send_all(req.sock, h);
  res.sse = std::make_shared<SseClient>(req.sock);
  return res.sse;
}

std::shared_ptr<WsConn> HttpServer::accept_ws(Request& req, Response& res) {
  std::string key = req.header("sec-websocket-key");
  if (key.empty() || lower(req.header("upgrade")) != "websocket") return nullptr;
  std::string acc = b64enc(sha1_raw(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
  send_all(req.sock, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + acc + "\r\n\r\n");
  res.ws = std::make_shared<WsConn>(req.sock);
  res.ws->remote = req.remote;
  return res.ws;
}

void HttpServer::serve(sock_t c, std::string remote) {
  set_nodelay(c);
  std::string buf; bool secure = false;
  char tmp[16384];
  for (;;) {
    set_timeout(c, 120000);
    size_t he;
    while ((he = buf.find("\r\n\r\n")) == std::string::npos) {
      if (buf.size() > 65536) { sock_close(c); return; }
      int r = recv_some(c, tmp, sizeof(tmp));
      if (r <= 0) { sock_close(c); return; }
      buf.append(tmp, (size_t)r);
    }
    // sambungan dari penerus HTTPS di aplikasi ini: baris pertama membawa IP asli HP
    if (buf.compare(0, 9, "KLMPROXY ") == 0 && (starts_with(remote, "127.") || remote == "::1" || starts_with(remote, "::ffff:127."))) {
      size_t e = buf.find("\r\n"); remote = buf.substr(9, e - 9); buf.erase(0, e + 2); secure = true;
      continue;
    }
    Request req; Response res;
    req.sock = c; req.remote = remote; req.secure = secure;
    std::istringstream hs(buf.substr(0, he));
    std::string line; std::getline(hs, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    { std::istringstream ls(line); std::string ver; ls >> req.method >> req.target >> ver; }
    while (std::getline(hs, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      size_t k = line.find(':'); if (k == std::string::npos) continue;
      req.headers[lower(trim(line.substr(0, k)))] = trim(line.substr(k + 1));
    }
    req.pending = buf.substr(he + 4); buf.clear();
    std::string cl = req.header("content-length");
    req.content_length = cl.empty() ? 0 : std::atoll(cl.c_str());
    if ((int64_t)req.pending.size() > req.content_length && req.content_length >= 0) { buf = req.pending.substr((size_t)std::max<int64_t>(0, req.content_length)); req.pending.resize((size_t)std::max<int64_t>(0, req.content_length)); }
    size_t qm = req.target.find('?');
    req.path = url_decode(qm == std::string::npos ? req.target : req.target.substr(0, qm));
    // '+' di path bukan spasi
    { std::string raw = qm == std::string::npos ? req.target : req.target.substr(0, qm); std::string o; for (size_t i = 0; i < raw.size(); i++) { if (raw[i] == '%' && i + 2 < raw.size()) { o += (char)std::stoi(raw.substr(i + 1, 2), nullptr, 16); i += 2; } else o += raw[i]; } req.path = o; }
    req.query_str = qm == std::string::npos ? "" : req.target.substr(qm + 1);
    req.query = parse_query(req.query_str);
    bool keep = lower(req.header("connection")) != "close";

    try { h_(req, res); } catch (std::exception& e) { res = Response(); res.text(std::string("Galat server: ") + e.what(), 500); }

    if (res.ws) {
      auto ws = res.ws;
      set_timeout(c, 0);
      std::string fb, msg; int op; bool fin; std::string pl; int mop = 0;
      while (ws->alive() && ws_read_frame(c, fb, op, fin, pl)) {
        if (op == 8) break;
        if (op == 9) { ws->send_frame(10, pl); continue; }
        if (op == 10) continue;
        if (op == 1 || op == 2) { msg = pl; mop = op; } else if (op == 0) msg += pl;
        if (fin && mop == 1 && ws->on_message) { try { ws->on_message(msg); } catch (...) {} }
      }
      bool was = ws->alive_.exchange(false);
      if (was) sock_close(c);
      if (ws->on_close) { try { ws->on_close(); } catch (...) {} }
      return;
    }
    if (res.sse) {
      auto sc = res.sse;
      set_timeout(c, 0);
      while (sc->alive()) { int r = recv_some(c, tmp, sizeof(tmp)); if (r <= 0) break; }
      sc->close();
      return;
    }
    req.drain();

    auto& H = res.headers;
    if (!H.count("Access-Control-Allow-Origin")) H["Access-Control-Allow-Origin"] = "*";
    if (!H.count("Cache-Control")) H["Cache-Control"] = "no-store";
    std::string out;
    if (!res.file.empty()) {
      int64_t size = file_size(res.file);
      if (size < 0) { res.text("Tidak ditemukan", 404); }
      else {
        if (!H.count("Content-Type")) H["Content-Type"] = mime_of(res.file);
        H["Accept-Ranges"] = "bytes";
        int64_t s = 0, e = size - 1; bool range = false;
        std::string rg = req.header("range");
        if (starts_with(rg, "bytes=")) {
          std::string r = rg.substr(6); size_t d = r.find('-');
          if (d != std::string::npos) {
            std::string a = r.substr(0, d), b = r.substr(d + 1);
            if (!a.empty()) s = std::atoll(a.c_str());
            if (!b.empty()) e = std::atoll(b.c_str());
            if (a.empty() && !b.empty()) { s = size - std::atoll(b.c_str()); e = size - 1; }
            range = true;
          }
        }
        if (range && s >= size) {
          out = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + std::to_string(size) + "\r\nContent-Length: 0\r\n\r\n";
          if (!send_all(c, out)) { sock_close(c); return; }
          continue;
        }
        e = std::min(e, size - 1); if (s < 0) s = 0;
        int code = range ? 206 : 200;
        if (range) H["Content-Range"] = "bytes " + std::to_string(s) + "-" + std::to_string(e) + "/" + std::to_string(size);
        H["Content-Length"] = std::to_string(e - s + 1);
        out = "HTTP/1.1 " + std::to_string(code) + " " + reason(code) + "\r\n";
        for (auto& kv : H) out += kv.first + ": " + kv.second + "\r\n";
        out += keep ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
        if (!send_all(c, out)) { sock_close(c); return; }
        if (req.method != "HEAD") {
          FILE* f = nullptr;
#ifdef _WIN32
          std::wstring w; { int n = MultiByteToWideChar(CP_UTF8, 0, res.file.c_str(), -1, nullptr, 0); w.resize(n); MultiByteToWideChar(CP_UTF8, 0, res.file.c_str(), -1, &w[0], n); }
          f = _wfopen(w.c_str(), L"rb");
#else
          f = fopen(res.file.c_str(), "rb");
#endif
          if (!f) { sock_close(c); return; }
#ifdef _WIN32
          _fseeki64(f, s, SEEK_SET);
#else
          fseeko(f, s, SEEK_SET);
#endif
          int64_t left = e - s + 1; static thread_local char fb[1 << 16];
          while (left > 0) {
            size_t n = fread(fb, 1, (size_t)std::min<int64_t>(sizeof(fb), left), f);
            if (n == 0 || !send_all(c, fb, n)) { fclose(f); sock_close(c); return; }
            left -= (int64_t)n;
          }
          fclose(f);
        }
        if (!keep) { sock_close(c); return; }
        continue;
      }
    }
    H["Content-Length"] = std::to_string(res.body.size());
    out = "HTTP/1.1 " + std::to_string(res.status) + " " + reason(res.status) + "\r\n";
    for (auto& kv : H) out += kv.first + ": " + kv.second + "\r\n";
    out += keep ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
    if (req.method != "HEAD") out += res.body;
    if (!send_all(c, out) || !keep) { sock_close(c); return; }
  }
}

// ---------- klien ----------
static sock_t connect_to(const std::string& host, int port, int timeout_ms, std::string& err) {
  net_init();
  addrinfo hints{}, *res = nullptr; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
  std::string h = host; if (h == "localhost") h = "127.0.0.1";
  if (getaddrinfo(h.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) { err = "alamat tidak dikenal"; return INVALID_SOCKET; }
  sock_t out = INVALID_SOCKET;
  for (auto* ai = res; ai && out == INVALID_SOCKET; ai = ai->ai_next) {
    sock_t s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s == INVALID_SOCKET) continue;
#ifdef _WIN32
    u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
#else
    int fl = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
    int r = ::connect(s, ai->ai_addr, (socklen_t)ai->ai_addrlen);
    bool ok = r == 0;
    if (!ok) {
      fd_set wf, ef; FD_ZERO(&wf); FD_ZERO(&ef); FD_SET(s, &wf); FD_SET(s, &ef);
      timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
      if (select((int)s + 1, nullptr, &wf, &ef, &tv) > 0 && FD_ISSET(s, &wf)) {
        int e = 0; socklen_t el = sizeof(e); getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&e, &el); ok = e == 0;
      }
    }
    if (ok) {
#ifdef _WIN32
      u_long b = 0; ioctlsocket(s, FIONBIO, &b);
#else
      int fl2 = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, fl2 & ~O_NONBLOCK);
#endif
      set_nodelay(s); out = s;
    } else sock_close(s);
  }
  freeaddrinfo(res);
  if (out == INVALID_SOCKET) err = "ECONNREFUSED";
  return out;
}

HttpResult http_get(const std::string& host, int port, const std::string& path, int timeout_ms) {
  HttpResult r;
  sock_t s = connect_to(host, port, timeout_ms, r.error);
  if (s == INVALID_SOCKET) return r;
  set_timeout(s, timeout_ms);
  std::string q = "GET " + path + " HTTP/1.0\r\nHost: " + host + ":" + std::to_string(port) + "\r\nUser-Agent: KLM\r\nConnection: close\r\n\r\n";
  if (!send_all(s, q)) { sock_close(s); r.error = "kirim gagal"; return r; }
  std::string all; char b[16384];
  for (;;) { int n = recv_some(s, b, sizeof(b)); if (n <= 0) break; all.append(b, (size_t)n); if (all.size() > (32u << 20)) break; }
  sock_close(s);
  size_t he = all.find("\r\n\r\n");
  if (he == std::string::npos) { r.error = all.empty() ? "timeout" : "jawaban rusak"; return r; }
  std::string head = all.substr(0, he); r.body = all.substr(he + 4);
  size_t sp = head.find(' '); r.status = sp == std::string::npos ? 0 : std::atoi(head.c_str() + sp + 1);
  if (lower(head).find("transfer-encoding: chunked") != std::string::npos) {
    std::string o; size_t i = 0;
    while (i < r.body.size()) { size_t e = r.body.find("\r\n", i); if (e == std::string::npos) break; size_t n = std::stoul(r.body.substr(i, e - i), nullptr, 16); if (!n) break; o += r.body.substr(e + 2, n); i = e + 2 + n + 2; }
    r.body = o;
  }
  return r;
}

bool WsClient::connect(const std::string& host, int port, const std::string& path, int timeout_ms, std::string& err) {
  s_ = connect_to(host, port, timeout_ms, err);
  if (s_ == INVALID_SOCKET) return false;
  std::string key = b64enc(rand_id(16));
  std::string q = "GET " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n\r\n";
  if (!send_all(s_, q)) { err = "kirim gagal"; sock_close(s_); return false; }
  set_timeout(s_, timeout_ms);
  char b[4096]; size_t he;
  while ((he = buf_.find("\r\n\r\n")) == std::string::npos) {
    int n = recv_some(s_, b, sizeof(b)); if (n <= 0) { err = "timeout"; sock_close(s_); return false; }
    buf_.append(b, (size_t)n);
  }
  if (buf_.find(" 101 ") == std::string::npos) { err = "ditolak"; sock_close(s_); return false; }
  buf_.erase(0, he + 4);
  set_timeout(s_, 0);
  alive_ = true;
  th_ = std::thread(&WsClient::loop, this);
  return true;
}
bool WsClient::send_text(const std::string& t) {
  if (!alive_) return false;
  std::string h; h += (char)0x81;
  if (t.size() < 126) h += (char)(0x80 | t.size());
  else if (t.size() < 65536) { h += (char)(0x80 | 126); h += (char)(t.size() >> 8); h += (char)(t.size() & 0xff); }
  else { h += (char)(0x80 | 127); for (int i = 7; i >= 0; i--) h += (char)(((uint64_t)t.size() >> (i * 8)) & 0xff); }
  std::string mk = rand_id(4); h += mk;
  std::string p = t; for (size_t i = 0; i < p.size(); i++) p[i] ^= mk[i % 4];
  std::lock_guard<std::mutex> l(mu_);
  return send_all(s_, h) && send_all(s_, p);
}
void WsClient::close() { if (alive_.exchange(false)) { sock_close(s_); } }
void WsClient::loop() {
  std::string msg, pl; int op; bool fin; int code = 1006;
  while (alive_ && ws_read_frame(s_, buf_, op, fin, pl)) {
    if (op == 8) { if (pl.size() >= 2) code = ((uint8_t)pl[0] << 8) | (uint8_t)pl[1]; break; }
    if (op == 9) { std::lock_guard<std::mutex> l(mu_); std::string h; h += (char)0x8A; h += (char)0x80; h.append(4, '\0'); send_all(s_, h.data(), 6); continue; }
    if (op == 1 || op == 2) msg = pl; else if (op == 0) msg += pl; else continue;
    if (fin && on_message) { try { on_message(msg); } catch (...) {} }
  }
  bool was = alive_.exchange(false);
  if (was) sock_close(s_);
  if (on_close) { try { on_close(code); } catch (...) {} }
}

}  // namespace klm
