// Jendela Windows: Win32 + WebView2 (Edge bawaan Windows 10/11). Tanpa WebView2 → panel dibuka di browser.
#ifdef _WIN32
#include "app.hpp"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>
#include <fstream>
#include <thread>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

int klm_main(int argc, char** argv);

namespace klm {

static std::wstring W(const std::string& s) { if (s.empty()) return L""; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }
static std::string U8(const wchar_t* w) { if (!w) return ""; int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr); std::string s(n > 0 ? n - 1 : 0, 0); if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr); return s; }

enum { ID_BROWSER = 101, ID_CONNECT, ID_FOLDER, ID_RELOAD, ID_COPY_MAIN, ID_HELP, ID_EXIT, ID_ZOOM_IN, ID_ZOOM_OUT, ID_ZOOM_0, ID_FULL };

struct WebWin {
  HWND hwnd = nullptr;
  ComPtr<ICoreWebView2Controller> ctl;
  ComPtr<ICoreWebView2> wv;
  std::wstring url;
  bool main = false;
};

static const AppSpec* G_SPEC = nullptr;
static std::string G_DATA, G_ROOT;
static int G_PORT = 0;
static ComPtr<ICoreWebView2Environment> G_ENV;
static bool G_ENV_FAILED = false;
static std::vector<WebWin*> G_WINS;
static HWND G_MAIN = nullptr;
static std::wstring G_CLASS;
static HMENU G_MENU = nullptr;
static bool G_FULL = false; static WINDOWPLACEMENT G_WP{sizeof(WINDOWPLACEMENT)};

static std::string base_url() { return "http://127.0.0.1:" + std::to_string(G_PORT); }
static void open_browser(const std::string& u) { ShellExecuteW(nullptr, L"open", W(u).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
static void copy_text(HWND h, const std::string& s) {
  std::wstring w = W(s);
  if (!OpenClipboard(h)) return;
  EmptyClipboard();
  HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
  if (g) { memcpy(GlobalLock(g), w.c_str(), (w.size() + 1) * sizeof(wchar_t)); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
  CloseClipboard();
}
static WebWin* win_of(HWND h) { for (auto w : G_WINS) if (w->hwnd == h) return w; return nullptr; }

static void attach_webview(WebWin* w) {
  if (!G_ENV) return;
  G_ENV->CreateCoreWebView2Controller(w->hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([w](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
    if (FAILED(hr) || !c) { open_browser(U8(w->url.c_str())); return S_OK; }
    w->ctl = c; c->get_CoreWebView2(&w->wv);
    ComPtr<ICoreWebView2Controller2> c2;
    if (SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c2)))) { COREWEBVIEW2_COLOR bg{255, 11, 13, 18}; c2->put_DefaultBackgroundColor(bg); }
    ComPtr<ICoreWebView2Settings> st;
    if (SUCCEEDED(w->wv->get_Settings(&st))) { st->put_IsStatusBarEnabled(FALSE); st->put_AreDevToolsEnabled(TRUE); st->put_IsZoomControlEnabled(TRUE); }
    RECT r; GetClientRect(w->hwnd, &r); c->put_Bounds(r);
    // F2 / F5 / F11 tetap jalan saat fokus di dalam halaman
    c->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>([w](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* a) -> HRESULT {
      COREWEBVIEW2_KEY_EVENT_KIND k; a->get_KeyEventKind(&k);
      if (k != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN) return S_OK;
      UINT vk = 0; a->get_VirtualKey(&vk);
      int id = vk == VK_F2 ? ID_CONNECT : vk == VK_F11 ? ID_FULL : 0;
      if (vk == VK_F5) { if (w->wv) w->wv->Reload(); a->put_Handled(TRUE); return S_OK; }
      if (id) { a->put_Handled(TRUE); PostMessageW(G_MAIN, WM_COMMAND, id, 0); }
      return S_OK;
    }).Get(), nullptr);
    // tautan baru (target=_blank / window.open) → browser biasa, kecuali halaman aplikasi ini sendiri
    w->wv->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
      LPWSTR u = nullptr; a->get_Uri(&u); std::string s = U8(u); CoTaskMemFree(u);
      a->put_Handled(TRUE); open_browser(s); return S_OK;
    }).Get(), nullptr);
    w->wv->add_DocumentTitleChanged(Callback<ICoreWebView2DocumentTitleChangedEventHandler>([w](ICoreWebView2* s, IUnknown*) -> HRESULT {
      LPWSTR t = nullptr; s->get_DocumentTitle(&t);
      std::wstring title = W(G_SPEC->name); if (t && *t && !w->main) title = t;
      SetWindowTextW(w->hwnd, title.c_str()); CoTaskMemFree(t); return S_OK;
    }).Get(), nullptr);
    // izinkan kamera/mikrofon/clipboard untuk halaman lokal
    w->wv->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) -> HRESULT {
      LPWSTR u = nullptr; a->get_Uri(&u); std::string s = U8(u); CoTaskMemFree(u);
      if (starts_with(s, "http://127.0.0.1:") || starts_with(s, "http://localhost:")) a->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW);
      return S_OK;
    }).Get(), nullptr);
    w->wv->Navigate(w->url.c_str());
    return S_OK;
  }).Get());
}

