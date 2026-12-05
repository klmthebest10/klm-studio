package com.sayyidinabilal.tv;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.net.ConnectivityManager;
import android.net.NetworkInfo;
import android.net.Uri;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.ServiceWorkerClient;
import android.webkit.ServiceWorkerController;
import android.webkit.WebResourceResponse;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.URL;
import java.util.Calendar;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Layar TV Masjid — pembungkus WebView ringan untuk Android box.
 * - Layar penuh, layar tidak pernah mati, suara langsung aktif (tanpa sentuhan).
 * - Bisa dijadikan launcher (layar utama) sehingga langsung tampil saat box menyala.
 * - Tetap jalan saat internet putus: kerangka layar & media situs disimpan di penyimpanan box
 *   (ShellCache, MediaStore) + coba ulang otomatis.
 * - Menu box: tekan KEMBALI 3x cepat, atau tahan KEMBALI.
 */
public class MainActivity extends Activity {
    static final String DEFAULT_URL = "file:///android_asset/setup.html"; // alamat masjid diisi saat pertama dipasang
    static final String PREFS = "masjidtv";

    private FrameLayout root;
    private WebView web;
    private TextView offline;
    private final Handler h = new Handler(Looper.getMainLooper());
    private boolean pageFailed = false;
    private long[] backTimes = new long[3];
    private int lastReloadDay = -1;
    private BroadcastReceiver netRx;
    private ShellCache shell;
    private MediaStore media;
    private LanServer lan;
    /** Box RAM kecil (≤3 GB / low-RAM): hemat memori GPU. */
    private boolean lowRam() {
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
            android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
            am.getMemoryInfo(mi);
            return am.isLowRamDevice() || mi.totalMem < 3L * 1024 * 1024 * 1024;
        } catch (Exception e) { return true; }
    }
    /** Memori sistem menipis: minta halaman membuang cache gambar/slide, bebaskan cache WebView. */
    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (web == null) return;
        if (level >= TRIM_MEMORY_RUNNING_LOW) web.evaluateJavascript("window.tvTrimMemory&&tvTrimMemory()", null);
        if (level >= TRIM_MEMORY_RUNNING_CRITICAL) web.freeMemory();
    }
    private String host() { return Uri.parse(url()).getHost(); }
    private String origin() { Uri u = Uri.parse(url()); return u.getScheme() + "://" + u.getHost(); }

    private SharedPreferences prefs() { return getSharedPreferences(PREFS, MODE_PRIVATE); }
    private String url() { return prefs().getString("url", DEFAULT_URL); }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_FULLSCREEN
                | WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED
                | WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON);
        root = new FrameLayout(this);
        root.setBackgroundColor(Color.rgb(4, 37, 28));
        setContentView(root);

        offline = new TextView(this);
        offline.setTextColor(Color.WHITE);
        offline.setTextSize(20);
        offline.setGravity(Gravity.CENTER);
        offline.setPadding(40, 40, 40, 40);
        offline.setVisibility(View.GONE);

        saveNameExtra(getIntent());
        shell = new ShellCache(this);
        media = new MediaStore(this);
        // service worker situs juga mengambil kerangka dari salinan lokal (langsung tampil saat offline)
        if (Build.VERSION.SDK_INT >= 24) {
            try {
                ServiceWorkerController.getInstance().setServiceWorkerClient(new ServiceWorkerClient() {
                    @Override public WebResourceResponse shouldInterceptRequest(WebResourceRequest r) { WebResourceResponse m = media.serve(r); return m != null ? m : shell.serve(r.getMethod(), r.getUrl(), host()); }
                });
            } catch (Exception ignored) { }
        }
        lan = new LanServer(this, shell, new LanServer.Host() {
            @Override public void onLanEdit() { h.post(() -> { if (web != null) web.evaluateJavascript("window.tvLanEdit&&tvLanEdit()", null); }); }
            @Override public void onLanCommand(String json) { h.post(() -> { if (web != null) web.evaluateJavascript("window.tvLanCommand&&tvLanCommand(" + JSONObject.quote(json) + ")", null); }); }
        });
        lan.start();
        wifiLockOn();
        createWebView();
        root.addView(offline, new FrameLayout.LayoutParams(-1, -1));
        web.loadUrl(url());
        hideSystemUi();
        checkWebViewVersion();
        h.postDelayed(this::askAutostart, 8000);
        watchNetwork();
        h.postDelayed(dailyTick, 60_000);
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    private void createWebView() {
        if (web != null) { root.removeView(web); web.destroy(); }
        web = new WebView(this);
        web.setBackgroundColor(Color.rgb(4, 37, 28));
        // Tanpa layer tambahan: WebView menggambar langsung ke layar (layer hardware = gambar 2×/frame, video tak bisa overlay)
        web.setLayerType(View.LAYER_TYPE_NONE, null);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        // render sebelum tampil + prioritas penuh untuk proses render → animasi & video lebih mulus
        if (Build.VERSION.SDK_INT >= 23) web.getSettings().setOffscreenPreRaster(!lowRam());
        if (Build.VERSION.SDK_INT >= 26) web.setRendererPriorityPolicy(WebView.RENDERER_PRIORITY_IMPORTANT, false);
        web.setFocusable(true);
        web.setFocusableInTouchMode(true);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);   // adzan/murottal langsung berbunyi
        // gambar kamera CCTV MJPEG/JPG dari http di jaringan lokal (halaman tetap https)
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);
        s.setCacheMode(WebSettings.LOAD_DEFAULT);
        s.setLoadWithOverviewMode(true);
        s.setUseWideViewPort(true);
        s.setSupportZoom(false);
        s.setAllowFileAccess(true);
        s.setUserAgentString(s.getUserAgentString() + " MasjidTV-Android/" + BuildConfig.VERSION_NAME);
        web.addJavascriptInterface(new Bridge(), "MasjidTV");
        web.setWebChromeClient(new WebChromeClient());
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                String host = r.getUrl().getHost();
                Uri base = Uri.parse(url());
                return host != null && !host.equals(base.getHost()); // tetap di dalam layar TV
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) {
                // media situs dari penyimpanan box (bila sudah tersimpan), kerangka layar dari salinan lokal
                WebResourceResponse m = media.serve(r);
                return m != null ? m : shell.serve(r.getMethod(), r.getUrl(), host());
            }
            @Override public void onPageFinished(WebView v, String u) {
                if (lan != null && lan.hasEdit()) h.postDelayed(() -> web.evaluateJavascript("window.tvLanEdit&&tvLanEdit()", null), 4000);
                if (!pageFailed) offline.setVisibility(View.GONE);
            }
            @Override public void onReceivedError(WebView v, WebResourceRequest r, WebResourceError e) {
                if (r.isForMainFrame()) showOffline();
            }
            @Override public boolean onRenderProcessGone(WebView v, RenderProcessGoneDetail d) {
                // WebView crash / kehabisan memori → buat ulang tanpa menutup aplikasi
                h.post(() -> { createWebView(); web.loadUrl(url()); });
                return true;
            }
        });
        root.addView(web, 0, new FrameLayout.LayoutParams(-1, -1));
        web.requestFocus();
    }

    private void showOffline() {
        pageFailed = true;
        offline.setText("Menghubungkan ke " + Uri.parse(url()).getHost() + " …\n\nPeriksa koneksi internet / Wi-Fi Android box.\nMencoba lagi otomatis.\n\n(Tekan KEMBALI 3x untuk menu)");
        offline.setBackgroundColor(Color.rgb(4, 37, 28));
        offline.setVisibility(View.VISIBLE);
        h.removeCallbacks(retry);
        h.postDelayed(retry, 15_000);
    }

    private final Runnable retry = () -> {
        if (!pageFailed) return;
        pageFailed = false;
        web.loadUrl(url());
    };

    /** Muat ulang ringan sekali sehari (03:xx) agar memori box tetap lega. */
    private final Runnable dailyTick = new Runnable() {
        @Override public void run() {
            Calendar c = Calendar.getInstance();
            int day = c.get(Calendar.DAY_OF_YEAR);
            if (c.get(Calendar.HOUR_OF_DAY) == 3 && day != lastReloadDay) {
                lastReloadDay = day;
                web.reload();   // lepaskan memori; media tetap dari cache (tidak diunduh ulang)
            }
            h.postDelayed(this, 10 * 60_000);
        }
    };

    @SuppressWarnings("deprecation")
    private void watchNetwork() {
        netRx = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) {
                ConnectivityManager cm = (ConnectivityManager) getSystemService(CONNECTIVITY_SERVICE);
                NetworkInfo n = cm != null ? cm.getActiveNetworkInfo() : null;
                if (n != null && n.isConnected() && pageFailed) { h.removeCallbacks(retry); h.postDelayed(retry, 1500); }
            }
        };
        registerReceiver(netRx, new IntentFilter(ConnectivityManager.CONNECTIVITY_ACTION));
    }

    /** WebView lama (Chrome < 80) tidak sanggup menjalankan layar TV. */
    private void checkWebViewVersion() {
        Matcher m = Pattern.compile("Chrome/(\\d+)").matcher(web.getSettings().getUserAgentString());
        if (m.find() && Integer.parseInt(m.group(1)) < 80) {
            new AlertDialog.Builder(this)
                .setTitle("WebView perlu diperbarui")
                .setMessage("Versi Android System WebView di box ini terlalu lama (Chrome " + m.group(1) + "). "
                    + "Perbarui \"Android System WebView\" lewat Play Store agar layar TV tampil sempurna.")
                .setPositiveButton("Buka Play Store", (d, w) -> openSafe(new Intent(Intent.ACTION_VIEW,
                        Uri.parse("market://details?id=com.google.android.webview"))))
                .setNegativeButton("Nanti", null).show();
        }
    }

    /** Android 10+: aplikasi hanya boleh membuka diri saat box menyala bila diberi izin
     *  "Tampilkan di atas aplikasi lain". Ditanyakan sekali; bisa dibuka lagi dari menu box. */
    private boolean autostartOk() { return Build.VERSION.SDK_INT < 29 || Settings.canDrawOverlays(this); }
    private void askAutostart() {
        if (autostartOk() || prefs().getBoolean("autostart_asked", false)) return;
        prefs().edit().putBoolean("autostart_asked", true).apply();
        showAutostartDialog();
    }
    private void showAutostartDialog() {
        new AlertDialog.Builder(this)
            .setTitle("Buka otomatis saat box menyala")
            .setMessage(autostartOk() ? "Sudah aktif ✓ — Layar TV Masjid terbuka sendiri setiap box dinyalakan."
                : "Agar Layar TV Masjid langsung tampil setiap box dinyalakan, izinkan \"Tampilkan di atas aplikasi lain\" untuk aplikasi ini di layar berikutnya, lalu tekan KEMBALI.")
            .setPositiveButton(autostartOk() ? "OK" : "Buka pengaturan", (d, w) -> {
                if (autostartOk()) return;
                Intent i = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName()));
                try { startActivity(i); } catch (Exception e) {
                    try { startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName()))); }
                    catch (Exception e2) { openSafe(new Intent(Settings.ACTION_SETTINGS)); }
                }
            })
            .setNegativeButton("Nanti", null).show();
    }

    /** Dari skrip pemasang: am start ... --es url "masjidku.com" --es name "TV Mihrab" --es room "Lantai 1" */
    private boolean saveNameExtra(Intent i) {
        if (i == null) return false;
        String n = i.getStringExtra("name"), r = i.getStringExtra("room"), u = i.getStringExtra("url");
        SharedPreferences.Editor e = prefs().edit();
        boolean urlSet = false;
        if (u != null && !u.trim().isEmpty()) {
            u = u.trim();
            if (!u.startsWith("http")) u = "https://" + u;
            if (!u.contains("/tv")) u = u.replaceAll("/+$", "") + "/tv/";
            e.putString("url", u); urlSet = true;
        }
        if (n != null && !n.trim().isEmpty()) e.putString("dev_name", n.trim());
        if (r != null && !r.trim().isEmpty()) e.putString("dev_room", r.trim());
        e.apply();
        return urlSet;
    }
    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); if (saveNameExtra(i) && web != null) web.loadUrl(url()); }

    private void hideSystemUi() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f) hideSystemUi(); }
    @Override protected void onResume() { super.onResume(); web.onResume(); web.resumeTimers(); hideSystemUi(); }
    @Override protected void onPause() { super.onPause(); /* tetap jalan: jangan pause timer */ }
    @Override protected void onDestroy() { if (lan != null) lan.stop(); try { if (wifiLock != null && wifiLock.isHeld()) wifiLock.release(); } catch (Exception ignored) { } onDestroy0(); }

    // Wi-Fi mode latensi rendah / performa tinggi selama aplikasi tampil: menonaktifkan hemat-daya Wi-Fi
    // (penyebab utama paket datang bergelombang → siaran vMix/CCTV patah-patah). Tanpa mengubah pengaturan sistem.
    private WifiManager.WifiLock wifiLock;
    @SuppressWarnings("deprecation")
    private void wifiLockOn() {
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm == null) return;
            int mode = Build.VERSION.SDK_INT >= 29 ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY : WifiManager.WIFI_MODE_FULL_HIGH_PERF;
            wifiLock = wm.createWifiLock(mode, "masjidtv:siaran");
            wifiLock.setReferenceCounted(false);
            wifiLock.acquire();
        } catch (Exception ignored) { }
    }
    @SuppressWarnings("deprecation")
    String wifiJson() {
        try {
            JSONObject o = new JSONObject();
            ConnectivityManager cm = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
            NetworkInfo ni = cm == null ? null : cm.getActiveNetworkInfo();
            if (ni != null && ni.getType() == ConnectivityManager.TYPE_ETHERNET) return o.put("wired", true).toString();
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            WifiInfo wi = wm == null ? null : wm.getConnectionInfo();
            if (wi == null || wi.getRssi() <= -127 || (wi.getLinkSpeed() <= 0 && wi.getRssi() >= 0)) return o.put("none", true).toString();
            o.put("rssi", wi.getRssi()).put("link", wi.getLinkSpeed());
            if (Build.VERSION.SDK_INT >= 21) o.put("freq", wi.getFrequency());
            o.put("lock", wifiLock != null && wifiLock.isHeld());
            return o.toString();
        } catch (Exception e) { return "{}"; }
    }
    private void onDestroy0() { if (netRx != null) unregisterReceiver(netRx); h.removeCallbacksAndMessages(null); web.destroy(); super.onDestroy(); }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int k = e.getKeyCode();
        if (k == KeyEvent.KEYCODE_BACK || k == KeyEvent.KEYCODE_ESCAPE) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) {
                long now = System.currentTimeMillis();
                System.arraycopy(backTimes, 1, backTimes, 0, 2);
                backTimes[2] = now;
                if (now - backTimes[0] < 1500) { backTimes = new long[3]; showMenu(); return true; }
                // teruskan ke halaman (menutup panel admin bila terbuka)
                web.evaluateJavascript("document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))", null);
            } else if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 15) {
                showMenu(); // tahan tombol kembali ±1,5 detik
            }
            return true; // jangan keluar dari aplikasi
        }
        return super.dispatchKeyEvent(e);
    }

    private void showMenu() {
        String[] items = {"🔄 Muat ulang layar", "⚙ Panel admin masjid", "📶 Pengaturan Wi-Fi", "🛠 Pengaturan Android",
                "🏠 Pilih launcher / layar utama", "⏻ Buka otomatis saat box menyala", "📱 Atur dari HP (offline)", "🌐 Ganti alamat layar", "ℹ Tentang"};
        new AlertDialog.Builder(this).setTitle("Menu Layar TV Masjid").setItems(items, (d, i) -> {
            switch (i) {
                case 0: shell.refreshAsync(origin(), c -> h.post(() -> web.reload()), 0); break;
                case 1: web.evaluateJavascript("typeof openAdmin==='function'?openAdmin():location.hash='admin'", null); break;
                case 2: openSafe(new Intent(Settings.ACTION_WIFI_SETTINGS)); break;
                case 3: openSafe(new Intent(Settings.ACTION_SETTINGS)); break;
                case 4: openSafe(new Intent(Settings.ACTION_HOME_SETTINGS)); break;
                case 5: showAutostartDialog(); break;
                case 6: new AlertDialog.Builder(this).setTitle("Atur TV ini dari HP / PC")
                        .setMessage("Tanpa internet pun bisa: sambungkan HP/PC ke Wi-Fi yang sama dengan box ini, lalu buka di browser:\n\n" + (LanServer.url().isEmpty() ? "(box belum tersambung ke jaringan)" : LanServer.url()) + "\n\nAtau pasang aplikasi \"Admin Layar TV\" di HP (alamat-masjid/tv/admin-tv.apk) — box di Wi-Fi yang sama ditemukan otomatis.\n\nMasuk dengan password menu Setting situs.")
                        .setPositiveButton("OK", null).show(); break;
                case 7: askUrl(); break;
                default: Toast.makeText(this, "Layar TV Masjid " + BuildConfig.VERSION_NAME + "\n" + url(), Toast.LENGTH_LONG).show();
            }
        }).show();
    }

    private void askUrl() {
        EditText in = new EditText(this);
        in.setText(url());
        in.setSingleLine(true);
        new AlertDialog.Builder(this).setTitle("Alamat layar TV").setView(in)
            .setPositiveButton("Simpan", (d, w) -> {
                String u = in.getText().toString().trim();
                if (!u.startsWith("http")) u = "https://" + u;
                prefs().edit().putString("url", u).apply();
                web.loadUrl(u);
            })
                        .setNegativeButton("Batal", null).show();
    }

    private void openSafe(Intent i) {
        try { i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK); startActivity(i); }
        catch (Exception e) {
            try { startActivity(new Intent(Settings.ACTION_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); }
            catch (Exception ignored) { Toast.makeText(this, "Tidak tersedia di box ini", Toast.LENGTH_SHORT).show(); }
        }
    }

    /** Dipanggil dari halaman: window.MasjidTV.menu() / version() / reload() */
    class Bridge {
        /** halaman setup: simpan alamat layar TV masjid lalu buka */
        @JavascriptInterface public void setUrl(String u) {
            u = u == null ? "" : u.trim();
            if (u.isEmpty()) return;
            if (!u.startsWith("http")) u = "https://" + u;
            if (!u.contains("/tv")) u = u.replaceAll("/+$", "") + "/tv/";
            final String fu = u;
            prefs().edit().putString("url", fu).apply();
            h.post(() -> web.loadUrl(fu));
        }
        @JavascriptInterface public String currentUrl() { return url(); }
        @JavascriptInterface public void menu() { h.post(MainActivity.this::showMenu); }
        @JavascriptInterface public String version() { return BuildConfig.VERSION_NAME; }
        /** Ada versi baru di situs: unduh kerangka terbaru lalu muat ulang (hanya bila memang berubah). */
        @JavascriptInterface public void updateShell() {
            // Muat ulang bila berkas baru diunduh sekarang ATAU sudah terunduh diam-diam sebelumnya
            // (saat halaman dibuka) tetapi halaman masih menjalankan versi lama.
            if (shell.busy()) { h.postDelayed(this::updateShell, 4000); return; }
            shell.refreshAsync(origin(), changed -> { if (changed || shell.stale()) h.post(() -> web.reload()); }, 0);
        }
        /** Layar menerbitkan keadaannya untuk panel admin offline (HP di Wi-Fi yang sama). */
        @JavascriptInterface public String wifi() { return wifiJson(); }
        @JavascriptInterface public void publishState(String json) { if (lan != null) lan.publish(json); }
        @JavascriptInterface public String takeLanEdit() { return lan == null ? null : lan.takeEdit(); }
        @JavascriptInterface public String lanUrl() { return LanServer.url(); }
        /** Media di penyimpanan box: {mode:'box'|'stream', urls:[...]} → unduh di latar; status untuk panel box. */
        @JavascriptInterface public void mediaSync(String json) { media.sync(json); }
        @JavascriptInterface public String mediaStatus() { return media.status(); }
        @JavascriptInterface public void mediaClear() { media.clear(); }
        @JavascriptInterface public String deviceId() {
            try { String a = Settings.Secure.getString(getContentResolver(), Settings.Secure.ANDROID_ID); return a == null ? "" : a; } catch (Exception e) { return ""; }
        }
        @JavascriptInterface public String deviceName() {
            return prefs().getString("dev_name", "");
        }
        @JavascriptInterface public String deviceRoom() { return prefs().getString("dev_room", ""); }
        /** Jadwal mati/hidup: on=false → kecerahan minimum (bila TV mendukung), on=true → normal. */
        @JavascriptInterface public void screen(final boolean on, final boolean dim) {
            h.post(() -> {
                WindowManager.LayoutParams lp = getWindow().getAttributes();
                lp.screenBrightness = (!on && dim) ? 0.01f : WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE;
                getWindow().setAttributes(lp);
            });
        }
        @JavascriptInterface public void reload() { h.post(() -> { web.clearCache(false); web.loadUrl(url()); }); }
        /**
         * HTTP ke perangkat di jaringan lokal (gateway vMix) tanpa blokir "mixed content" https→http.
         * Asinkron: hasil dikirim ke window.__mtvcb[id]({status, body, location} | {error}).
         * Hanya alamat jaringan lokal (LAN/loopback) yang diizinkan.
         */
        @JavascriptInterface public void httpAsync(final String id, final String method, final String url, final String body, final String ctype) {
            new Thread(() -> {
                JSONObject j = new JSONObject();
                HttpURLConnection c = null;
                try {
                    URL u = new URL(url);
                    if (!"http".equals(u.getProtocol()) && !"https".equals(u.getProtocol())) throw new Exception("protokol tidak didukung");
                    InetAddress a = InetAddress.getByName(u.getHost());
                    if (!(a.isSiteLocalAddress() || a.isLoopbackAddress() || a.isLinkLocalAddress())) throw new Exception("hanya alamat jaringan lokal");
                    c = (HttpURLConnection) u.openConnection();
                    c.setRequestMethod(method);
                    c.setConnectTimeout(3000);
                    c.setReadTimeout(8000);
                    c.setUseCaches(false);
                    if (body != null && !body.isEmpty()) {
                        c.setDoOutput(true);
                        c.setRequestProperty("Content-Type", ctype);
                        OutputStream o = c.getOutputStream();
                        o.write(body.getBytes("UTF-8"));
                        o.close();
                    }
                    int st = c.getResponseCode();
                    InputStream in = st >= 400 ? c.getErrorStream() : c.getInputStream();
                    String b = "";
                    if (in != null) {
                        ByteArrayOutputStream bo = new ByteArrayOutputStream();
                        byte[] buf = new byte[8192]; int n;
                        while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
                        in.close();
                        b = bo.toString("UTF-8");
                    }
                    String loc = c.getHeaderField("Location");
                    j.put("status", st); j.put("body", b); j.put("location", loc == null ? "" : loc);
                } catch (Exception e) {
                    try { j.put("error", e.getMessage() == null ? e.toString() : e.getMessage()); } catch (Exception ignored) { }
                } finally { if (c != null) c.disconnect(); }
                final String js = "window.__mtvcb&&window.__mtvcb[" + JSONObject.quote(id) + "]&&window.__mtvcb[" + JSONObject.quote(id) + "](" + j.toString() + ")";
                h.post(() -> { if (web != null) web.evaluateJavascript(js, null); });
            }).start();
        }
    }
}
