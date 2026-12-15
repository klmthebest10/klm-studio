'use strict';
const { start } = require('./server');

require('./shell')({
  name: 'UTC Score',
  bg: '#090C13',
  mainLinkLabel: 'Overlay',
  lead: 'Cara tercepat: buka vMix atau OBS, lalu tekan tombol <b>➕ vMix</b> atau <b>➕ OBS</b> — input dibuat otomatis. vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable). OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable), isi passwordnya bila ada.<br>Masukkan alamat <b>Overlay</b> ke vMix (Add Input → Web Browser, 1920×1080) atau OBS (Sources → Browser, 1920×1080). Latar overlay transparan.',
  help: 'CARA TERCEPAT: menu Aplikasi → Sambungkan ke vMix / OBS (F2) → tekan ➕ vMix atau ➕ OBS.\n• vMix: aktifkan Settings → Web Controller → Enable (port 8088).\n• OBS: aktifkan Tools → WebSocket Server Settings → Enable WebSocket server (port 4455), salin password dari Show Connect Info.\n\nCARA MANUAL:\nvMix: Add Input → Web Browser → tempel alamat Overlay (menu Aplikasi → Salin alamat Overlay), ukuran 1920×1080.\n\nOBS: Sources → + → Browser → tempel alamat Overlay, Width 1920, Height 1080.\n\nLayar arena / videotron: buka alamat Layar Arena di PC/TV yang tersambung ke layar.\n\nHP: pakai aplikasi UTC Score (APK) atau buka alamat HP dari browser HP (satu WiFi).\n\nvMix juga bisa membaca data skor lewat XML/JSON (alamat Data) untuk title GT buatan sendiri.',
  async start(ctx) {
    const r = await start({ dataDir: ctx.dataDir, port: 7171 });
    const b = 'http://{host}:' + r.port;
    return {
      port: r.port,
      control: 'http://127.0.0.1:' + r.port + '/',
      links: [
        { title: 'Overlay scoreboard (vMix / OBS)', input: true, inputName: 'UTC Score', url: b + '/overlay', hint: 'Ukuran 1920×1080, latar transparan.' },
        { title: 'Layar arena / videotron', input: true, inputName: 'UTC Score Arena', url: b + '/arena', hint: 'Tampilan penuh untuk TV/LED di lapangan.' },
        { title: 'Layar turnamen (klasemen & bagan)', url: b + '/turnamen' },
        { title: 'Panel kontrol HP / tablet', url: b + '/hp', lanOnly: true, qr: true, hint: 'HP harus satu WiFi dengan komputer ini. Atau pakai aplikasi UTC Score untuk Android.' },
        { title: 'Data skor (XML untuk vMix Title / JSON)', url: b + '/data.xml', hint: 'vMix: Add Input → Title → Data Sources → XML. JSON: /data.json' }
      ],
      shutdown: r.shutdown
    };
  }
});
