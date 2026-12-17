# Uji nyata di Windows: OBS Studio asli + UTC Acara + KLMCAM (versi native).
# - Menambah overlay ke OBS lewat /klm/api/add-obs (jalur yang sama dengan tombol ➕ OBS)
# - Mengukur kelancaran OBS (frame terlewat, waktu render) saat semua grafis tampil
# - Merekam 8 detik untuk dianalisis kehalusan running text
# - KLMCAM: HP tiruan (Chromium + kamera palsu) → keluaran /out/1 di OBS → tangkap gambar
import base64, json, os, subprocess, sys, time, urllib.request, glob, hashlib
import websocket  # websocket-client

try: sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except Exception: pass
OUT = os.path.abspath('hasil-uji'); os.makedirs(OUT, exist_ok=True)
LOG = open(os.path.join(OUT, 'laporan.txt'), 'w', encoding='utf-8')
def log(*a):
    s = ' '.join(str(x) for x in a); print(s, flush=True); LOG.write(s + '\n'); LOG.flush()

def http(url, data=None, timeout=10):
    req = urllib.request.Request(url, data=json.dumps(data).encode() if data is not None else None, method='POST' if data is not None else 'GET', headers={'Content-Type': 'application/json'})
    with urllib.request.urlopen(req, timeout=timeout) as r: return r.read()

class Obs:
    def __init__(self):
        for i in range(90):
            try: self.ws = websocket.create_connection('ws://127.0.0.1:4455', timeout=10); break
            except Exception: time.sleep(2)
        else: raise SystemExit('OBS websocket tidak bisa disambung')
        hello = json.loads(self.ws.recv())
        self.ws.send(json.dumps({'op': 1, 'd': {'rpcVersion': 1, 'eventSubscriptions': 0}}))
        while json.loads(self.ws.recv())['op'] != 2: pass
        self.n = 0
    def req(self, t, d=None):
        self.n += 1; rid = 'r%d' % self.n
        self.ws.send(json.dumps({'op': 6, 'd': {'requestType': t, 'requestId': rid, 'requestData': d or {}}}))
        while True:
            m = json.loads(self.ws.recv())
            if m['op'] == 7 and m['d']['requestId'] == rid:
                st = m['d']['requestStatus']
                if not st['result']: raise RuntimeError(t + ': ' + str(st.get('comment')))
                return m['d'].get('responseData', {})
    def shot(self, src, path, w=1280):
        d = self.req('GetSourceScreenshot', {'sourceName': src, 'imageFormat': 'png', 'imageWidth': w})
        b = base64.b64decode(d['imageData'].split(',', 1)[1]); open(path, 'wb').write(b); return b

def stats(obs, secs, label):
    a = obs.req('GetStats'); time.sleep(secs); b = obs.req('GetStats')
    rs = b['renderSkippedFrames'] - a['renderSkippedFrames']; rt = b['renderTotalFrames'] - a['renderTotalFrames']
    os_ = b['outputSkippedFrames'] - a['outputSkippedFrames']; ot = b['outputTotalFrames'] - a['outputTotalFrames']
    try: log('   di dalam OBS:', http('http://127.0.0.1:8630/utc/api/diag').decode())
    except Exception: pass
    log(f'[{label}] fps={b["activeFps"]:.1f} render ms/frame={b["averageFrameRenderTime"]:.2f} '
        f'render terlewat={rs}/{rt} output terlewat={os_}/{ot} CPU OBS={b["cpuUsage"]:.0f}%')
    return b

def set_graphics(on, light='sweep', perf='auto', only=None):
    d = json.loads(http('http://127.0.0.1:8630/utc/api/state'))['state']
    ev = d['events'][d['eventType']]
    ev.setdefault('theme', {})['perf'] = perf
    for k in ['lt', 'tt', 'tk', 'bug', 'loc', 'soc']:
        if k not in ev: continue
        ev[k]['visible'] = on and (only is None or k in only)
        if 'light' in ev[k]: ev[k]['light'] = light
        if ev[k].get('items') and 'activeId' in ev[k] and not ev[k]['activeId']: ev[k]['activeId'] = ev[k]['items'][0]['id']
    http('http://127.0.0.1:8630/utc/api/state', {'state': d, 'from': 'uji'})

