// KLM Studio native — kerangka aplikasi: server + jendela (Windows: WebView2) / konsol (lainnya)
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "net.hpp"
#include "obs.hpp"
#include "util.hpp"

namespace klm {

// kumpulan klien SSE
class SseHub {
 public:
  void add(std::shared_ptr<SseClient> c) { std::lock_guard<std::mutex> l(mu_); v_.push_back(std::move(c)); }
  void send(const std::string& m, const std::function<bool(SseClient&)>& filter = nullptr) {
    std::vector<std::shared_ptr<SseClient>> cp;
    { std::lock_guard<std::mutex> l(mu_); v_.erase(std::remove_if(v_.begin(), v_.end(), [](auto& c) { return !c->alive(); }), v_.end()); cp = v_; }
    for (auto& c : cp) if (!filter || filter(*c)) c->write(m);
  }
  std::vector<std::shared_ptr<SseClient>> list() { std::lock_guard<std::mutex> l(mu_); v_.erase(std::remove_if(v_.begin(), v_.end(), [](auto& c) { return !c->alive(); }), v_.end()); return v_; }
  size_t size() { return list().size(); }
 private:
  std::mutex mu_; std::vector<std::shared_ptr<SseClient>> v_;
};

struct AppSpec {
  std::string name;            // "UTC Acara"
  std::string data_name;       // folder data di %APPDATA%
  int want_port = 0;
  std::string control_path;    // "/utc"
  std::string lead, help, bg = "#0b0d12";
  bool obs = true;             // false = halaman sambung hanya vMix
  // dipanggil sekali setelah port diketahui; kembalikan handler aplikasi
  std::function<std::function<bool(Request&, Response&)>(const std::string& data_dir, const std::string& assets, int port)> setup;
  std::function<std::vector<ConnectLink>(int port)> links;
  std::function<void()> shutdown;
};

int run_app(const AppSpec& spec, int argc, char** argv);

// berkas statis aman di dalam root (tanpa "..")
std::string safe_join(const std::string& root, const std::string& rel);

}  // namespace klm
