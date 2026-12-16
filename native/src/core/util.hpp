// KLM Studio native — utilitas: hash, base64, file, path, waktu, string
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <chrono>
#include <optional>

namespace klm {

std::string sha1_raw(const std::string& s);          // 20 byte
std::string sha256_raw(const std::string& s);        // 32 byte
std::string b64enc(const std::string& s);
std::string b64dec(const std::string& s);
std::string hex(const std::string& s);
uint64_t fnv1a(const std::string& s);

int64_t now_ms();
std::string base36(uint64_t v);
std::string rand_id(int n = 8);

// file
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
bool write_file_atomic(const std::string& path, const std::string& data);
bool file_exists(const std::string& path);
bool is_dir(const std::string& path);
bool make_dirs(const std::string& path);
bool remove_file(const std::string& path);
int64_t file_size(const std::string& path);
int64_t file_mtime_ms(const std::string& path);
std::vector<std::string> list_dir(const std::string& path);   // nama berkas saja
std::string path_join(const std::string& a, const std::string& b);
std::string base_name(const std::string& p);                  // tanpa folder
std::string ext_lower(const std::string& p);                  // ".png"
std::string exe_dir();
std::string app_data_dir(const std::string& appName);         // %APPDATA%\appName  /  ~/.config/appName
std::string temp_dir();

// string
std::string lower(std::string s);
bool starts_with(const std::string& s, const std::string& p);
bool ends_with(const std::string& s, const std::string& p);
std::string url_decode(const std::string& s);
std::string url_encode(const std::string& s);
std::string trim(const std::string& s);
std::string replace_all(std::string s, const std::string& a, const std::string& b);
std::string strip_bom(const std::string& s);
std::string mime_of(const std::string& path);

struct LocalIP { std::string name, address; bool virt = false; };
std::vector<LocalIP> local_ips();

void log(const std::string& s);

}  // namespace klm