static WebWin* open_window(const std::string& url, int cw, int ch, bool is_main) {
  if (!is_main) for (auto w : G_WINS) if (!w->main && U8(w->url.c_str()) == url) { ShowWindow(w->hwnd, SW_RESTORE); SetForegroundWindow(w->hwnd); return w; }
  if (G_ENV_FAILED && !is_main) { open_browser(url); return nullptr; }
  auto w = new WebWin; w->url = W(url); w->main = is_main;
  HMENU menu = nullptr;
  if (is_main) {
    menu = CreateMenu();
    HMENU app = CreatePopupMenu(), view = CreatePopupMenu();
    AppendMenuW(app, MF_STRING, ID_CONNECT, G_SPEC->obs ? L"Sambungkan ke vMix / OBS…\tF2" : L"Sambungkan ke vMix & HP…\tF2");
    AppendMenuW(app, MF_STRING, ID_COPY_MAIN, L"Salin alamat utama");
    AppendMenuW(app, MF_STRING, ID_BROWSER, L"Buka panel di browser");
    AppendMenuW(app, MF_STRING, ID_FOLDER, L"Buka folder data");
    AppendMenuW(app, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(app, MF_STRING, ID_EXIT, L"Keluar");
    AppendMenuW(view, MF_STRING, ID_RELOAD, L"Muat ulang\tF5");
    AppendMenuW(view, MF_STRING, ID_ZOOM_IN, L"Perbesar\tCtrl+=");
    AppendMenuW(view, MF_STRING, ID_ZOOM_OUT, L"Perkecil\tCtrl+-");
    AppendMenuW(view, MF_STRING, ID_ZOOM_0, L"Ukuran normal\tCtrl+0");
    AppendMenuW(view, MF_STRING, ID_FULL, L"Layar penuh\tF11");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)app, L"&Aplikasi");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)view, L"&Tampilan");
    AppendMenuW(menu, MF_STRING, ID_HELP, L"&Bantuan");
  }
  if (is_main) G_MENU = menu;
  HWND owner = is_main ? nullptr : G_MAIN;
  w->hwnd = CreateWindowExW(0, G_CLASS.c_str(), W(G_SPEC->name).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, cw, ch, owner, menu, GetModuleHandleW(nullptr), nullptr);
  G_WINS.push_back(w);
  if (is_main) G_MAIN = w->hwnd;
  ShowWindow(w->hwnd, is_main ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
  UpdateWindow(w->hwnd);
  attach_webview(w);
  return w;
}

static void show_help(HWND h) {
  std::string t = G_SPEC->help.empty() ? "Tekan F2 → ➕ vMix / ➕ OBS untuk menambah input otomatis." : G_SPEC->help;
  t += "\n\nAlamat panel: " + base_url() + G_SPEC->control_path + "\nFolder data: " + G_DATA + "\n\nVersi native C++ (tanpa Electron).";
  MessageBoxW(h, W(t).c_str(), W(G_SPEC->name + " — Bantuan").c_str(), MB_OK | MB_ICONINFORMATION);
}

