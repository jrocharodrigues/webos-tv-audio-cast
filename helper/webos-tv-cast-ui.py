#!/usr/bin/env python3
"""webos-tv-cast-ui — web UI for the TV → Chromecast helper.

Run on the helper LXC: /usr/local/bin/webos-tv-cast-ui.py (systemd: webos-tv-cast-ui.service)
Open http://<helper-ip>:8081 in a browser. LAN-only, no auth.
"""
import json
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

PORT = 8081
CASTCTL = "/usr/local/bin/webos-tv-castctl"
SEND = "/usr/local/bin/webos-tv-cast-send.py"
SEG_UNIT = "webos-tv-cast-mp3"
HLSDIR = "/srv/webos-tv-cast/hls"

PAGE = """<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>webOS TV → Cast</title>
<style>
 *{box-sizing:border-box}
 body{margin:0;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;
  background:radial-gradient(1200px 600px at 50% -10%, #16202c 0%, #0d1218 60%);
  color:#e8eaed;min-height:100vh;display:flex;justify-content:center;padding:2rem 1rem}
 .app{width:100%;max-width:560px}
 header{display:flex;align-items:center;justify-content:space-between;margin-bottom:1.4rem}
 .logo{font-size:1.25rem;font-weight:600;letter-spacing:.02em}
 .state{font-size:.8rem;font-weight:600;text-transform:uppercase;letter-spacing:.08em;
  padding:.35rem .8rem;border-radius:999px;background:#26323f;color:#8a94a0}
 .state.playing{background:rgba(46,204,113,.15);color:#2ecc71}
 .state.connecting{background:rgba(241,196,15,.12);color:#f1c40f}
 .card{background:#161d26;border:1px solid #232d3a;border-radius:16px;padding:1.2rem;margin-bottom:1rem}
 .now-title{font-size:1.9rem;font-weight:650}
 .label{font-size:.75rem;text-transform:uppercase;letter-spacing:.1em;color:#8a94a0;margin-bottom:.7rem}
 .pills{display:flex;flex-wrap:wrap;gap:.45rem}
 .pill{padding:.45rem .95rem;border-radius:999px;background:#22303e;color:#cfd6dd;cursor:pointer;
  border:1px solid transparent;font-size:.92rem;transition:all .15s}
 .pill:hover{border-color:#3d4d5f;background:#283747}
 .pill.active{background:#1f7a3d;border-color:#2ecc71;color:#fff}
 .pill.playing::after{content:" ▶";font-size:.75rem;opacity:.85}
 .controls{display:flex;align-items:center;gap:1rem;flex-wrap:wrap}
 #toggle{flex:1;min-width:170px;font-size:1.15rem;font-weight:600;padding:.9rem 1rem;border:0;
  border-radius:12px;background:#1f7a3d;color:#fff;cursor:pointer;transition:all .15s}
 #toggle:hover{filter:brightness(1.1)}
 #toggle.playing{background:#8c2f2f}
 #mute{background:#26323f;border:0;color:#cfd6dd;border-radius:10px;padding:.8rem 1.1rem;cursor:pointer}
 #mute:hover{background:#2d3c4d}
 .volwrap{display:flex;align-items:center;gap:.6rem;flex:2;min-width:200px}
 .volwrap .vl{opacity:.8}
 input[type=range]{flex:1;accent-color:#2ecc71}
 #volVal{min-width:2.6rem;text-align:right;font-variant-numeric:tabular-nums;color:#9aa4af}
 footer{display:flex;gap:.5rem;flex-wrap:wrap}
 .chip{font-size:.75rem;color:#8a94a0;background:#131a22;border:1px solid #1f2937;
  border-radius:999px;padding:.3rem .8rem}
 #toast{position:fixed;bottom:1.4rem;left:50%;transform:translateX(-50%);background:#26323f;color:#fff;
  padding:.6rem 1.2rem;border-radius:10px;opacity:0;transition:opacity .25s;font-size:.9rem;pointer-events:none}
 #toast.err{background:#7a2b2b}
</style></head><body>
<div class="app">
 <header>
  <div class="logo">webOS TV → Cast</div>
  <div id="state" class="state">…</div>
 </header>
 <div class="card">
  <div id="nowTitle" class="now-title">—</div>
  <div id="nowSub" class="label" style="margin:.4rem 0 0">waiting for backend…</div>
 </div>
 <div class="card">
  <div class="label" style="display:flex;justify-content:space-between;align-items:center">Cast target <button id="trefresh" class="pill">↻ rescan</button></div>
  <div id="targets" class="pills">scanning…</div>
 </div>
 <div class="card controls">
  <button id="toggle">▶ Cast</button>
  <div class="volwrap">
   <span class="vl">🔊</span>
   <input type="range" id="vol" min="0" max="1" step="0.02" value="0.4">
   <span id="volVal">0.40</span>
  </div>
  <button id="mute">Mute</button>
 </div>
 <footer>
  <span class="chip" id="encChip">encoder: …</span>
  <span class="chip" id="latChip"></span>
 </footer>
</div>
<div id="toast"></div>
<script>
const $=id=>document.getElementById(id);
let toastTimer=null,lastStatus=null,current='start',currentTarget=null;
function toast(msg,err){const t=$('toast');t.textContent=msg;t.className=err?'err':'';
 t.style.opacity=1;clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.style.opacity=0,2600);}
async function api(path,opts){
 try{const r=await fetch('/api/'+path,opts||{method:'GET'});return await r.json();}
 catch(e){return {ok:false,error:String(e)}}
}
function busy(b,on){b.disabled=on;b.style.opacity=on?.5:1}
function setState(s){
 const st=$('state');
 const p=String(s.state||'offline').toUpperCase();
 if(p==='PLAYING'){st.textContent='Playing';st.className='state playing';}
 else if(p==='BUFFERING'||p==='UNKNOWN'){st.textContent='Connecting';st.className='state connecting';}
 else if(p==='IDLE'){st.textContent='Idle';st.className='state';}
 else{st.textContent='Offline';st.className='state';}
 current=p==='IDLE'?'start':'stop';
 const t=$('toggle');
 t.textContent=current==='start'?'▶ Cast':'■ Stop';
 t.className=current==='start'?'':'playing';
}
$('toggle').onclick=async()=>{const b=$('toggle');
 if(current==='start'&&!currentTarget){toast('Pick a cast target above first');return;}
 busy(b,true);
 const r=await api(current,{method:'POST'});busy(b,false);
 toast(r.ok?(current==='start'?'Casting started':'Stopped'):('Failed: '+(r.error||r.out||'unknown')),!r.ok);
 refresh();};
$('mute').onclick=async()=>{const b=$('mute');busy(b,true);
 const target=(lastStatus&&lastStatus.muted)?'off':'on';
 const r=await api('mute?state='+target,{method:'POST'});busy(b,false);
 toast(r.ok?(target==='on'?'Chromecast muted':'Chromecast unmuted'):'Mute failed',!r.ok);
 refresh();};
let volTimer=null;
$('vol').oninput=e=>{$('volVal').textContent=(+e.target.value).toFixed(2);};
$('vol').onchange=e=>{const v=e.target.value;
 clearTimeout(volTimer);volTimer=setTimeout(async()=>{
  const r=await api('volume?value='+encodeURIComponent(v),{method:'POST'});
  if(!r.ok)toast('Volume failed: '+(r.error||''),true);},250);};
$('trefresh').onclick=()=>{toast('Rescanning devices…');loadTargets();};
async function loadTargets(){
 const el=$('targets');
 if(!el.children.length)el.innerHTML='<span class="chip">scanning…</span>';
 const t=await api('targets');
 if(!t||!t.targets||!t.targets.length){if(!el.children.length)el.innerHTML='<span class="chip">no devices found</span>';return;}
 currentTarget=t.current||null;
 el.innerHTML='';
 const playing=lastStatus&&String(lastStatus.state).toUpperCase()==='PLAYING';
 for(const x of t.targets){
  const b=document.createElement('button');
  const active=x.name===t.current;
  b.className='pill'+(active?' active':'')+(playing&&active?' playing':'');
  b.textContent=x.name;
  b.title=x.host||'';
  b.onclick=async()=>{
   toast('Switching to '+x.name+'…');
   const r=await api('select?target='+encodeURIComponent(x.name),{method:'POST'});
   toast(r.ok?('Target: '+x.name):('Select failed: '+(r.error||'')),!r.ok);
   refresh();loadTargets();
  };
  el.appendChild(b);
 }
}
async function refresh(){
 const s=await api('status');
 if(!s||!s.state){setState({state:'offline'});
  $('nowTitle').textContent='—';
  $('nowSub').textContent=s&&s.error?('backend: '+s.error):'backend offline';
  $('mute').textContent='Mute';
  return;}
 lastStatus=s;
 setState(s);
 $('nowTitle').textContent=(s.state==='PLAYING'&&s.title)?s.title:(s.state==='idle'?'Ready':'Connecting…');
 $('nowSub').textContent=s.state==='idle'?'Nothing playing':'Streaming TV audio to '+((s.title&&s.title)||'the device');
 $('mute').textContent=s.muted?'Unmute':'Mute';
 if(typeof s.volume==='number'&&!isNaN(s.volume)&&document.activeElement!==$('vol')){$('vol').value=s.volume;$('volVal').textContent=s.volume.toFixed(2);}
 const svc=s.service||'';
 const enc=svc.indexOf('active')>=0?'encoder: running':(svc.indexOf('activating')>=0?'encoder: reconnecting':'encoder: off');
 $('encChip').textContent=enc;
 $('latChip').textContent=s.age!=null?('~'+s.age+'s behind live'):'';
}
setInterval(refresh,4000);
refresh();loadTargets();
</script></body></html>"""

