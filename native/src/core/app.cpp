#include "app.hpp"
#include <algorithm>
#include <iostream>
#include <thread>

namespace klm {

std::string safe_join(const std::string& root, const std::string& rel) {
  std::string r = replace_all(rel, "\\", "/");
  while (starts_with(r, "/")) r = r.substr(1);
  if (r.empty()) return "";
  size_t i = 0;
  while (i <= r.size()) {
    size_t j = r.find('/', i); if (j == std::string::npos) j = r.size();
    std::string seg = r.substr(i, j - i);
    if (seg == ".." || seg == "." || seg.find(':') != std::string::npos) return "";
    i = j + 1;
  }
  return path_join(root, r);
}

#ifndef _WIN32
int run_app(const AppSpec& spec, int argc, char** argv) {
  net_init();
  std::string data = argc > 2 ? argv[2] : app_data_dir(spec.data_name);
  make_dirs(data);
  std::string assets = exe_dir();
  if (const char* a = getenv("KLM_ASSETS")) assets = a;
  int want = argc > 1 ? std::atoi(argv[1]) : spec.want_port;
  std::function<bool(Request&, Response&)> h;
  std::shared_ptr<HttpServer> srv;
  srv = std::make_shared<HttpServer>([&](Request& q, Response& r) {
    ConnectPage cp; cp.app = spec.name; cp.obs = spec.obs; cp.lead = spec.lead; cp.data_dir = data; cp.links = [&] { return spec.links(srv->port()); };
    if (connect_routes(cp, q, r)) return;
    if (h && h(q, r)) return;
    r.text("Tidak ditemukan", 404);
  });
  int port = srv->listen(want);
  if (!port) { std::cerr << "Tidak ada port kosong" << std::endl; return 1; }
  h = spec.setup(data, assets, port);
  srv->run_async();
  std::cout << spec.name << " siap: http://127.0.0.1:" << port << spec.control_path << std::endl;
  for (auto& l : spec.links(port)) std::cout << "  " << l.title << ": " << replace_all(l.url, "{host}", "127.0.0.1") << std::endl;
  std::cout << "  Sambungkan ke vMix/OBS: http://127.0.0.1:" << port << "/klm/connect" << std::endl;
  for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
}
#endif

}  // namespace klm
