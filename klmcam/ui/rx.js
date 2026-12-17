/* KLMCAM — penerima video WebRTC dari HP (dipakai halaman keluaran /out/N dan pratinjau panel) */
'use strict';
window.KRX = function (opt) {
  // opt: { slot, prio: 'out'|'dash', video, quality, onState(state, info) }
  const QB = (q) => { const m = /(\d+)p(\d+)/.exec(q || '1080p30') || [0, 1080, 30]; const h = +m[1], f = +m[2]; return { height: h, width: Math.round(h * 16 / 9), fps: f, bitrate: h >= 2160 ? 20000 : h >= 1440 ? 12000 : h >= 1080 ? (f >= 50 ? 9000 : 6000) : (f >= 50 ? 6000 : 4000), audio: opt.audio !== false }; };
  let ws = null, pc = null, camId = null, closed = false, quality = opt.quality || '1080p30', retryT = 0;
  const send = (m) => { if (ws && ws.readyState === 1) ws.send(JSON.stringify(m)); };
  // halaman keluaran (vMix / OBS) melaporkan keadaannya + gambar kecil ke panel KLMCAM,
  // agar panel tetap menampilkan tayangan kamera walau aliran videonya dipakai vMix / OBS.
  const OUT = (opt.prio || 'out') === 'out';
  let thumbT = 0, cv = null;
  function thumbs(on) {
    clearInterval(thumbT); thumbT = 0;
    if (!on || !OUT || !opt.video) return;
    thumbT = setInterval(() => {
      const v = opt.video;
      if (!ws || ws.readyState !== 1 || ws.bufferedAmount > 150000 || !v.videoWidth) return;
      try {
        if (!cv) cv = document.createElement('canvas');
        const w = 320, h = Math.round(w * v.videoHeight / v.videoWidth);
        if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }
        cv.getContext('2d').drawImage(v, 0, 0, w, h);
        send({ t: 'rx-thumb', d: cv.toDataURL('image/jpeg', 0.55) });
      } catch (e) {}
    }, 500);
  }
  const st = (s, i) => {
    if (OUT) { send({ t: 'rx-state', state: s }); thumbs(s === 'live'); }
    try { opt.onState && opt.onState(s, i || {}); } catch (e) {}
  };
  function wsUrl() { return (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/ws'; }

  function stopPeer() { if (pc) { try { pc.close(); } catch (e) {} pc = null; } }
  function startCam(id) {
    camId = id; stopPeer();
    pc = new RTCPeerConnection({ iceServers: [], bundlePolicy: 'max-bundle' });
    const me = pc;
    pc.ontrack = (e) => {
      const v = opt.video; if (!v) return;
      const ms = v.srcObject instanceof MediaStream ? v.srcObject : new MediaStream();
      if (!ms.getTracks().includes(e.track)) ms.addTrack(e.track);
      if (v.srcObject !== ms) v.srcObject = ms;
      v.play().catch(() => { v.muted = true; v.play().catch(() => {}); });
    };
    pc.onconnectionstatechange = () => {
      if (pc !== me) return;
      st(me.connectionState === 'connected' ? 'live' : me.connectionState, { camId });
      if (me.connectionState === 'failed' || me.connectionState === 'disconnected') {
        clearTimeout(retryT); retryT = setTimeout(() => { if (pc === me && camId && me.connectionState !== 'connected') startCam(camId); }, 2500);
      }
    };
    send({ t: 'cam-start', to: id, settings: QB(quality) });
    st('connecting', { camId: id });
  }
  async function onSignal(m) {
    if (!pc || m.from !== camId) return;
    const d = m.data || {};
    try {
      if (d.sdp) {
        await pc.setRemoteDescription(d.sdp);
        if (d.sdp.type === 'offer') {
          // jalur talkback (recvonly di HP) dibiarkan tanpa track
          const ans = await pc.createAnswer();
          await pc.setLocalDescription(ans);
          send({ t: 'signal', to: camId, data: { sdp: pc.localDescription } });
        }
      } else if (d.ice) await pc.addIceCandidate(d.ice);
    } catch (e) { console.warn('signal', e); }
  }
  function connect() {
    if (closed) return;
    ws = new WebSocket(wsUrl());
    ws.onopen = () => { send({ t: 'hello', role: 'viewer', slot: opt.slot, prio: opt.prio || 'out' }); st('waiting'); };
    ws.onmessage = (e) => {
      let m; try { m = JSON.parse(e.data); } catch (x) { return; }
      if (m.t === 'peer-join' && m.role === 'camera') startCam(m.id);
      else if (m.t === 'peer-leave' && m.id === camId) { stopPeer(); camId = null; if (opt.video) opt.video.srcObject = null; st('waiting'); }
      else if (m.t === 'signal') onSignal(m);
      else if (m.t === 'standby') { stopPeer(); camId = null; if (opt.video) opt.video.srcObject = null; st('standby', { reason: m.reason }); }
      else if (m.t === 'owner') st('waiting');
      else if (m.t === 'quality') { quality = m.quality; if (camId) send({ t: 'cam-start', to: camId, settings: QB(quality) }); }
      else if (m.t === 'cam-quality') { quality = m.quality; }
    };
    ws.onclose = () => { stopPeer(); camId = null; st('server'); if (!closed) setTimeout(connect, 1500); };
  }
  connect();
  return {
    setQuality(q) { quality = q; if (camId) startCam(camId); },
    close() { closed = true; thumbs(false); stopPeer(); try { ws.close(); } catch (e) {} }
  };
};
