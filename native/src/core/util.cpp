#include "util.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <shlobj.h>
#else
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <limits.h>
#endif

namespace fs = std::filesystem;
namespace klm {

// ---------------- SHA-1 ----------------
static inline uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }
std::string sha1_raw(const std::string& s) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::string m = s; uint64_t bl = (uint64_t)s.size() * 8;
  m += (char)0x80; while (m.size() % 64 != 56) m += (char)0;
  for (int i = 7; i >= 0; i--) m += (char)((bl >> (i * 8)) & 0xff);
  for (size_t c = 0; c < m.size(); c += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint8_t)m[c + i * 4] << 24 | (uint8_t)m[c + i * 4 + 1] << 16 | (uint8_t)m[c + i * 4 + 2] << 8 | (uint8_t)m[c + i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
      else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
      uint32_t t = rol(a, 5) + f + e + k + w[i]; e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e;
  }
  std::string out; for (int i = 0; i < 5; i++) for (int j = 3; j >= 0; j--) out += (char)((h[i] >> (j * 8)) & 0xff);
  return out;
}

// ---------------- SHA-256 ----------------
static const uint32_t K256[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static inline uint32_t ror(uint32_t v, int b) { return (v >> b) | (v << (32 - b)); }
std::string sha256_raw(const std::string& s) {
  uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  std::string m = s; uint64_t bl = (uint64_t)s.size() * 8;
  m += (char)0x80; while (m.size() % 64 != 56) m += (char)0;
  for (int i = 7; i >= 0; i--) m += (char)((bl >> (i * 8)) & 0xff);
  for (size_t c = 0; c < m.size(); c += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint8_t)m[c + i * 4] << 24 | (uint8_t)m[c + i * 4 + 1] << 16 | (uint8_t)m[c + i * 4 + 2] << 8 | (uint8_t)m[c + i * 4 + 3];
    for (int i = 16; i < 64; i++) { uint32_t s0 = ror(w[i-15],7)^ror(w[i-15],18)^(w[i-15]>>3), s1 = ror(w[i-2],17)^ror(w[i-2],19)^(w[i-2]>>10); w[i] = w[i-16]+s0+w[i-7]+s1; }
    uint32_t a=h[0],b=h[1],cc=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = ror(e,6)^ror(e,11)^ror(e,25), ch = (e&f)^(~e&g), t1 = hh+S1+ch+K256[i]+w[i];
      uint32_t S0 = ror(a,2)^ror(a,13)^ror(a,22), mj = (a&b)^(a&cc)^(b&cc), t2 = S0+mj;
      hh=g; g=f; f=e; e=d+t1; d=cc; cc=b; b=a; a=t1+t2;
    }
    h[0]+=a;h[1]+=b;h[2]+=cc;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
  }
  std::string out; for (int i = 0; i < 8; i++) for (int j = 3; j >= 0; j--) out += (char)((h[i] >> (j * 8)) & 0xff);
  return out;
}

// ---------------- base64 ----------------
static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64enc(const std::string& s) {
  std::string o; o.reserve((s.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < s.size(); i += 3) {
    uint32_t v = (uint8_t)s[i] << 16 | (uint8_t)s[i + 1] << 8 | (uint8_t)s[i + 2];
    o += B64[v >> 18]; o += B64[(v >> 12) & 63]; o += B64[(v >> 6) & 63]; o += B64[v & 63];
  }
  if (i + 1 == s.size()) { uint32_t v = (uint8_t)s[i] << 16; o += B64[v >> 18]; o += B64[(v >> 12) & 63]; o += "=="; }
  else if (i + 2 == s.size()) { uint32_t v = (uint8_t)s[i] << 16 | (uint8_t)s[i + 1] << 8; o += B64[v >> 18]; o += B64[(v >> 12) & 63]; o += B64[(v >> 6) & 63]; o += '='; }
  return o;
}
std::string b64dec(const std::string& s) {
  static int T[256]; static bool init = false;
  if (!init) { for (int i = 0; i < 256; i++) T[i] = -1; for (int i = 0; i < 64; i++) T[(uint8_t)B64[i]] = i; T['-'] = 62; T['_'] = 63; init = true; }
  std::string o; o.reserve(s.size() * 3 / 4);
  uint32_t v = 0; int n = 0;
  for (unsigned char c : s) { int d = T[c]; if (d < 0) continue; v = (v << 6) | d; n += 6; if (n >= 8) { n -= 8; o += (char)((v >> n) & 0xff); } }
  return o;
}
std::string hex(const std::string& s) { static const char* H = "0123456789abcdef"; std::string o; for (unsigned char c : s) { o += H[c >> 4]; o += H[c & 15]; } return o; }
uint64_t fnv1a(const std::string& s) { uint64_t h = 1469598103934665603ULL; for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; } return h; }

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string base36(uint64_t v) { const char* D = "0123456789abcdefghijklmnopqrstuvwxyz"; std::string o; do { o = D[v % 36] + o; v /= 36; } while (v); return o; }
std::string rand_id(int n) { static std::mt19937_64 rng(std::random_device{}() ^ (uint64_t)now_ms()); static std::mutex mu; std::lock_guard<std::mutex> l(mu); const char* D = "abcdefghijklmnopqrstuvwxyz0123456789"; std::string o; for (int i = 0; i < n; i++) o += D[rng() % 36]; return o; }

