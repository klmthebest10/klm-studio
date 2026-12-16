// KLM Studio native — klien obs-websocket v5 & vMix HTTP API, plus halaman "Sambungkan ke vMix / OBS"
#pragma once
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include "../../third_party/json.hpp"
#include "net.hpp"

namespace klm {
using json = nlohmann::json;

class ObsClient {
 public:
  ~ObsClient();
  // sambung + identifikasi; false bila gagal (err berisi pesan Indonesia, need_pass bila password diperlukan/salah)
  bool open(const std::string& host, int port, const std::string& password, uint32_t events, std::string& err, bool& need_pass, int timeout_ms = 4000);
  // kirim permintaan; lempar std::runtime_error bila gagal
  json request(const std::string& type, const json& data = json::object(), int timeout_ms = 4000);
  void close();
  bool alive() const { return ws_ && ws_->alive() && identified_; }
  std::string obs_ws_version;
  std::function<void(const std::string& type, const json& data)> on_event;
  std::function<void(int code)> on_close;
 private:
  std::shared_ptr<WsClient> ws_;
  std::mutex mu_; std::condition_variable cv_;
  bool identified_ = false; int close_code_ = 0; bool hello_ = false;
  json hello_d_;
  int rid_ = 1;
  struct Wait { bool done = false; bool ok = false; json data; std::string err; };
  std::map<std::string, std::shared_ptr<Wait>> waits_;
};

// vMix
HttpResult vmix_get(const std::string& host, int port, const std::string& q, int timeout_ms = 2500);
std::string xml_unescape(const std::string& s);

// rute bersama /klm/connect (halaman) & /klm/api/* — dipakai ketiga aplikasi
struct ConnectLink { std::string title, url, hint, input_name; bool input = false, lan_only = false, qr = false; };
struct ConnectPage {
  bool obs = true;   /* false = hanya vMix */ std::string app, lead, data_dir; std::function<std::vector<ConnectLink>()> links; };
bool connect_routes(const ConnectPage& cp, Request& req, Response& res);

}  // namespace klm
