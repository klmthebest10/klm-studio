/* KLMCAM (mandiri) — HP jadi kamera wireless untuk vMix, OBS & aplikasi lain
 *   /            panel KLMCAM (daftar kamera, kontrol zoom/senter/kualitas, tally)
 *   /out/N       keluaran kamera N untuk vMix (Web Browser) / OBS (Browser Source) — video penuh, tanpa latar
 *   /cam         halaman kamera untuk browser HP (pakai alamat https)        /ws  sinyal WebRTC
 * HP mengirim video langsung ke halaman keluaran lewat WebRTC (LAN, tanpa server perantara video).
 * Jalankan tanpa jendela: node server.js
 */
'use strict';
const http = require('http');
const https = require('https');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { WebSocketServer } = require('ws');

const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.png': 'image/png', '.woff': 'font/woff', '.json': 'application/json; charset=utf-8', '.svg': 'image/svg+xml' };

function localIPs() {
  const out = [];
  for (const [name, list] of Object.entries(os.networkInterfaces())) for (const a of list || []) {
    if ((a.family === 'IPv4' || a.family === 4) && !a.internal) out.push({ name, address: a.address, virt: /vEthernet|VirtualBox|VMware|Hyper-V|WSL|ZeroTier|Tailscale|Hamachi/i.test(name) });
  }
  out.sort((x, y) => (x.virt - y.virt) || (/^192\.168\./.test(y.address) - /^192\.168\./.test(x.address)));
  return out;
}

function certFor(dataDir) {
  const f = path.join(dataDir, 'cert.json');
  try { const c = JSON.parse(fs.readFileSync(f, 'utf8')); if (c.key && c.cert && c.until > Date.now()) return c; } catch (e) {}
  const selfsigned = require('selfsigned');
  const ips = localIPs().map((x) => ({ type: 7, ip: x.address }));
  const p = selfsigned.generate([{ name: 'commonName', value: 'KLMCAM' }], { days: 3650, keySize: 2048, algorithm: 'sha256', extensions: [{ name: 'subjectAltName', altNames: [{ type: 2, value: 'localhost' }, { type: 7, ip: '127.0.0.1' }].concat(ips) }] });
  const c = { key: p.private, cert: p.cert, until: Date.now() + 3000 * 864e5 };
  try { fs.writeFileSync(f, JSON.stringify(c)); } catch (e) {}
  return c;
}

