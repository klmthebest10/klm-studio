'use strict';
const { start } = require('./server');

require('./shell')({
  name: 'KLMCAM',
  bg: '#0b0e13',
  width: 1320, height: 860,
  mainLinkLabel: 'kamera 1',
  lead: 'Cara tercepat: buka vMix atau OBS, lalu tekan tombol <b>➕ vMix</b> atau <b>➕ OBS</b> — input dibuat otomatis. vMix perlu <b>Web Controller</b> aktif (Settings → Web Controller → Enable). OBS perlu <b>WebSocket Server</b> aktif (Tools → WebSocket Server Settings → Enable), isi passwordnya bila ada.<br>Tiap HP masuk ke slot CAM 1, 2, 3 … Masukkan alamat <b>keluaran kamera</b> ke vMix (Add Input → Web Browser) atau OBS (Browser Source). Video dikirim langsung lewat WiFi, tanpa internet.',
  help: 'CARA TERCEPAT: menu Aplikasi → Sambungkan ke vMix / OBS (F2) → tekan ➕ vMix atau ➕ OBS.\n• vMix: aktifkan Settings → Web Controller → Enable (port 8088).\n• OBS: aktifkan Tools → WebSocket Server Settings → Enable WebSocket server (port 4455), salin password dari Show Connect Info.\n\nCARA MANUAL:\nvMix: Add Input → Web Browser → tempel alamat keluaran (mis. http://127.0.0.1:8640/out/1), ukuran 1920×1080. Beri judul input "KLMCAM 1" agar tally (lampu merah/hijau di HP) mengikuti vMix otomatis.\n\nOBS: Sources → + → Browser → tempel alamat keluaran, 1920×1080. Centang "Control audio via OBS" bila ingin suara HP. Tally di OBS diatur manual dari panel KLMCAM.\n\nPilihan alamat: ?audio=0 (tanpa suara), ?fit=cover (penuhi layar), ?mirror=1 (cermin).\n\nHP: aplikasi KLMCAM Android → Cari otomatis → pilih CAM → Mulai. Atau browser HP ke alamat https (menu Sambungkan HP).',
  async start(ctx) {
    const r = await start({ dataDir: ctx.dataDir, port: 8640 });
    const links = [];
    for (let i = 1; i <= 4; i++) links.push({ title: 'Keluaran kamera ' + i + ' (vMix / OBS)', input: true, inputName: 'KLMCAM ' + i, url: 'http://{host}:' + r.port + '/out/' + i, hint: i === 1 ? 'Ukuran 1920×1080. Tambahkan ?audio=0 bila tidak perlu suara HP.' : '' });
    if (r.httpsPort) links.push({ title: 'Kamera lewat browser HP (tanpa aplikasi)', url: 'https://{host}:' + r.httpsPort + '/cam', lanOnly: true, qr: true, hint: 'Pilih "Lanjutkan" saat browser HP memberi peringatan sertifikat.' });
    links.push({ title: 'Alamat untuk aplikasi KLMCAM Android', url: '{host}:' + r.port, lanOnly: true });
    return { port: r.port, control: 'http://127.0.0.1:' + r.port + '/', links, shutdown: r.shutdown };
  }
});
