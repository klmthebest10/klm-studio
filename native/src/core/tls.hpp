// Penerus HTTPS sederhana (mbedTLS): membuka TLS di satu port lalu meneruskan isinya ke server HTTP
// lokal aplikasi ini. Dipakai KLMCAM agar browser HP boleh memakai kamera tanpa aplikasi (butuh https).
#pragma once
#include <string>

namespace klm {

class TlsProxy {
 public:
  // want_port: port https yang diinginkan (dicoba beberapa port berikutnya); backend: port HTTP lokal.
  // Sertifikat buatan sendiri disimpan di data_dir (dibuat otomatis sekali).
  bool start(int want_port, int backend_port, const std::string& data_dir, std::string& err);
  int port() const { return port_; }
 private:
  int port_ = 0;
};

}  // namespace klm