def main():
    from playwright.sync_api import sync_playwright
    obs = Obs()
    v = obs.req('GetVersion'); log('OBS', v['obsVersion'], 'ws', v['obsWebSocketVersion'])
    vs = obs.req('GetVideoSettings'); log('video', vs)
    scene = obs.req('GetCurrentProgramScene')['currentProgramSceneName']; log('scene', scene)

    # ---------- UTC Acara ----------
    subprocess.Popen([r'C:\Program Files\UTC Acara\UTC Acara.exe'])
    for i in range(30):
        try: http('http://127.0.0.1:8630/utc/api/info'); break
        except Exception: time.sleep(1)
    log('check', http('http://127.0.0.1:8630/klm/api/check', {}).decode())
    log('add-obs', http('http://127.0.0.1:8630/klm/api/add-obs', {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1', 'name': 'UTC Acara'}, 30).decode())
    with sync_playwright() as p:
        b = p.chromium.launch(args=['--use-fake-device-for-media-stream', '--use-fake-ui-for-media-stream'])
        pg = b.new_page(); pg.goto('http://127.0.0.1:8630/utc'); pg.wait_for_timeout(4000); pg.close()   # state awal dibuat panel
        time.sleep(3)
        stats(obs, 10, 'tanpa grafis')
        set_graphics(True, 'none', 'auto', only=['tk']); time.sleep(6)
        stats(obs, 9, 'running text saja')
        for perf, light in [('auto', 'sweep'), ('auto', 'combo'), ('full', 'combo'), ('lite', 'combo')]:
            set_graphics(False); time.sleep(2)
            set_graphics(True, light, perf); time.sleep(1)
            stats(obs, 4, f'saat grafis masuk {perf}/{light}')
            stats(obs, 12, f'semua grafis tampil {perf}/{light}')
        set_graphics(True, 'sweep', 'auto'); time.sleep(3)
        obs.shot('UTC Acara', os.path.join(OUT, 'obs-utc-acara.png'))
        # rekam beberapa varian → analisis kehalusan running text di keluaran OBS
        obs.req('SetRecordDirectory', {'recordDirectory': OUT})
        def rec(name, secs=6):
            before = set(glob.glob(os.path.join(OUT, '*.mp4')) + glob.glob(os.path.join(OUT, '*.mkv')))
            obs.req('StartRecord'); time.sleep(secs); obs.req('StopRecord'); time.sleep(3)
            new = [f for f in set(glob.glob(os.path.join(OUT, '*.mp4')) + glob.glob(os.path.join(OUT, '*.mkv'))) - before]
            if new: os.replace(new[0], os.path.join(OUT, 'rek-' + name + os.path.splitext(new[0])[1])); log('rekaman', name)
        obs.req('SetInputSettings', {'inputName': 'UTC Acara', 'inputSettings': {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1', 'fps_custom': False}})
        time.sleep(4)
        import urllib.parse
        import psutil
        def cpu(label, secs=6):
            ps = {}
            for pr in psutil.process_iter(['name']):
                try: pr.cpu_percent(None); ps[pr.pid] = pr
                except Exception: pass
            time.sleep(secs)
            agg = {}
            for pid, pr in ps.items():
                try: n = pr.info['name']; agg[n] = agg.get(n, 0) + pr.cpu_percent(None)
                except Exception: pass
            top = sorted(agg.items(), key=lambda x: -x[1])[:7]
            log(f'   CPU [{label}] total={psutil.cpu_percent(None):.0f}% ' + ', '.join(f'{n}={v:.0f}' for n, v in top))
        psutil.cpu_percent(None)
        obs.req('SetInputSettings', {'inputName': 'UTC Acara', 'inputSettings': {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1'}})
        time.sleep(3)
        set_graphics(False); time.sleep(4); cpu('tanpa grafis')
        set_graphics(True, 'none', 'auto', only=['tk']); time.sleep(5); cpu('running text saja'); log('   diag', http('http://127.0.0.1:8630/utc/api/diag').decode()[:120])
        set_graphics(True, 'sweep', 'auto', only=['lt', 'tt', 'bug', 'loc', 'soc']); time.sleep(5); cpu('5 grafis tanpa running text (auto)')
        set_graphics(True, 'sweep', 'auto'); time.sleep(5); cpu('semua grafis + running text (auto)'); log('   diag', http('http://127.0.0.1:8630/utc/api/diag').decode()[:120])
        set_graphics(True, 'combo', 'full'); time.sleep(5); cpu('semua grafis + running text (efek penuh)'); log('   diag', http('http://127.0.0.1:8630/utc/api/diag').decode()[:120])
        set_graphics(True, 'sweep', 'lite'); time.sleep(5); cpu('semua grafis + running text (hemat)'); log('   diag', http('http://127.0.0.1:8630/utc/api/diag').decode()[:120])
        import urllib.parse
        set_graphics(True, 'sweep', 'auto')
        for tag, x in [('A sekarang', ''), ('B tanpa will-change', '.anim,.anim>.aw{will-change:auto!important}'),
                       ('H B+tanpa filter', '.anim,.anim>.aw{will-change:auto!important}.anim *{filter:none!important}'),
                       ('I B+tanpa box-shadow', '.anim,.anim>.aw{will-change:auto!important}.anim *{box-shadow:none!important}'),
                       ('J B+tanpa text-shadow', '.anim,.anim>.aw{will-change:auto!important}.anim *{text-shadow:none!important}'),
                       ('K B+tanpa filter di wadah 3D', '.anim,.anim>.aw{will-change:auto!important}.anim [class*="L-"],.anim [class*="G-"],.anim [class*="S-"],.anim [class*="Ti-"]{filter:none!important}'),
                       ('L B+datar (tanpa perspektif)', '.anim,.anim>.aw{will-change:auto!important}.anim *:not(.tk-track){transform:none!important}')]:
            obs.req('SetInputSettings', {'inputName': 'UTC Acara', 'inputSettings': {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1&xcss=' + urllib.parse.quote(x)}})
            time.sleep(8); cpu(tag); log('   diag', http('http://127.0.0.1:8630/utc/api/diag').decode()[:100])
        obs.req('SetInputSettings', {'inputName': 'UTC Acara', 'inputSettings': {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1'}})
        obs.req('SetInputSettings', {'inputName': 'UTC Acara', 'inputSettings': {'url': 'http://127.0.0.1:8630/utc/overlay?diag=1'}})
        set_graphics(False)
        obs.req('SetSceneItemEnabled', {'sceneName': scene, 'sceneItemId': obs.req('GetSceneItemId', {'sceneName': scene, 'sourceName': 'UTC Acara'})['sceneItemId'], 'sceneItemEnabled': False})

        # ---------- KLMCAM ----------
        subprocess.Popen([r'C:\Program Files\KLMCAM\KLMCAM.exe'])
        for i in range(30):
            try: info = json.loads(http('http://127.0.0.1:8640/api/info')); break
            except Exception: time.sleep(1)
        log('klmcam info', info)
        log('add-obs', http('http://127.0.0.1:8640/klm/api/add-obs', {'url': 'http://127.0.0.1:8640/out/1', 'name': 'KLMCAM 1'}, 30).decode())
        ip = (info.get('ips') or ['127.0.0.1'])[0]
        for u in [f'http://{ip}:8640/api/info', f'http://{ip}:8640/cam']:
            try: log('LAN', u, len(http(u)), 'byte OK')
            except Exception as e: log('LAN GAGAL', u, e)
        ctx = b.new_context(viewport={'width': 412, 'height': 860}, permissions=['camera', 'microphone'], ignore_https_errors=True)
        cam = ctx.new_page(); cam.on('console', lambda m: log('HP>', m.text) if m.type in ('error', 'warning') else None)
        url = f'https://{ip}:{info["ports"]["https"]}/cam' if info.get('ports', {}).get('https') else 'http://127.0.0.1:8640/cam'
        log('HP buka', url); cam.goto(url); cam.wait_for_timeout(2000)
        cam.click('#startBtn'); cam.wait_for_timeout(15000)
        cam.screenshot(path=os.path.join(OUT, 'hp.png'))
        log('status HP', cam.eval_on_selector('#status', 'e => e.textContent'))
        dash = b.new_page(viewport={'width': 1300, 'height': 800}); dash.goto('http://127.0.0.1:8640/'); dash.wait_for_timeout(6000)
        dash.screenshot(path=os.path.join(OUT, 'panel-klmcam.png'))
        img = obs.shot('KLMCAM 1', os.path.join(OUT, 'obs-klmcam1.png'), 640)
        log('gambar KLMCAM 1 di OBS:', len(img), 'byte png')
        stats(obs, 8, 'KLMCAM tayang di OBS')
        b.close()
    log('SELESAI')

if __name__ == '__main__':
    try: main()
    except Exception as e:
        import traceback; log('GAGAL', traceback.format_exc()); sys.exit(0)
