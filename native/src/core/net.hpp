// KLM Studio native — jaringan: server HTTP/1.1 (keep-alive, SSE, WebSocket, Range), klien HTTP & WebSocket
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
typedef SOCKET sock_t;
#else
typedef int sock_t;
#endif

namespace klm {

void net_init();
void sock_close(sock_t s);
bool send_all(sock_t s, const char* d, size_t n);
inline bool send_all(sock_t s, const std::string& d) { return send_all(s, d.data(), d.size()); }

// ---------- server ----------
struct Request {
  std::string method, target, path, query_str, remote; bool secure = false;
  std::map<std::string, std::string> headers;   // kunci huruf kecil
  std::map<std::string, std::string> query;
  sock_t sock{};
  std::string pending;            // byte body yang sudah terbaca bersama header
  int64_t content_length = 0;
  bool body_read = false;
  std::string body;
  std::string header(const std::string& k) const { auto i = headers.find(k); return i == headers.end() ? "" : i->second; }
  std::string q(const std::string& k) const { auto i = query.find(k); return i == query.end() ? "" : i->second; }
  bool read_body(size_t limit);                         // isi `body`; false bila terlalu besar / putus
  int64_t body_to_file(const std::string& path, int64_t limit);  // -1 gagal, -2 terlalu besar
  void drain();
};

class SseClient {
 public:
  explicit SseClient(sock_t s) : s_(s) {}
  bool write(const std::string& data);
  bool alive() const { return alive_; }
  void close();
  std::map<std::string, std::string> tags;  // mis. role, id
 private:
  sock_t s_; std::mutex mu_; std::atomic<bool> alive_{true};
  friend class HttpServer;
};

class WsConn {
 public:
  explicit WsConn(sock_t s) : s_(s) {}
  bool send_text(const std::string& t);
  void close(int code = 1000);
  bool alive() const { return alive_; }
  std::string remote;
  std::function<void(const std::string&)> on_message;
  std::function<void()> on_close;
  void ping();
 private:
  bool send_frame(int op, const std::string& d);
  sock_t s_; std::mutex mu_; std::atomic<bool> alive_{true};
  friend class HttpServer;
};

struct Response {
  int status = 200;
  std::map<std::string, std::string> headers;
  std::string body;
  std::string file;                 // kirim berkas (mendukung Range)
  std::shared_ptr<SseClient> sse;   // koneksi SSE (tetap terbuka)
  std::shared_ptr<WsConn> ws;       // koneksi WebSocket
  void json(const std::string& j, int code = 200) { status = code; headers["Content-Type"] = "application/json; charset=utf-8"; body = j; }
  void text(const std::string& t, int code = 200, const std::string& type = "text/plain; charset=utf-8") { status = code; headers["Content-Type"] = type; body = t; }
};

class HttpServer {
 public:
  using Handler = std::function<void(Request&, Response&)>;
  explicit HttpServer(Handler h) : h_(std::move(h)) {}
  // dengarkan port pertama yang kosong mulai `want` (IPv4+IPv6); kembalikan port atau 0
  int listen(int want, int tries = 40);
  void run_async();
  void stop();
  // SSE: mulai koneksi dan kirim header; handler lalu menyimpan pointer
  static std::shared_ptr<SseClient> begin_sse(Request& req, Response& res);
  static std::shared_ptr<WsConn> accept_ws(Request& req, Response& res);
  int port() const { return port_; }
 private:
  void serve(sock_t c, std::string remote);
  Handler h_;
  std::vector<sock_t> ls_;
  int port_ = 0;
  std::atomic<bool> stop_{false};
};

// ---------- klien ----------
struct HttpResult { int status = 0; std::string body; std::string error; };
HttpResult http_get(const std::string& host, int port, const std::string& path, int timeout_ms = 2500);

class WsClient {
 public:
  ~WsClient() { close(); if (th_.joinable()) { if (th_.get_id() == std::this_thread::get_id()) th_.detach(); else th_.join(); } }
  bool connect(const std::string& host, int port, const std::string& path, int timeout_ms, std::string& err);
  bool send_text(const std::string& t);
  void close();
  std::function<void(const std::string&)> on_message;
  std::function<void(int code)> on_close;
  bool alive() const { return alive_; }
 private:
  void loop();
  sock_t s_ = (sock_t)-1; std::mutex mu_; std::atomic<bool> alive_{false}; std::thread th_;
  std::string buf_;
};

// util
std::map<std::string, std::string> parse_query(const std::string& q);

}  // namespace klm
