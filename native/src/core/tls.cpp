#include "tls.hpp"
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "net.hpp"
#include "util.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

namespace klm {

#ifdef _WIN32
using tsock = SOCKET;
#define TS_BAD INVALID_SOCKET
static void ts_close(tsock s) { closesocket(s); }
#else
using tsock = int;
#define TS_BAD (-1)
static void ts_close(tsock s) { ::close(s); }
#endif

struct TlsState {
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  std::mutex rng_mu;
  mbedtls_x509_crt crt;
  mbedtls_pk_context key;
  mbedtls_ssl_config conf;
  int backend = 0;
};

static int rng_locked(void* p, unsigned char* out, size_t n) {
  auto* st = (TlsState*)p;
  std::lock_guard<std::mutex> l(st->rng_mu);
  return mbedtls_ctr_drbg_random(&st->drbg, out, n);
}

static std::string mberr(int r) { char b[160]; mbedtls_strerror(r, b, sizeof(b)); return b; }

// sertifikat buatan sendiri (EC P-256, 10 tahun) — browser HP akan memberi peringatan sekali, pilih "Lanjutkan"
static bool make_cert(TlsState& st, const std::string& certf, const std::string& keyf, std::string& err) {
  int r;
  mbedtls_pk_context k; mbedtls_pk_init(&k);
  if ((r = mbedtls_pk_setup(&k, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))) ||
      (r = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(k), rng_locked, &st))) { err = "kunci: " + mberr(r); mbedtls_pk_free(&k); return false; }
  mbedtls_x509write_cert w; mbedtls_x509write_crt_init(&w);
  mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&w, &k);
  mbedtls_x509write_crt_set_issuer_key(&w, &k);
  mbedtls_x509write_crt_set_subject_name(&w, "CN=KLMCAM,O=KLM");
  mbedtls_x509write_crt_set_issuer_name(&w, "CN=KLMCAM,O=KLM");
  unsigned char serial[8]; rng_locked(&st, serial, sizeof(serial)); serial[0] &= 0x7f; serial[0] |= 1;
  mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof(serial));
  mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20351231235959");
  mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1);
  // nama alternatif: localhost + semua IP komputer ini
  std::vector<std::unique_ptr<mbedtls_x509_san_list>> nodes;
  std::vector<std::vector<unsigned char>> ipb;
  static const char LH[] = "localhost";
  auto add = [&](int type, const unsigned char* p, size_t n) {
    auto e = std::make_unique<mbedtls_x509_san_list>(); memset(e.get(), 0, sizeof(*e));
    e->node.type = type; e->node.san.unstructured_name.p = (unsigned char*)p; e->node.san.unstructured_name.len = n;
    if (!nodes.empty()) nodes.back()->next = e.get();
    nodes.push_back(std::move(e));
  };
  add(MBEDTLS_X509_SAN_DNS_NAME, (const unsigned char*)LH, sizeof(LH) - 1);
  ipb.push_back({127, 0, 0, 1});
  for (auto& i : local_ips()) { in_addr a{}; if (inet_pton(AF_INET, i.address.c_str(), &a) == 1) { auto* b = (unsigned char*)&a; ipb.push_back({b[0], b[1], b[2], b[3]}); } }
  for (auto& b : ipb) add(MBEDTLS_X509_SAN_IP_ADDRESS, b.data(), b.size());
  mbedtls_x509write_crt_set_subject_alternative_name(&w, nodes.front().get());
  std::vector<unsigned char> pem(8192), kp(4096);
  r = mbedtls_x509write_crt_pem(&w, pem.data(), pem.size(), rng_locked, &st);
  mbedtls_x509write_crt_free(&w);
  if (r) { err = "sertifikat: " + mberr(r); mbedtls_pk_free(&k); return false; }
  if ((r = mbedtls_pk_write_key_pem(&k, kp.data(), kp.size()))) { err = "simpan kunci: " + mberr(r); mbedtls_pk_free(&k); return false; }
  mbedtls_pk_free(&k);
  write_file(certf, std::string((char*)pem.data()));
  write_file(keyf, std::string((char*)kp.data()));
  return true;
}

static bool load_cert(TlsState& st, const std::string& dir, std::string& err) {
  std::string cf = path_join(dir, "klmcam-https.crt"), kf = path_join(dir, "klmcam-https.key");
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!file_exists(cf) || !file_exists(kf)) { if (!make_cert(st, cf, kf, err)) return false; }
    std::string c, k; read_file(cf, c); read_file(kf, k);
    mbedtls_x509_crt_free(&st.crt); mbedtls_x509_crt_init(&st.crt);
    mbedtls_pk_free(&st.key); mbedtls_pk_init(&st.key);
    int r = mbedtls_x509_crt_parse(&st.crt, (const unsigned char*)c.c_str(), c.size() + 1);
    if (!r) r = mbedtls_pk_parse_key(&st.key, (const unsigned char*)k.c_str(), k.size() + 1, nullptr, 0, rng_locked, &st);
    if (!r) return true;
    err = mberr(r); remove_file(cf); remove_file(kf);   // rusak → buat ulang
  }
  return false;
}

static tsock connect_backend(int port) {
  tsock s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == TS_BAD) return TS_BAD;
  sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(s, (sockaddr*)&a, sizeof(a)) != 0) { ts_close(s); return TS_BAD; }
  int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
  return s;
}