async function start(o) {
  o = o || {};
  const dataDir = o.dataDir || path.join(os.homedir(), '.klmcam');
  try { fs.mkdirSync(dataDir, { recursive: true }); } catch (e) {}
  const PHONE = path.join(__dirname, 'phone'), UI = path.join(__dirname, 'ui');
  const cfgF = path.join(dataDir, 'klmcam.json');
  let CFG = { slots: 4, quality: {}, vmixTally: true, vmixHost: '127.0.0.1:8088', names: {} };
  try { CFG = Object.assign(CFG, JSON.parse(fs.readFileSync(cfgF, 'utf8'))); } catch (e) {}
  const saveCfg = () => { try { fs.writeFileSync(cfgF, JSON.stringify(CFG, null, 1)); } catch (e) {} };

  // ---------------- sinyal ----------------
  let nextId = 1;
  const clients = new Map(); // id -> { ws, role, slot, prio, name, meta, ip, info, zoom, tally }
  const owner = new Map();   // slot -> viewer id (penerima video aktif)
  const send = (c, m) => { try { if (c && c.ws.readyState === 1) c.ws.send(JSON.stringify(m)); } catch (e) {} };
  const camsOf = (slot) => [...clients.entries()].filter(([, c]) => c.role === 'camera' && c.slot === slot);
  const viewersOf = (slot) => [...clients.entries()].filter(([, c]) => c.role === 'viewer' && c.slot === slot);
  const dashes = () => [...clients.values()].filter((c) => c.role === 'dash');

  function snapshot() {
    const cams = [];
    for (const [id, c] of clients) if (c.role === 'camera') cams.push({ id, slot: c.slot, name: c.name, ip: c.ip, info: c.info || null, zoom: c.zoom || null, tally: c.tally || 'off', ua: (c.meta && c.meta.ua) || '' });
    const outs = {}, outst = {};
    for (const [slot, vid] of owner) { const v = clients.get(vid); if (v) { outs[slot] = v.prio; if (v.prio === 'out') outst[slot] = v.rx || ''; } }
    return { t: 'snap', cams, outs, outst, cfg: CFG, ips: localIPs(), ports: { http: httpPort, https: httpsPort } };
  }
  let snapT = 0;
  const pushSnap = () => { clearTimeout(snapT); snapT = setTimeout(() => { const s = snapshot(); for (const d of dashes()) send(d, s); }, 60); };

  /** pilih penerima untuk slot: keluaran vMix/OBS (out) diutamakan di atas pratinjau panel (dash) */
  function elect(slot) {
    const vs = viewersOf(slot);
    const cur = owner.get(slot);
    let best = null;
    for (const [id, v] of vs) if (!best || (v.prio === 'out' && best[1].prio !== 'out') || (v.prio === best[1].prio && v.joined > best[1].joined)) best = [id, v];
    const nid = best ? best[0] : null;
    if (nid === cur) return;
    if (cur && clients.get(cur)) send(clients.get(cur), { t: 'standby', reason: best && best[1].prio === 'out' ? 'out' : 'other' });
    if (nid) owner.set(slot, nid); else owner.delete(slot);
    for (const [cid, cam] of camsOf(slot)) {
      send(cam, { t: 'mixer-gone' });
      if (nid) { send(cam, { t: 'welcome', id: cid, mixer: true }); send(clients.get(nid), { t: 'peer-join', id: cid, role: 'camera', slot, name: cam.name, meta: cam.meta }); }
    }
    if (nid) send(clients.get(nid), { t: 'owner' });
    pushSnap();
  }

  function onConn(ws, req) {
    const id = 'c' + (nextId++);
    const me = { ws, role: 'unknown', slot: 0, prio: 'dash', name: '', meta: {}, ip: (req.socket.remoteAddress || '').replace(/^::ffff:/, ''), joined: Date.now() };
    clients.set(id, me);
    ws.on('message', (raw) => {
      let m; try { m = JSON.parse(raw); } catch (e) { return; }
      if (m.t === 'hello') {
        me.role = m.role; me.slot = +m.slot || 1; me.name = String(m.name || '').slice(0, 40); me.meta = m.meta || {}; me.prio = m.prio === 'out' ? 'out' : 'dash';
        if (me.role === 'camera') {
          const vid = owner.get(me.slot);
          send(me, { t: 'welcome', id, mixer: !!vid });
          if (vid) send(clients.get(vid), { t: 'peer-join', id, role: 'camera', slot: me.slot, name: me.name, meta: me.meta });
          if (CFG.quality[me.slot] && !vid) {} // kualitas dikirim lewat cam-start oleh penerima
          pushSnap();
        } else if (me.role === 'viewer') {
          send(me, { t: 'welcome', id });
          elect(me.slot);
          const ow = owner.get(me.slot);
          if (ow && ow !== id) { const o = clients.get(ow); send(me, { t: 'standby', reason: o && o.prio === 'out' ? 'out' : 'other' }); }
        } else if (me.role === 'dash') {
          send(me, snapshot());
        }
        return;
      }
      if (me.role === 'camera') {
        if (m.t === 'cam-info') { me.info = m.info; pushSnap(); }
        if (m.t === 'cam-zoom') { me.zoom = { z: m.z, hw: m.hw, min: m.min, max: m.max }; pushSnap(); }
        if (m.t === 'cam-quality') { CFG.quality[me.slot] = m.quality; saveCfg(); pushSnap(); }
        const vid = owner.get(me.slot);
        if (!vid) return;
        // HP (terutama aplikasi / WebView) bisa menyembunyikan IP-nya dengan nama ".local" (mDNS) yang sering gagal
        // dicari di Windows / vMix / OBS → ganti dengan IP HP yang terlihat server, agar PC bisa menyambung langsung.
        const ice = m.t === 'signal' && m.data && m.data.ice;
        const cand = ice && typeof ice.candidate === 'string' ? ice.candidate : '';
        const mm = / ([0-9a-f-]{36}\.local) /i.exec(cand);
        if (mm && me.ip && !/^(127\.|::1$)/.test(me.ip)) {
          send(clients.get(vid), Object.assign({}, m, { from: id, data: Object.assign({}, m.data, { ice: Object.assign({}, ice, { candidate: cand.replace(mm[1], me.ip) }) }) }));
          return;
        }
        send(clients.get(vid), Object.assign({}, m, { from: id }));
        return;
      }
      if (me.role === 'viewer') {
        if (owner.get(me.slot) !== id) return;
        if (m.t === 'rx-state' || m.t === 'rx-thumb') {
          if (m.t === 'rx-state') { me.rx = String(m.state || ''); pushSnap(); }
          const out = m.t === 'rx-state' ? { t: 'out-state', slot: me.slot, state: me.rx } : { t: 'out-thumb', slot: me.slot, d: String(m.d || '') };
          if (out.t === 'out-thumb' && (out.d.length > 400000 || !out.d.startsWith('data:image/'))) return;
          for (const c of clients.values()) if (c.role === 'dash') send(c, out);
          return;
        }
        const to = clients.get(m.to);
        if (!(to && to.role === 'camera' && to.slot === me.slot)) return;
        // OBS/vMix menyembunyikan IP asli di balik nama acak ".local" (mDNS) yang sering tidak bisa dicari HP.
        // Ganti dengan IP LAN PC ini agar HP bisa tersambung langsung.
        const ice = m.t === 'signal' && m.data && m.data.ice;
        const cand = ice && typeof ice.candidate === 'string' ? ice.candidate : '';
        const mm = / ([0-9a-f-]{36}\.local) /i.exec(cand);
        if (mm) {
          // semua IP PC (adapter fisik dulu) — adapter "virtual" kadang justru jalur WiFi/LAN yang asli (Hyper-V / WSL)
          const all = localIPs().filter((x) => !x.virt).concat(localIPs().filter((x) => x.virt)).map((x) => x.address).filter((x) => x.indexOf(':') < 0);
          const src = me.ip && !/^(127\.|::1$|::ffff:127\.)/.test(me.ip) ? [me.ip] : all;
          for (const ip of src) {
            send(to, Object.assign({}, m, { from: id, data: Object.assign({}, m.data, { ice: Object.assign({}, ice, { candidate: cand.replace(mm[1], ip) }) }) }));
          }
          return;
        }
        send(to, Object.assign({}, m, { from: id }));
        return;
      }
      if (me.role === 'dash') {
        if (m.t === 'cfg') {
          if (m.slots) CFG.slots = Math.max(1, Math.min(8, +m.slots || 4));
          if (typeof m.vmixTally === 'boolean') CFG.vmixTally = m.vmixTally;
          if (m.vmixHost) CFG.vmixHost = String(m.vmixHost).replace(/^https?:\/\//, '').slice(0, 60);
          if (m.quality && m.slot) CFG.quality[m.slot] = m.quality;
          saveCfg(); pushSnap();
          if (m.quality && m.slot) { const vid = owner.get(+m.slot); if (vid) send(clients.get(vid), { t: 'quality', quality: m.quality }); }
          return;
        }
        const to = clients.get(m.to);
        if (to && to.role === 'camera' && (m.t === 'cam-ctl' || m.t === 'tally')) {
          if (m.t === 'tally') { to.tally = m.state; to.manualTally = Date.now(); pushSnap(); }
          send(to, m);
        }
      }
    });
    ws.on('close', () => {
      clients.delete(id);
      if (me.role === 'viewer') { if (owner.get(me.slot) === id) owner.delete(me.slot); elect(me.slot); }
      if (me.role === 'camera') { const vid = owner.get(me.slot); if (vid) send(clients.get(vid), { t: 'peer-leave', id }); }
      pushSnap();
    });
  }

  // ---------------- tally otomatis dari vMix ----------------
  let lastXml = '';
  const vmixTimer = setInterval(() => {
    if (!CFG.vmixTally) return;
    const cams = [...clients.values()].filter((c) => c.role === 'camera');
    if (!cams.length) return;
    const [h, p] = String(CFG.vmixHost || '127.0.0.1:8088').split(':');
    const rq = http.get({ host: h, port: +p || 8088, path: '/api', timeout: 800 }, (res) => {
      let b = ''; res.setEncoding('utf8'); res.on('data', (d) => { b += d; if (b.length > 4e6) rq.destroy(); });
      res.on('end', () => {
        if (b === lastXml) return; lastXml = b;
        const act = (/<active>(\d+)<\/active>/.exec(b) || [])[1], pv = (/<preview>(\d+)<\/preview>/.exec(b) || [])[1];
        const ov = []; b.replace(/<overlay number="\d+"[^>]*>(\d+)<\/overlay>/g, (x, n) => { ov.push(n); return x; });
        const st = {};
        b.replace(/<input ([^>]*)>([\s\S]*?)<\/input>|<input ([^>]*)\/>/g, (x, a1, body, a2) => {
          const a = a1 || a2 || '';
          const num = (/number="(\d+)"/.exec(a) || [])[1], title = ((/title="([^"]*)"/.exec(a) || [])[1] || '') + ' ' + (body || '');
          const mm = /\/out\/(\d+)|KLMCAM\s*(\d+)/i.exec(title);
          if (!mm) return x;
          const slot = +(mm[1] || mm[2]);
          const s = num === act || ov.includes(num) ? 'program' : num === pv ? 'preview' : 'off';
          if (!st[slot] || s === 'program' || (s === 'preview' && st[slot] === 'off')) st[slot] = s;
          return x;
        });
        for (const c of cams) {
          if (c.manualTally && Date.now() - c.manualTally < 10000) continue;
          const s = st[c.slot] || 'off';
          if (s !== c.tally) { c.tally = s; send(c, { t: 'tally', state: s }); pushSnap(); }
        }
      });
    });
    rq.on('error', () => {}); rq.on('timeout', () => rq.destroy());
  }, 700);

  // ---------------- HTTP ----------------
  function serve(req, res, file, type) {
    fs.readFile(file, (e, b) => {
      if (e) { res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }); return res.end('Tidak ditemukan'); }
      res.writeHead(200, { 'Content-Type': type || MIME[path.extname(file).toLowerCase()] || 'application/octet-stream', 'Cache-Control': 'no-cache', 'Access-Control-Allow-Origin': '*' });
      res.end(b);
    });
  }
  function handler(req, res) {
    let u; try { u = new URL(req.url, 'http://x'); } catch (e) { res.writeHead(400); return res.end(); }
    const p = u.pathname.replace(/\/+$/, '') || '/';
    if (p === '/' || p === '/index.html') return serve(req, res, path.join(UI, 'dash.html'));
    if (/^\/out(\/\d+)?$/.test(p) || p === '/out.html') return serve(req, res, path.join(UI, 'out.html'));
    if (p === '/qr.js') return serve(req, res, path.join(__dirname, 'qr.js'));
    if (p === '/cam' || p === '/camera' || p === '/hp') return serve(req, res, path.join(PHONE, 'camera.html'));
    if (p === '/api/info') { res.writeHead(200, { 'Content-Type': 'application/json', 'Access-Control-Allow-Origin': '*' }); return res.end(JSON.stringify({ app: 'KLMCAM', ports: { http: httpPort, https: httpsPort }, ips: localIPs().map((x) => x.address) })); }
    const f = path.join(PHONE, path.basename(p));
    if (fs.existsSync(f)) return serve(req, res, f);
    const g = path.join(UI, path.basename(p));
    if (fs.existsSync(g)) return serve(req, res, g);
    res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }); res.end('Tidak ditemukan');
  }

  const listen = (srv, want) => new Promise((resolve) => {
    let p = want;
    let v6 = true;
    const tryP = () => {
      srv.once('error', (e) => { if (v6 && /EAFNOSUPPORT|EADDRNOTAVAIL|EINVAL/.test(e.code || '')) { v6 = false; return tryP(); } p++; if (p > want + 40) resolve(0); else tryP(); });
      if (v6) srv.listen({ port: p, host: '::', ipv6Only: false }, () => resolve(p)); else srv.listen(p, '0.0.0.0', () => resolve(p));
    };
    tryP();
  });
  const hs = http.createServer(handler);
  let httpPort = await listen(hs, o.port || 8640);
  if (!httpPort) throw new Error('Tidak ada port kosong');
  let httpsPort = 0, ss = null;
  try { const c = certFor(dataDir); ss = https.createServer({ key: c.key, cert: c.cert }, handler); httpsPort = await listen(ss, httpPort + 1); } catch (e) { console.warn('[KLMCAM] https tidak aktif:', e.message); }
  const wss = new WebSocketServer({ noServer: true, perMessageDeflate: false });
  const up = (req, sock, head) => { if (!/^\/ws\b/.test(req.url)) return sock.destroy(); wss.handleUpgrade(req, sock, head, (ws) => onConn(ws, req)); };
  hs.on('upgrade', up); if (ss) ss.on('upgrade', up);
  setInterval(() => { for (const c of clients.values()) { try { c.ws.ping(); } catch (e) {} } }, 15000);

  return {
    port: httpPort, httpsPort, localIPs,
    shutdown() { clearInterval(vmixTimer); try { wss.close(); } catch (e) {} try { hs.close(); } catch (e) {} try { ss && ss.close(); } catch (e) {} }
  };
}
module.exports = { start, localIPs };

if (require.main === module) {
  start().then((r) => {
    console.log('KLMCAM siap — panel: http://127.0.0.1:' + r.port + '/');
    for (const ip of localIPs()) console.log('  HP (browser): https://' + ip.address + ':' + r.httpsPort + '/cam   APK: ' + ip.address + ':' + r.port);
  }).catch((e) => { console.error(e); process.exit(1); });
}
