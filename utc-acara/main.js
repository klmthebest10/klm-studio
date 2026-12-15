'use strict';
const path = require('path');
const { start } = require('./server');

require('./shell')({
  name: 'UTC Acara',
  bg: '#0b0d12',
  mainLinkLabel: 'Overlay',
  lead: 'Cara tercepat: buka vMix atau OBS, lalu tekan tombol <b>➕ vMix</b> atau <b>➕ OBS</b> — input dibuat otomatis. vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable). OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable), isi passwordnya bila ada.<br>Masukkan alamat <b>Overlay</b> ke vMix (Add Input → Web Browser, 1920×1080) atau OBS (Sources → Browser, 1920×1080). Latar overlay sudah transparan.',
  help: 'CARA TERCEPAT: menu Aplikasi → Sambungkan ke vMix / OBS (F2) → tekan ➕ vMix atau ➕ OBS.\n• vMix: aktifkan Settings → Web Controller → Enable (port 8088).\n• OBS: aktifkan Tools → WebSocket Server Settings → Enable WebSocket server (port 4455), salin password dari Show Connect Info.\n\nCARA MANUAL:\nvMix: Add Input → Web Browser → tempel alamat Overlay (menu Aplikasi → Salin alamat Overlay), ukuran 1920×1080. Taruh input ini di Overlay 1–4 atau sebagai layer.\n\nOBS: Sources → + → Browser → tempel alamat Overlay, Width 1920, Height 1080. Centang "Refresh browser when scene becomes active" bila perlu.\n\nSwitcher di panel (vMix / OBS) bisa memindahkan kamera langsung dari UTC Acara: atur di menu Switcher di panel.\n\nHP: buka aplikasi UTC Acara (APK) atau browser HP ke alamat panel LAN (menu Aplikasi → Alamat).',
  async start(ctx) {
    const r = await start({ dataDir: ctx.dataDir, port: 8630 });
    return {
      port: r.port,
      control: 'http://127.0.0.1:' + r.port + '/utc',
      links: [
        { title: 'Overlay grafis (vMix / OBS)', input: true, inputName: 'UTC Acara', url: 'http://{host}:' + r.port + '/utc/overlay', hint: 'Ukuran 1920×1080, latar transparan. vMix: Add Input → Web Browser. OBS: Browser Source.' },
        { title: 'Panel kontrol dari HP / tablet', url: 'http://{host}:' + r.port + '/utc', lanOnly: true, qr: true, hint: 'HP harus satu WiFi dengan komputer ini. Atau pakai aplikasi UTC Acara untuk Android.' }
      ],
      shutdown: r.shutdown
    };
  }
});