static void set_rcv_timeout(tsock s, int ms) {
#ifdef _WIN32
  DWORD t = ms; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
#else
  timeval tv{ms / 1000, (ms % 1000) * 1000}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}

static bool raw_send(tsock s, const char* d, size_t n) {
  while (n) {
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

static void handle(TlsState* st, tsock c, std::string ip) {
  mbedtls_net_context net; net.fd = (int)c;
  mbedtls_ssl_context ssl; mbedtls_ssl_init(&ssl);
  tsock b = TS_BAD;
  auto done = [&] { mbedtls_ssl_free(&ssl); if (b != TS_BAD) ts_close(b); ts_close(c); };
  if (mbedtls_ssl_setup(&ssl, &st->conf)) return done();
  mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv, nullptr);
  set_rcv_timeout(c, 10000);
  int r;
  while ((r = mbedtls_ssl_handshake(&ssl)) != 0) {
    if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) { log("[https] jabat tangan gagal " + ip + ": " + mberr(r)); return done(); }
  }
  set_rcv_timeout(c, 0);
  b = connect_backend(st->backend);
  if (b == TS_BAD) return done();
  std::string pre = "KLMPROXY " + ip + "\r\n";
  if (!raw_send(b, pre.data(), pre.size())) return done();
  std::vector<unsigned char> buf(32768);
  for (;;) {
    if (mbedtls_ssl_get_bytes_avail(&ssl) == 0) {
      fd_set rs; FD_ZERO(&rs); FD_SET(c, &rs); FD_SET(b, &rs);
      timeval tv{60, 0};
      int nf = (int)(c > b ? c : b) + 1;
      int k = ::select(nf, &rs, nullptr, nullptr, &tv);
      if (k < 0) break;
      if (k == 0) continue;
      if (FD_ISSET(b, &rs)) {
#ifdef _WIN32
        int n = ::recv(b, (char*)buf.data(), (int)buf.size(), 0);
#else
        int n = (int)::recv(b, buf.data(), buf.size(), 0);
#endif
        if (n <= 0) break;
        size_t off = 0; bool ok = true;
        while (off < (size_t)n) {
          int w = mbedtls_ssl_write(&ssl, buf.data() + off, (size_t)n - off);
          if (w == MBEDTLS_ERR_SSL_WANT_WRITE || w == MBEDTLS_ERR_SSL_WANT_READ) continue;
          if (w <= 0) { ok = false; break; }
          off += (size_t)w;
        }
        if (!ok) break;
      }
      if (!FD_ISSET(c, &rs)) continue;
    }
    int n = mbedtls_ssl_read(&ssl, buf.data(), buf.size());
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
    if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
    if (n <= 0) break;
    if (!raw_send(b, (const char*)buf.data(), (size_t)n)) break;
  }
  mbedtls_ssl_close_notify(&ssl);
  done();
}

bool TlsProxy::start(int want_port, int backend_port, const std::string& data_dir, std::string& err) {
  static TlsState* st = nullptr;
  if (!st) {
    st = new TlsState();
    psa_crypto_init();
    mbedtls_entropy_init(&st->ent); mbedtls_ctr_drbg_init(&st->drbg);
    mbedtls_x509_crt_init(&st->crt); mbedtls_pk_init(&st->key); mbedtls_ssl_config_init(&st->conf);
    const char* pers = "klmcam-https";
    int r = mbedtls_ctr_drbg_seed(&st->drbg, mbedtls_entropy_func, &st->ent, (const unsigned char*)pers, strlen(pers));
    if (r) { err = "rng: " + mberr(r); return false; }
    if (!load_cert(*st, data_dir, err)) return false;
    if ((r = mbedtls_ssl_config_defaults(&st->conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT))) { err = mberr(r); return false; }
    mbedtls_ssl_conf_rng(&st->conf, rng_locked, st);
    mbedtls_ssl_conf_max_tls_version(&st->conf, MBEDTLS_SSL_VERSION_TLS1_2);   // TLS 1.2 cukup & aman dipakai banyak thread
    if ((r = mbedtls_ssl_conf_own_cert(&st->conf, &st->crt, &st->key))) { err = mberr(r); return false; }
  }
  st->backend = backend_port;
  tsock ls = TS_BAD;
  for (int p = want_port; p < want_port + 20 && ls == TS_BAD; p++) {
    tsock s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == TS_BAD) break;
#ifdef _WIN32
    int ex = 1; setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&ex, sizeof(ex));
#else
    int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)p); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(s, (sockaddr*)&a, sizeof(a)) == 0 && ::listen(s, 64) == 0) { ls = s; port_ = p; }
    else ts_close(s);
  }
  if (ls == TS_BAD) { err = "port https tidak tersedia"; return false; }
  std::thread([ls] {
    for (;;) {
      sockaddr_in a{}; socklen_t al = sizeof(a);
      tsock c = ::accept(ls, (sockaddr*)&a, &al);
      if (c == TS_BAD) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
      char ip[64] = {0}; inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
      int one = 1; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
      std::thread(handle, st, c, std::string(ip)).detach();
    }
  }).detach();
  return true;
}

}  // namespace klm
