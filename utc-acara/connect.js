/* KLM Studio — sambung otomatis ke vMix (HTTP API / Web Controller) & OBS (obs-websocket v5)
 *   checkVmix() / checkObs()  : periksa apakah vMix / OBS siap menerima perintah
 *   addVmix(url, title)       : tambah input "Web Browser" di vMix berisi alamat overlay/kamera
 *   addObs(url, name, pass)   : tambah "Browser Source" 1920×1080 di scene OBS yang sedang tampil
 * Tanpa Electron, bisa diuji dengan node.
 */
'use strict';
const http = require('http');
const crypto = require('crypto');

function vmixApi(q, o) {
  o = o || {};
  return new Promise((resolve, reject) => {
    const rq = http.get({ host: o.host || '127.0.0.1', port: o.port || 8088, path: '/api/' + (q || ''), timeout: o.timeout || 2500 }, (rs) => {
      let b = ''; rs.setEncoding('utf8'); rs.on('data', (d) => { b += d; if (b.length > 8e6) rq.destroy(); });
      rs.on('end', () => rs.statusCode === 200 ? resolve(b) : reject(new Error('vMix menjawab ' + rs.statusCode)));
    });
    rq.on('timeout', () => rq.destroy(new Error('timeout')));
    rq.on('error', reject);
  });
}

async function checkVmix(o) {
  try {
    const x = await vmixApi('', o);
    const v = (/<version>([^<]+)<\/version>/.exec(x) || [])[1] || '';
    const ed = (/<edition>([^<]+)<\/edition>/.exec(x) || [])[1] || '';
    const n = (x.match(/<input /g) || []).length;
    return { ok: true, version: ('vMix ' + v + ' ' + ed).trim(), inputs: n };
  } catch (e) {
    return { ok: false, error: /ECONNREFUSED|timeout|ECONNRESET/.test(e.message) ? 'vMix belum terbuka, atau Web Controller vMix belum aktif (vMix → Settings → Web Controller → centang Enable, port 8088).' : e.message };
  }
}

async function addVmix(url, title, o) {
  const before = await vmixApi('', o).catch(() => '');
  if (!before) throw new Error('vMix tidak terhubung. Aktifkan Web Controller: vMix → Settings → Web Controller → Enable (port 8088).');
  // sudah ada input dengan alamat yang sama?
  const has = before.split('<input ').some((s) => s.includes(url));
  if (has) return { ok: true, already: true };
  await vmixApi('?Function=AddInput&Value=' + encodeURIComponent('Browser|' + url), o);
  let num = '';
  for (let i = 0; i < 12 && !num; i++) {
    await new Promise((r) => setTimeout(r, 400));
    const x = await vmixApi('', o).catch(() => '');
    const parts = x.split('<input ').slice(1);
    const bn = (before.match(/<input /g) || []).length;
    if (parts.length > bn) num = (/number="(\d+)"/.exec(parts[parts.length - 1]) || [])[1] || '';
  }
  if (num && title) await vmixApi('?Function=SetInputName&Input=' + num + '&Value=' + encodeURIComponent(title), o).catch(() => {});
  return { ok: true, input: num };
}

/** sambungan obs-websocket v5 sederhana: kirim beberapa permintaan lalu tutup */
function obsSession(o, work) {
  let WS; try { WS = require('ws'); } catch (e) { return Promise.reject(new Error('Modul ws tidak tersedia')); }
  return new Promise((resolve, reject) => {
    const ws = new WS('ws://' + (o.host || '127.0.0.1') + ':' + (o.port || 4455), { handshakeTimeout: 3000 });
    let id = 0; const wait = new Map(); let done = false;
    const fin = (err, val) => { if (done) return; done = true; try { ws.close(); } catch (e) {} err ? reject(err) : resolve(val); };
    const req = (type, data) => new Promise((res, rej) => {
      const rid = 'k' + (++id); wait.set(rid, { res, rej });
      ws.send(JSON.stringify({ op: 6, d: { requestType: type, requestId: rid, requestData: data || {} } }));
    });
    const timer = setTimeout(() => fin(new Error('OBS tidak menjawab')), 8000);
    ws.on('message', async (raw) => {
      let m; try { m = JSON.parse(raw); } catch (e) { return; }
      if (m.op === 0) {
        const d = { rpcVersion: 1, eventSubscriptions: 0 };
        if (m.d.authentication) {
          if (!o.password) { clearTimeout(timer); return fin(Object.assign(new Error('OBS meminta password WebSocket. Lihat di OBS → Tools → WebSocket Server Settings → Show Connect Info.'), { needPass: true })); }
          const sec = crypto.createHash('sha256').update(o.password + m.d.authentication.salt).digest('base64');
          d.authentication = crypto.createHash('sha256').update(sec + m.d.authentication.challenge).digest('base64');
        }
        ws.send(JSON.stringify({ op: 1, d }));
      } else if (m.op === 2) {
        try { const v = await work(req, m.d); clearTimeout(timer); fin(null, v); } catch (e) { clearTimeout(timer); fin(e); }
      } else if (m.op === 7) {
        const w = wait.get(m.d.requestId); if (!w) return; wait.delete(m.d.requestId);
        if (m.d.requestStatus && m.d.requestStatus.result) w.res(m.d.responseData || {});
        else w.rej(Object.assign(new Error((m.d.requestStatus && m.d.requestStatus.comment) || 'Permintaan OBS gagal'), { code: m.d.requestStatus && m.d.requestStatus.code }));
      }
    });
    ws.on('close', (code) => { clearTimeout(timer); if (code === 4009) fin(Object.assign(new Error('Password WebSocket OBS salah.'), { needPass: true })); else fin(new Error('Sambungan OBS tertutup')); });
    ws.on('error', (e) => { clearTimeout(timer); fin(new Error(/ECONNREFUSED|timeout/i.test(e.message) ? 'OBS belum terbuka, atau WebSocket Server OBS belum aktif (OBS → Tools → WebSocket Server Settings → centang Enable WebSocket server, port 4455).' : e.message)); });
  });
}

async function checkObs(o) {
  try {
    const v = await obsSession(o || {}, (req) => req('GetVersion'));
    return { ok: true, version: 'OBS ' + (v.obsVersion || '') };
  } catch (e) { return { ok: false, needPass: !!e.needPass, error: e.message }; }
}

async function addObs(url, name, o) {
  return obsSession(o || {}, async (req) => {
    const sc = await req('GetCurrentProgramScene');
    const scene = sc.currentProgramSceneName || sc.sceneName;
    const list = await req('GetInputList', { inputKind: 'browser_source' }).catch(() => ({ inputs: [] }));
    let nm = name, k = 2;
    const names = new Set((list.inputs || []).map((x) => x.inputName));
    if (names.has(nm)) {
      // sudah ada sumber dengan nama ini: perbarui alamatnya saja
      await req('SetInputSettings', { inputName: nm, inputSettings: { url, width: 1920, height: 1080 } });
      return { ok: true, already: true, scene };
    }
    while (names.has(nm)) nm = name + ' ' + (k++);
    await req('CreateInput', { sceneName: scene, inputName: nm, inputKind: 'browser_source', inputSettings: { url, width: 1920, height: 1080, fps: 30, reroute_audio: true, shutdown: false, restart_when_active: false }, sceneItemEnabled: true });
    return { ok: true, scene, name: nm };
  });
}

module.exports = { checkVmix, addVmix, checkObs, addObs, vmixApi };
