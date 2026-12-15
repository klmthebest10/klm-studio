/* UTC Acara (mandiri) — server lokal
 * Panel  : http://127.0.0.1:<port>/utc          Overlay (vMix/OBS): http://127.0.0.1:<port>/utc/overlay
 * Jalankan tanpa jendela: node server.js [port]
 */
'use strict';
const http = require('http');
const path = require('path');
const os = require('os');
const createUtc = require('./lib/utc');

function localIPs() {
  const out = [];
  for (const [name, list] of Object.entries(os.networkInterfaces())) for (const a of list || []) if ((a.family === 'IPv4' || a.family === 4) && !a.internal) out.push({ name, address: a.address });
  return out;
}

async function start(o) {
  o = o || {};
  const dataDir = o.dataDir || path.join(os.homedir(), '.utc-acara');
  let port = 0;
  const utc = createUtc({
    dataDir, pubDir: path.join(__dirname, 'pub'), localIPs, port: () => port,
    mixer: { call: async () => ({ ok: false, msg: 'Tidak tersambung' }), getState: () => null, connected: () => false, version: '' }
  });
  const server = http.createServer((req, res) => {
    let u; try { u = new URL(req.url, 'http://x'); } catch (e) { res.writeHead(400); return res.end(); }
    let p; try { p = decodeURIComponent(u.pathname); } catch (e) { p = u.pathname; }
    if (p === '/' || p === '/index.html') { res.writeHead(302, { Location: '/utc' }); return res.end(); }
    if (p === '/overlay') { res.writeHead(302, { Location: '/utc/overlay' + u.search }); return res.end(); }
    if (p === '/favicon.ico') p = '/utc/icons/icon-192.png';
    if (p === '/utc' || p.startsWith('/utc/') || p.startsWith('/uploads/')) return utc.handle(req, res, p, u.searchParams);
    res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }); res.end('Tidak ditemukan');
  });
  server.keepAliveTimeout = 65000;
  const want = o.port || 8630;
  port = await new Promise((resolve) => {
    let p = want;
    let v6 = true;
    const tryP = () => {
      server.once('error', (e) => { if (v6 && /EAFNOSUPPORT|EADDRNOTAVAIL|EINVAL/.test(e.code || '')) { v6 = false; return tryP(); } p++; if (p > want + 40) resolve(0); else tryP(); });
      if (v6) server.listen({ port: p, host: '::', ipv6Only: false }, () => resolve(p)); else server.listen(p, '0.0.0.0', () => resolve(p));
    };
    tryP();
  });
  if (!port) throw new Error('Tidak ada port kosong');
  return { port, server, utc, shutdown: () => { try { utc.shutdown(); } catch (e) {} try { server.close(); } catch (e) {} } };
}
module.exports = { start };

if (require.main === module) {
  start({ port: +process.argv[2] || 8630 }).then((r) => {
    console.log('UTC Acara siap');
    console.log('  Panel   : http://127.0.0.1:' + r.port + '/utc');
    console.log('  Overlay : http://127.0.0.1:' + r.port + '/utc/overlay');
    for (const ip of localIPs()) console.log('  HP/LAN  : http://' + ip.address + ':' + r.port + '/utc');
  }).catch((e) => { console.error(e); process.exit(1); });
}