// ---------------- file ----------------
static fs::path P(const std::string& s) {
#if defined(_WIN32)
  return fs::u8path(s);
#else
  return fs::path(s);
#endif
}
static std::string S(const fs::path& p) {
#if defined(_WIN32)
  auto u = p.u8string(); return std::string(u.begin(), u.end());
#else
  return p.string();
#endif
}
bool read_file(const std::string& path, std::string& out) {
  std::ifstream f(P(path), std::ios::binary); if (!f) return false;
  std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true;
}
bool write_file(const std::string& path, const std::string& data) {
  std::ofstream f(P(path), std::ios::binary | std::ios::trunc); if (!f) return false;
  f.write(data.data(), (std::streamsize)data.size()); return (bool)f;
}
bool write_file_atomic(const std::string& path, const std::string& data) {
  std::string tmp = path + ".tmp";
  if (!write_file(tmp, data)) return false;
  std::error_code ec; fs::rename(P(tmp), P(path), ec);
  if (ec) { fs::remove(P(path), ec); fs::rename(P(tmp), P(path), ec); }
  return !ec;
}
bool file_exists(const std::string& path) { std::error_code ec; return fs::is_regular_file(P(path), ec); }
bool is_dir(const std::string& path) { std::error_code ec; return fs::is_directory(P(path), ec); }
bool make_dirs(const std::string& path) { std::error_code ec; fs::create_directories(P(path), ec); return is_dir(path); }
bool remove_file(const std::string& path) { std::error_code ec; return fs::remove(P(path), ec); }
int64_t file_size(const std::string& path) { std::error_code ec; auto s = fs::file_size(P(path), ec); return ec ? -1 : (int64_t)s; }
int64_t file_mtime_ms(const std::string& path) {
  std::error_code ec; auto t = fs::last_write_time(P(path), ec); if (ec) return 0;
  auto sys = std::chrono::time_point_cast<std::chrono::milliseconds>(t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
  return sys.time_since_epoch().count();
}
std::vector<std::string> list_dir(const std::string& path) {
  std::vector<std::string> v; std::error_code ec;
  for (auto& e : fs::directory_iterator(P(path), ec)) v.push_back(S(e.path().filename()));
  return v;
}
std::string path_join(const std::string& a, const std::string& b) { return S(P(a) / P(b)); }
std::string base_name(const std::string& p) { std::string s = replace_all(p, "\\", "/"); auto i = s.rfind('/'); return i == std::string::npos ? s : s.substr(i + 1); }
std::string ext_lower(const std::string& p) { std::string b = base_name(p); auto i = b.rfind('.'); return i == std::string::npos ? "" : lower(b.substr(i)); }
std::string exe_dir() {
#ifdef _WIN32
  wchar_t buf[MAX_PATH * 2]; DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
  return S(fs::path(std::wstring(buf, n)).parent_path());
#else
  char buf[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return "."; buf[n] = 0; return S(fs::path(buf).parent_path());
#endif
}
std::string app_data_dir(const std::string& appName) {
#ifdef _WIN32
  PWSTR p = nullptr; std::string base;
  if (SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p) == S_OK) { base = S(fs::path(p)); CoTaskMemFree(p); }
  if (base.empty()) base = exe_dir();
  return path_join(base, appName);
#else
  const char* h = getenv("HOME"); return path_join(path_join(h ? h : ".", ".config"), appName);
#endif
}
std::string temp_dir() { std::error_code ec; auto t = fs::temp_directory_path(ec); return ec ? "." : S(t); }

// ---------------- string ----------------
std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
bool starts_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool ends_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
std::string url_decode(const std::string& s) {
  std::string o; o.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { o += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16); i += 2; }
    else if (s[i] == '+') o += ' ';
    else o += s[i];
  }
  return o;
}
std::string url_encode(const std::string& s) {
  static const char* H = "0123456789ABCDEF"; std::string o;
  for (unsigned char c : s) { if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c; else { o += '%'; o += H[c >> 4]; o += H[c & 15]; } }
  return o;
}
std::string trim(const std::string& s) { size_t a = s.find_first_not_of(" \t\r\n"); if (a == std::string::npos) return ""; size_t b = s.find_last_not_of(" \t\r\n"); return s.substr(a, b - a + 1); }
std::string replace_all(std::string s, const std::string& a, const std::string& b) { if (a.empty()) return s; size_t p = 0; while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); } return s; }
std::string strip_bom(const std::string& s) { return starts_with(s, "\xEF\xBB\xBF") ? s.substr(3) : s; }
std::string mime_of(const std::string& path) {
  static const std::pair<const char*, const char*> M[] = {
    {".html", "text/html; charset=utf-8"}, {".htm", "text/html; charset=utf-8"}, {".js", "text/javascript; charset=utf-8"}, {".mjs", "text/javascript; charset=utf-8"},
    {".css", "text/css; charset=utf-8"}, {".json", "application/json; charset=utf-8"}, {".webmanifest", "application/manifest+json"}, {".png", "image/png"},
    {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"}, {".gif", "image/gif"}, {".webp", "image/webp"}, {".svg", "image/svg+xml"}, {".ico", "image/x-icon"},
    {".woff", "font/woff"}, {".woff2", "font/woff2"}, {".ttf", "font/ttf"}, {".otf", "font/otf"}, {".txt", "text/plain; charset=utf-8"}, {".mp4", "video/mp4"}, {".m4v", "video/mp4"},
    {".webm", "video/webm"}, {".mov", "video/quicktime"}, {".ogv", "video/ogg"}, {".ogg", "audio/ogg"}, {".mp3", "audio/mpeg"}, {".wav", "audio/wav"}, {".xml", "application/xml; charset=utf-8"}};
  std::string e = ext_lower(path);
  for (auto& m : M) if (e == m.first) return m.second;
  return "application/octet-stream";
}

// ---------------- IP lokal ----------------
static bool is_virt(const std::string& n) {
  std::string l = lower(n);
  for (const char* k : {"vethernet", "virtualbox", "vmware", "hyper-v", "wsl", "zerotier", "tailscale", "hamachi", "npcap", "docker", "veth", "br-"}) if (l.find(k) != std::string::npos) return true;
  return false;
}
std::vector<LocalIP> local_ips() {
  std::vector<LocalIP> v;
#ifdef _WIN32
  ULONG sz = 16 * 1024; std::vector<char> buf(sz);
  auto* aa = (IP_ADAPTER_ADDRESSES*)buf.data();
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, aa, &sz) == ERROR_BUFFER_OVERFLOW) {
    buf.resize(sz); aa = (IP_ADAPTER_ADDRESSES*)buf.data();
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, aa, &sz) != NO_ERROR) return v;
  }
  for (auto* a = aa; a; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    char nm[256] = {0}; WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, nm, sizeof(nm) - 1, nullptr, nullptr);
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
      if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
      char ip[64]; inet_ntop(AF_INET, &((sockaddr_in*)u->Address.lpSockaddr)->sin_addr, ip, sizeof(ip));
      if (starts_with(ip, "169.254.")) continue;
      v.push_back({nm, ip, is_virt(nm)});
    }
  }
#else
  ifaddrs* ifa = nullptr;
  if (getifaddrs(&ifa) == 0) {
    for (auto* i = ifa; i; i = i->ifa_next) {
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
      char ip[64]; inet_ntop(AF_INET, &((sockaddr_in*)i->ifa_addr)->sin_addr, ip, sizeof(ip));
      if (starts_with(ip, "127.") || starts_with(ip, "169.254.")) continue;
      v.push_back({i->ifa_name, ip, is_virt(i->ifa_name)});
    }
    freeifaddrs(ifa);
  }
#endif
  std::stable_sort(v.begin(), v.end(), [](const LocalIP& a, const LocalIP& b) {
    if (a.virt != b.virt) return !a.virt;
    return starts_with(a.address, "192.168.") && !starts_with(b.address, "192.168.");
  });
  return v;
}

void log(const std::string& s) { static std::mutex mu; std::lock_guard<std::mutex> l(mu); std::cerr << s << std::endl; }

}  // namespace klm