_cache = {"t": 0, "v": None}
_lock = threading.Lock()

def run(cmd, timeout=30):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return {"ok": p.returncode == 0, "out": (p.stdout or "") + (p.stderr or "")}
    except subprocess.TimeoutExpired:
        return {"ok": False, "out": "timed out"}

def send_status():
    # Single-flight: only one device query at a time; serve the last result
    # (or "connecting") while one is running.
    now = time.time()
    if _cache["v"] is not None and now - _cache["t"] < 6:
        return _cache["v"]
    if _lock.locked():
        return _cache["v"] or {"state": "connecting"}
    with _lock:
        now = time.time()
        if _cache["v"] is not None and now - _cache["t"] < 6:
            return _cache["v"]
        out = run(["python3", SEND, "status"], 15)
        data = {}
        for line in out["out"].splitlines():
            line = line.strip()
            if line.startswith("{"):
                try:
                    data = json.loads(line)
                except Exception:
                    pass
        if not data:
            data = {"state": "unknown", "error": out["out"].strip()[-200:]}
        _cache["v"] = data
        _cache["t"] = now
        return data

def age_of_newest():
    r = run(["bash", "-c",
             "ls -t %s/* 2>/dev/null | head -1 | xargs -r stat -c %%Y 2>/dev/null" % HLSDIR], 5)
    v = r["out"].strip()
    if v.isdigit():
        return int(time.time()) - int(v) + 4
    return None

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _json(self, obj, code=200):
        data = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            data = PAGE.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif self.path.startswith("/api/"):
            self.api()
        else:
            self._json({"error": "not found"}, 404)

    def do_POST(self):
        if self.path.startswith("/api/"):
            self.api()
        else:
            self._json({"error": "not found"}, 404)

    def api(self):
        q = parse_qs(urlparse(self.path).query)
        name = urlparse(self.path).path[len("/api/"):]
        if name == "status":
            data = dict(send_status())
            data["service"] = run(["systemctl", "is-active",
                                   "webos-tv-cast-wav", "webos-tv-cast-mp3", "webos-tv-cast-hls"], 5)["out"].strip()
            data["age"] = age_of_newest()
            return self._json(data)
        if name == "targets":
            r = run(["python3", SEND, "targets"], 20)
            for line in r["out"].splitlines():
                line = line.strip()
                if line.startswith("{"):
                    try:
                        return self._json(json.loads(line))
                    except Exception:
                        pass
            return self._json({"targets": [], "current": None})
        if name == "select":
            t = (q.get("target") or [""])[0]
            r = run(["python3", SEND, "select", t], 20)
            for line in r["out"].splitlines():
                line = line.strip()
                if line.startswith("{"):
                    try:
                        data = json.loads(line)
                        return self._json(data, 200 if data.get("ok") else 400)
                    except Exception:
                        pass
            return self._json({"ok": False, "error": "select failed"}, 500)
        if name == "start":
            r = run([CASTCTL, "start"], 40)
            return self._json({"ok": r["ok"], "out": r["out"][-300:],
                               "error": r["out"][-300:] if not r["ok"] else None})
        if name == "stop":
            r = run([CASTCTL, "stop"], 30)
            return self._json({"ok": True, "out": r["out"][-200:]})
        if name == "volume":
            try:
                v = min(1.0, max(0.0, float((q.get("value") or ["0.4"])[0])))
            except ValueError:
                return self._json({"ok": False, "error": "bad value"}, 400)
            r = run([CASTCTL, "volume", "%.2f" % v], 20)
            return self._json({"ok": r["ok"], "error": r["out"][-200:] if not r["ok"] else None})
        if name == "mute":
            state = (q.get("state") or ["toggle"])[0]
            if state == "toggle":
                s = send_status()
                state = "off" if s.get("muted") else "on"
            if state not in ("on", "off"):
                return self._json({"ok": False, "error": "state must be on|off"}, 400)
            r = run([CASTCTL, "mute", state], 20)
            return self._json({"ok": r["ok"], "muted": state == "on",
                               "error": r["out"][-200:] if not r["ok"] else None})
        self._json({"error": "unknown endpoint"}, 404)

if __name__ == "__main__":
    ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