static void toggle_full(HWND h) {
  LONG st = GetWindowLongW(h, GWL_STYLE);
  if (!G_FULL) {
    MONITORINFO mi{sizeof(mi)};
    if (GetWindowPlacement(h, &G_WP) && GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi)) {
      SetWindowLongW(h, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW); SetMenu(h, nullptr);
      SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
      G_FULL = true;
    }
  } else {
    SetWindowLongW(h, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(h, &G_WP);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    SetMenu(h, G_MENU);
    G_FULL = false;
  }
}

static void command(HWND h, int id) {
  WebWin* w = win_of(G_MAIN);
  switch (id) {
    case ID_CONNECT: open_window(base_url() + "/klm/connect", 1040, 860, false); break;
    case ID_BROWSER: open_browser(base_url() + G_SPEC->control_path); break;
    case ID_COPY_MAIN: {
      auto links = G_SPEC->links(G_PORT);
      std::string u = links.empty() ? base_url() : replace_all(links[0].url, "{host}", "127.0.0.1");
      copy_text(h, u); MessageBoxW(h, W("Tersalin:\n" + u).c_str(), W(G_SPEC->name).c_str(), MB_OK | MB_ICONINFORMATION);
      break;
    }
    case ID_FOLDER: ShellExecuteW(nullptr, L"open", W(G_DATA).c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case ID_RELOAD: { WebWin* x = win_of(GetForegroundWindow()); if (!x) x = w; if (x && x->wv) x->wv->Reload(); break; }
    case ID_ZOOM_IN: case ID_ZOOM_OUT: case ID_ZOOM_0: {
      WebWin* x = win_of(GetForegroundWindow()); if (!x) x = w;
      if (x && x->ctl) { double z = 1; x->ctl->get_ZoomFactor(&z); z = id == ID_ZOOM_0 ? 1.0 : (id == ID_ZOOM_IN ? z * 1.1 : z / 1.1); x->ctl->put_ZoomFactor(std::max(0.3, std::min(3.0, z))); }
      break;
    }
    case ID_FULL: if (w) toggle_full(w->hwnd); break;
    case ID_HELP: show_help(h); break;
    case ID_EXIT: PostQuitMessage(0); break;
  }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
    case WM_SIZE: { WebWin* w = win_of(h); if (w && w->ctl) { RECT r; GetClientRect(h, &r); w->ctl->put_Bounds(r); } return 0; }
    case WM_MOVE: case WM_MOVING: { WebWin* w = win_of(h); if (w && w->ctl) w->ctl->NotifyParentWindowPositionChanged(); break; }
    case WM_COMMAND: command(h, LOWORD(wp)); return 0;
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); HBRUSH b = CreateSolidBrush(RGB(11, 13, 18)); FillRect((HDC)wp, &r, b); DeleteObject(b); return 1; }
    case WM_PAINT: {
      PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
      WebWin* w = win_of(h);
      if (w && !w->ctl) {
        RECT r; GetClientRect(h, &r); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(220, 225, 235));
        std::wstring t = G_ENV_FAILED ? W(G_SPEC->name + " berjalan.\n\nPanel dibuka di browser:\n" + base_url() + G_SPEC->control_path + "\n\nTekan F2 untuk menyambungkan ke vMix / OBS.\nJendela ini harus tetap terbuka selama siaran.\n\n(Pasang Microsoft Edge WebView2 Runtime agar panel tampil di jendela ini.)") : L"Memuat…";
        HFONT f = CreateFontW(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); HGDIOBJ o = SelectObject(dc, f);
        RECT tr = r; tr.top += 60; DrawTextW(dc, t.c_str(), -1, &tr, DT_CENTER | DT_WORDBREAK);
        SelectObject(dc, o); DeleteObject(f);
      }
      EndPaint(h, &ps); return 0;
    }
    case WM_CLOSE:
      if (h == G_MAIN) {
        if (MessageBoxW(h, W("Tutup " + G_SPEC->name + "?\nOverlay di vMix / OBS akan berhenti.").c_str(), W(G_SPEC->name).c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        PostQuitMessage(0); return 0;
      }
      break;
    case WM_DESTROY: {
      for (size_t i = 0; i < G_WINS.size(); i++) if (G_WINS[i]->hwnd == h) { if (G_WINS[i]->ctl) G_WINS[i]->ctl->Close(); delete G_WINS[i]; G_WINS.erase(G_WINS.begin() + i); break; }
      return 0;
    }
  }
  return DefWindowProcW(h, m, wp, lp);
}

