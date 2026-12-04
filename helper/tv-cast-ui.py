#!/usr/bin/env python3
"""tv-cast-ui — web UI for the TV → Chromecast helper.

Run on the helper LXC: /usr/local/bin/tv-cast-ui.py (systemd: tv-cast-ui.service)
Open http://<helper-ip>:8081 in a browser. LAN-only, no auth.

Buttons give immediate feedback; the panel polls real state every 4 s.
"""
import json
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

PORT = 8081
CASTCTL = "/usr/local/bin/castctl"
SEND = "/usr/local/bin/tv-send.py"
SEG_UNIT = "tv-cast-mp3"
HLSDIR = "/srv/tv-cast/hls"

PAGE = """<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TV → Chromecast</title>
<style>
 body{font-family:system-ui,sans-serif;background:#0f141a;color:#e8eaed;max-width:520px;margin:2rem auto;padding:0 1rem}
 h1{font-size:1.15rem;display:flex;align-items:center;gap:.6rem}
 .dot{width:12px;height:12px;border-radius:50%;background:#666;display:inline-block}
 .dot.playing{background:#2ecc71;box-shadow:0 0 8px #2ecc71}
 .card{background:#1a212b;border-radius:12px;padding:1rem;margin:1rem 0}
 button{font-size:1rem;border:0;border-radius:8px;padding:.65rem 1rem;margin:.3rem .4rem .3rem 0;cursor:pointer;color:#fff}
 button:disabled{opacity:.45;cursor:wait}
 #toggle{background:#1f7a3d} #toggle.playing{background:#8c2f2f} #mute{background:#37414c;min-width:150px}
 input[type=range]{width:62%;vertical-align:middle;accent-color:#2ecc71}
 .dim{color:#8a94a0;font-size:.85rem}
 .pills{display:flex;flex-wrap:wrap;gap:.5rem}
 .pill{padding:.5rem 1rem;border-radius:999px;background:#26323f;color:#e8eaed;cursor:pointer;border:2px solid transparent;font-size:.95rem}
 .pill:hover{border-color:#4a5866}
 .pill.active{background:#1f7a3d;border-color:#2ecc71}
 .pill.playing::after{content:" ▶";font-size:.8rem}
 .pill.dim{color:#8a94a0}
 .badge{padding:.2rem .6rem;border-radius:6px;background:#37414c;font-size:.85rem}
 .badge.playing{background:#1f7a3d}
 pre{background:#0a0d10;border-radius:8px;padding:.7rem;font-size:.75rem;overflow:auto;max-height:160px;white-space:pre-wrap}
 #toast{position:fixed;bottom:1rem;left:50%;transform:translateX(-50%);background:#26323f;color:#fff;
        padding:.6rem 1.1rem;border-radius:8px;opacity:0;transition:opacity .25s;font-size:.9rem;pointer-events:none}
 #toast.err{background:#7a2b2b}
</style></head><body>
<h1><span id="dot" class="dot"></span> TV → Chromecast</h1>
<div class="card">
 <div><span id="badge" class="badge">…</span> <span id="title" class="dim">checking…</span></div>
</div>
<div class="card">
 <div class="dim" style="margin-bottom:.5rem">Cast target</div>
 <div id="targets" class="pills">scanning…</div>
</div>
<div class="card">
 <button id="toggle">▶ Cast</button>
 <button id="mute">Mute Chromecast</button>
</div>
<div class="card">
 <label>Device volume</label><br>
 <input type="range" id="vol" min="0" max="1" step="0.02" value="0.4">
 <span id="volVal" class="dim">0.40</span>
 <div class="dim" id="latency"></div>
</div>
<div class="card"><div class="dim">Status</div><pre id="status">loading…</pre></div>
<div id="toast"></div>
<script>
const $=id=>document.getElementById(id);
let toastTimer=null;
function toast(msg,err){const t=$('toast');t.textContent=msg;t.className=err?'err':'';t.style.opacity=1;
 clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.style.opacity=0,2600);}
async function api(path,opts){
 try{const r=await fetch('/api/'+path,opts||{method:'GET'});return await r.json();}
 catch(e){return {ok:false,error:String(e)};}
}
function busy(btn,on){btn.disabled=on;}
let current='start';
function setToggle(s){
 // one button: Cast when idle, Stop whenever a session exists (incl. UNKNOWN)
 current=String(s.state).toUpperCase()==='IDLE'?'start':'stop';
 const t=$('toggle');
 t.textContent=current==='start'?'▶ Cast':'■ Stop';
 t.className=current==='start'?'':'playing';
}
$('toggle').onclick=async()=>{const b=$('toggle');busy(b,true);
 const r=await api(current,{method:'POST'});
 busy(b,false);
 toast(r.ok?(current==='start'?'Casting started':'Stopped'):'Failed: '+(r.error||r.out||'unknown'),!r.ok);
 refresh();};
let lastStatus=null;
$('mute').onclick=async()=>{const b=$('mute');busy(b,true);
 // stateless: tell the backend exactly what to do (no stale-cache guessing)
 const target=(lastStatus&&lastStatus.muted)?'off':'on';
 const r=await api('mute?state='+target,{method:'POST'});busy(b,false);
 toast(r.ok?(target==='on'?'Chromecast muted':'Chromecast unmuted'):'Mute failed',!r.ok);refresh();};
let volTimer=null;
async function loadTargets(){
 const el=$('targets');
 el.innerHTML='<span class="dim">scanning…</span>';
 const t=await api('targets');
 if(!t||!t.targets||!t.targets.length){el.innerHTML='<span class="dim">no devices found'+(t&&t.error?(' — '+t.error):'')+'</span>';return;}
 el.innerHTML='';
 const playing=lastStatus&&String(lastStatus.state).toUpperCase()==='PLAYING';
 for(const x of t.targets){
  const b=document.createElement('button');
  const active=x.name===t.current;
  b.className='pill'+(active?' active':'')+(playing&&active?' playing':'');
  b.textContent=x.name+(x.host?(' · '+x.host):'');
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
$('vol').oninput=e=>{$('volVal').textContent=(+e.target.value).toFixed(2);};
$('vol').onchange=async e=>{const v=e.target.value;
 toast('Setting volume '+v+'…');
 clearTimeout(volTimer);volTimer=setTimeout(async()=>{
  const r=await api('volume?value='+encodeURIComponent(v),{method:'POST'});
  if(!r.ok)toast('Volume failed: '+(r.error||''),true);},250);};
async function refresh(){
 const s=await api('status');
 if(!s||!s.state){$('dot').className='dot';$('badge').textContent='offline';$('badge').className='badge';
  $('title').textContent=s&&s.error?('backend: '+s.error):'backend offline';$('status').textContent='waiting for backend…';return;}
 lastStatus=s;
 $('dot').className='dot'+(s.state==='PLAYING'?' playing':'');
 $('badge').textContent=s.state;$('badge').className='badge'+(s.state==='PLAYING'?' playing':'');
 setToggle(s);
 $('title').textContent=(s.state==='PLAYING'&&s.title)?s.title:(s.error?'error: '+s.error:'idle');
 $('mute').textContent=s.muted?'Unmute Chromecast':'Mute Chromecast';
 if(typeof s.volume==='number'&&!isNaN(s.volume)&&document.activeElement!==$('vol')){$('vol').value=s.volume;$('volVal').textContent=s.volume.toFixed(2);}
 $('latency').textContent=s.age!=null?('~'+s.age+'s behind live'):'';
 const svc=s.service||'?';
 const enc=svc==='active'?'running':(svc.indexOf('activating')===0?'reconnecting':(svc==='inactive'?'off':svc));
 $('status').textContent=[ 'encoder: '+enc, 'device: '+(s.state||'?'),
   'volume: '+(typeof s.volume==='number'?s.volume.toFixed(2):'?')+(s.muted?' (muted)':''),
   s.error||''].filter(Boolean).join('\\n');
}
setInterval(refresh,4000);
setInterval(loadTargets,15000);
refresh();
loadTargets();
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
            data["service"] = run(["systemctl", "is-active", SEG_UNIT], 5)["out"].strip()
            data["age"] = age_of_newest()
            return self._json(data)
        if name == "targets":
            r = run(["python3", SEND, "targets"], 10)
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
            r = run(["python3", SEND, "select", t], 10)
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
            return self._json({"ok": r["ok"], "out": r["out"][-300:], "error": r["out"][-300:] if not r["ok"] else None})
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
            if state == "toggle":   # legacy: decide from last known status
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
