#!/usr/bin/env python3
"""tv-cast-ui — tiny web UI for castctl (TV audio -> Chromecast).

Run on the helper LXC: /usr/local/bin/tv-cast-ui.py (systemd: tv-cast-ui.service)
Open http://<helper-ip>:8081 in a browser.

LAN-only, no auth — only run this on a trusted network.
"""
import json
import subprocess
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

PORT = 8081
CASTCTL = "/usr/local/bin/castctl"

PAGE = """<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TV → Chromecast</title>
<style>
 body{font-family:system-ui,sans-serif;background:#101418;color:#e8eaed;max-width:520px;margin:2rem auto;padding:0 1rem}
 h1{font-size:1.2rem}
 .card{background:#1c232b;border-radius:12px;padding:1rem;margin:1rem 0}
 button{font-size:1rem;border:0;border-radius:8px;padding:.7rem 1.1rem;margin:.3rem;cursor:pointer}
 #start{background:#1f7a3d;color:#fff} #stop{background:#8c2f2f;color:#fff}
 #muteOn,#muteOff{background:#37414c;color:#e8eaed}
 input[type=range]{width:70%;vertical-align:middle}
 pre{background:#0a0d10;border-radius:8px;padding:.7rem;font-size:.75rem;overflow:auto;max-height:220px}
 .dim{color:#8a94a0;font-size:.8rem}
</style></head><body>
<h1>TV → Chromecast</h1>
<div class="card">
 <button id="start">▶ Cast</button>
 <button id="stop">■ Stop</button>
 <span class="dim" id="latency"></span>
</div>
<div class="card">
 <label>Chromecast volume</label><br>
 <input type="range" id="vol" min="0" max="1" step="0.02" value="0.4">
 <span id="volVal" class="dim">0.4</span>
</div>
<div class="card">
 <button id="muteOn">TV speakers: mute</button>
 <button id="muteOff">TV speakers: unmute</button>
 <span class="dim">cast-only vs multiroom</span>
</div>
<div class="card"><div class="dim">Status</div><pre id="status">loading…</pre></div>
<script>
const $=id=>document.getElementById(id);
function api(path, opts){
 return fetch('/api/'+path, opts||{method:'GET'}).then(r=>r.json()).catch(e=>({error:String(e)}));
}
$('start').onclick=()=>api('start',{method:'POST'}).then(x=>refresh());
$('stop').onclick=()=>api('stop',{method:'POST'}).then(x=>refresh());
$('muteOn').onclick=()=>api('tvmute?state=on',{method:'POST'}).then(x=>refresh());
$('muteOff').onclick=()=>api('tvmute?state=off',{method:'POST'}).then(x=>refresh());
$('vol').oninput=e=>{$('volVal').textContent=e.target.value;};
$('vol').onchange=e=>api('volume?value='+encodeURIComponent(e.target.value),{method:'POST'});
function refresh(){
 api('status').then(s=>{
  $('status').textContent = (s.cast||'') + '\\nservice: ' + (s.service||'?') + '\\nui: ' + (s.ui||'?');
  if (s.latency) $('latency').textContent = '~'+s.latency+'s end-to-end';
 });
}
setInterval(refresh,5000);
refresh();
</script></body></html>"""

def run(cmd, timeout=20):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return {"ok": p.returncode == 0, "out": (p.stdout or "") + (p.stderr or "")}
    except subprocess.TimeoutExpired:
        return {"ok": False, "out": "timed out"}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def _send(self, body, code=200, ctype="application/json"):
        data = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_GET(self):
        if self.path in ("/", "/index.html"):
            data = PAGE.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path.startswith("/api/"):
            return self.api()
        self._send({"error": "not found"}, 404)
    def do_POST(self):
        if self.path.startswith("/api/"):
            return self.api()
        self._send({"error": "not found"}, 404)
    def api(self):
        q = parse_qs(urlparse(self.path).query)
        name = urlparse(self.path).path[len("/api/"):]
        if name == "status":
            svc = run(["systemctl", "is-active", "tv-cast-hls", "tv-cast-mp3"], 5)
            cast = run([CASTCTL, "status"], 15)
            seg = run(["bash", "-c",
                       "ls -t /srv/tv-cast/hls/* 2>/dev/null | head -1 | xargs -r stat -c %Y 2>/dev/null"], 5)
            latency = ""
            if seg.get("out", "").strip().isdigit():
                import time
                age = int(time.time()) - int(seg["out"].strip())
                # hls_time=2 + ~4s cast buffer ≈ age of oldest still-buffered audio
                latency = str(age + 4)
            return self._send({"service": svc.get("out", "").strip(),
                               "cast": cast.get("out", "").strip()[-600:],
                               "latency": latency})
        if name == "start":
            return self._send(run([CASTCTL, "start"], 40))
        if name == "stop":
            return self._send(run([CASTCTL, "stop"], 20))
        if name == "volume":
            v = (q.get("value") or ["0.4"])[0]
            try: v = min(1.0, max(0.0, float(v)))
            except ValueError: return self._send({"error": "bad value"}, 400)
            return self._send(run([CASTCTL, "volume", f"{v:.2f}"], 15))
        if name == "tvmute":
            s = (q.get("state") or ["off"])[0]
            return self._send(run([CASTCTL, "tv-mute", s], 20))
        self._send({"error": "unknown endpoint"}, 404)

if __name__ == "__main__":
    ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