int run_app(const AppSpec& spec, int argc, char** argv) {
  G_SPEC = &spec;
  net_init();
  // satu aplikasi saja: buka jendela yang sudah ada
  G_CLASS = W("KLMNative_" + replace_all(spec.data_name, " ", ""));
  HANDLE mtx = CreateMutexW(nullptr, TRUE, (L"Local\\" + G_CLASS).c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    HWND o = FindWindowW(G_CLASS.c_str(), nullptr);
    if (o) { ShowWindow(o, SW_RESTORE); SetForegroundWindow(o); }
    return 0;
  }
  (void)mtx;
  G_ROOT = app_data_dir(spec.data_name);
  G_DATA = path_join(G_ROOT, "data");
  make_dirs(G_DATA);
  std::string assets = exe_dir();
  int want = spec.want_port;
  for (int i = 1; i < argc; i++) if (std::string(argv[i]) == "--port" && i + 1 < argc) want = std::atoi(argv[++i]);

  std::function<bool(Request&, Response&)> handler;
  std::shared_ptr<HttpServer> srv;
  srv = std::make_shared<HttpServer>([&](Request& q, Response& r) {
    ConnectPage cp; cp.app = spec.name; cp.obs = spec.obs; cp.lead = spec.lead; cp.data_dir = G_DATA; cp.links = [&] { return spec.links(srv->port()); };
    if (connect_routes(cp, q, r)) return;
    if (handler && handler(q, r)) return;
    r.text("Tidak ditemukan", 404);
  });
  G_PORT = srv->listen(want);
  if (!G_PORT) { MessageBoxW(nullptr, L"Tidak ada port jaringan yang kosong. Tutup aplikasi lain lalu coba lagi.", W(spec.name).c_str(), MB_ICONERROR); return 1; }
  handler = spec.setup(G_DATA, assets, G_PORT);
  srv->run_async();

  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = G_CLASS.c_str();
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon;
  RegisterClassExW(&wc);

  ACCEL acc[] = {{FVIRTKEY, VK_F2, ID_CONNECT}, {FVIRTKEY, VK_F5, ID_RELOAD}, {FVIRTKEY, VK_F11, ID_FULL}, {FVIRTKEY | FCONTROL, VK_OEM_PLUS, ID_ZOOM_IN}, {FVIRTKEY | FCONTROL, VK_OEM_MINUS, ID_ZOOM_OUT}, {FVIRTKEY | FCONTROL, '0', ID_ZOOM_0}};
  HACCEL hacc = CreateAcceleratorTableW(acc, (int)(sizeof(acc) / sizeof(acc[0])));

  bool first = !file_exists(path_join(G_DATA, ".sudah-dibuka"));
  if (first) write_file(path_join(G_DATA, ".sudah-dibuka"), "1");
  std::string mainUrl = base_url() + spec.control_path;

  std::wstring udf = W(path_join(G_ROOT, "WebView2"));
  HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, udf.c_str(), nullptr,
    Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([first, mainUrl](HRESULT r, ICoreWebView2Environment* env) -> HRESULT {
      if (FAILED(r) || !env) { G_ENV_FAILED = true; if (G_MAIN) InvalidateRect(G_MAIN, nullptr, TRUE); open_browser(mainUrl); if (first) open_browser(base_url() + "/klm/connect"); return S_OK; }
      G_ENV = env;
      for (auto w : G_WINS) attach_webview(w);
      if (first) open_window(base_url() + "/klm/connect", 1040, 860, false);
      return S_OK;
    }).Get());
  if (FAILED(hr)) { G_ENV_FAILED = true; open_browser(mainUrl); if (first) open_browser(base_url() + "/klm/connect"); }
  open_window(mainUrl, 1400, 900, true);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    if (!TranslateAcceleratorW(G_MAIN, hacc, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  }
  if (spec.shutdown) spec.shutdown();
  ExitProcess(0);
  return 0;
}

}  // namespace klm

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  int argc = 0; LPWSTR* wv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::string> s; std::vector<char*> a;
  for (int i = 0; i < argc; i++) s.push_back(klm::U8(wv[i]));
  for (auto& x : s) a.push_back(&x[0]);
  LocalFree(wv);
  return klm_main(argc, a.data());
}
#endif
