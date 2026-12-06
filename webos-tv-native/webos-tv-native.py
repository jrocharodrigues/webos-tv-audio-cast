#!/usr/bin/env python3
"""webos-tv-native — the whole helper in one process, running ON the rooted webOS TV.

- spawns arecord (hw:0,10) and broadcasts PCM to connected clients
- serves the endless streaming-WAV at /live.wav (chunked, 0xFFFFFFFF sizes)
- serves the web UI at / (same page as the container version)
- /api/* endpoints (status/start/stop/volume/mute/targets/select) call
  go-chromecast (ARM build) by device NAME — no IPs anywhere.

Config: /home/root/webos-tv-cast/webos-tv-cast-send.json
  {"device": "Boom Box", "tv_name": "OLED42C34LA", "host_ip": null}

No ffmpeg, no systemd, no LXC. stdlib only.
"""
import json
import os
import re
import socket
import subprocess
import struct
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

# install-location independent: the app's own directory (works whether
# installed under /home/root/webos-tv-cast or inside the app bundle runtime/)
DIR = os.path.dirname(os.path.abspath(__file__))
CFG = DIR + "/webos-tv-cast-send.json"
GCBIN = DIR + "/bin/go-chromecast"
DEV = os.environ.get("TV_DEV", "hw:0,10")
PORT = 8081
RATE = 48000
CHUNK = 65536
RING_FILE = "/tmp/webos-tv-native-ring.bin"
RING_MAX = 40 * 1024 * 1024   # ~40MB (~260s) of persisted backlog
KEEP = 600  # keep ~200s (~38MB) of chunks for an instant burst-fill

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

_tv_name_cache = [None, 0]

def tv_name():
    name = load_cfg().get("tv_name")
    if name:
        return name
    # auto-detect: the TV knows its own model name
    now = time.time()
    if _tv_name_cache[0] and now - _tv_name_cache[1] < 3600:
        return _tv_name_cache[0]
    try:
        out = subprocess.run(["luna-send", "-n", "1", "-f",
                              "luna://com.webos.service.tv.systemproperty/getSystemInfo",
                              '{"keys":["modelName"]}'],
                             capture_output=True, text=True, timeout=10)
        m = re.search(r'"modelName"\s*:\s*"([^"]+)"', out.stdout or "")
        if m:
            _tv_name_cache[0] = m.group(1)
            _tv_name_cache[1] = now
            return _tv_name_cache[0]
    except Exception:
        pass
    return "LG TV"

def host_ip():
    cfg = load_cfg().get("host_ip")
    if cfg:
        return cfg
    for cmd, pat in ((["ifconfig"], r"inet (?:addr:)?([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)"),
                     (["ip", "-4", "addr", "show"], r"inet ([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)")):
        try:
            out = subprocess.run(cmd, capture_output=True, text=True, timeout=5).stdout
            for m in re.finditer(pat, out):
                if not m.group(1).startswith("127."):
                    return m.group(1)
        except Exception:
            pass
    try:
        out = subprocess.run(["luna-send", "-n", "1", "-f",
                              "luna://com.webos.service.connectionmanager/getStatus", "{}"],
                             capture_output=True, text=True, timeout=10).stdout
        m = re.search(r'"ipAddress"\s*:\s*"([0-9.]+)"', out or "")
        if m and not m.group(1).startswith("127."):
            return m.group(1)
    except Exception:
        pass
    return "127.0.0.1"

# --- capture + ring ----------------------------------------------------------
_lock = threading.Lock()
_chunks = {}          # seq -> bytes
_seq = 0
_running = False

def ring_file_append(data):
    try:
        size = os.path.getsize(RING_FILE) if os.path.exists(RING_FILE) else 0
        if size >= RING_MAX:
            open(RING_FILE, "wb").close()   # wrap: start a fresh backlog
        with open(RING_FILE, "ab") as f:
            f.write(data)
    except Exception:
        pass

def ring_file_preload():
    # seed the burst backlog from the previous run (survives restarts)
    try:
        data = open(RING_FILE, "rb").read()
    except Exception:
        return
    global _seq
    for i in range(0, len(data) - CHUNK + 1, CHUNK):
        _seq += 1
        _chunks[_seq] = data[i:i + CHUNK]
    while len(_chunks) > KEEP:
        del _chunks[min(_chunks)]

def capture_loop():
    global _seq, _running
    args = ["arecord", "-D", DEV, "-f", "S16_LE", "-c", "2", "-r", str(RATE), "-t", "raw", "-"]
    while True:
        try:
            proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        except Exception as e:
            print("arecord failed:", e)
            time.sleep(3)
            continue
        _running = True
        try:
            while True:
                data = proc.stdout.read(CHUNK)
                if not data:
                    break
                with _lock:
                    _seq += 1
                    _chunks[_seq] = data
                    if len(_chunks) > KEEP:
                        for s in sorted(_chunks)[:-KEEP]:
                            del _chunks[s]
                ring_file_append(data)
        except Exception:
            pass
        _running = False
        try:
            proc.kill()
        except Exception:
            pass
        time.sleep(3)

def wav_header(zero=False):
    b = bytearray(44)
    b[0:4] = b"RIFF"
    struct.pack_into("<I", b, 4, 0 if zero else 0xFFFFFFFF)
    b[8:12] = b"WAVE"
    b[12:16] = b"fmt "
    struct.pack_into("<I", b, 16, 16)
    struct.pack_into("<HH", b, 20, 1, 2)
    struct.pack_into("<I", b, 24, RATE)
    struct.pack_into("<I", b, 28, RATE * 4)
    struct.pack_into("<HH", b, 32, 4, 16)
    b[36:40] = b"data"
    struct.pack_into("<I", b, 40, 0 if zero else 0xFFFFFFFF)
    return bytes(b)

# --- go-chromecast helpers ---------------------------------------------------
def device_endpoint(name):
    if not name:
        return None
    if _targets_cache["v"]:
        for t in _targets_cache["v"].get("targets", []):
            if t.get("name") == name and t.get("host"):
                return (t["host"], t.get("port") or "8009")
    return None

def watch_playing(device):
    t0 = time.time()
    try:
        deadline = t0 + 30
        while time.time() < deadline:
            text = run_gc(["status"], timeout=8, device=device)
            if "PLAYING" in text:
                print("cast-to-playing: %.1fs" % (time.time() - t0))
                return
            time.sleep(0.5)
        print("cast-to-playing: timeout after 30s")
    except Exception as e:
        print("cast-to-playing: watch error:", e)

def run_gc(args, timeout=15, device=None):
    name = device or load_cfg().get("device")
    if not name:
        raise SystemExit("no device configured in %s" % CFG)
    # fast path: already-resolved host from the target cache (no mDNS)
    ep = device_endpoint(name)
    if ep:
        out = subprocess.run([GCBIN, "-a", ep[0], "-p", ep[1]] + args,
                             capture_output=True, text=True, timeout=timeout)
        text = (out.stdout or "") + (out.stderr or "")
        if "error" not in text.lower():
            return text
    out = subprocess.run([GCBIN, "-n", name] + args,
                         capture_output=True, text=True, timeout=timeout)
    return (out.stdout or "") + (out.stderr or "")

def discovered_targets(timeout=8):
    try:
        out = subprocess.run([GCBIN, "ls", "--dns-timeout", str(timeout)],
                             capture_output=True, text=True, timeout=timeout + 10)
    except Exception:
        return []
    targets = []
    for line in ((out.stdout or "") + (out.stderr or "")).splitlines():
        m = re.search(r'device_name="([^"]*)"', line)
        if not m:
            continue
        a = re.search(r'address="([^"]*)"', line)
        host, port = None, "8009"
        if a:
            host_port = a.group(1)
            host, _, port = host_port.rpartition(":")
        d = re.search(r'device="([^"]*)"', line)
        model = d.group(1) if d else ""
        if "Group" in model:
            typ = "group"
        elif "Audio" in model:
            typ = "audio"
        else:
            typ = "tv"
        targets.append({"name": m.group(1), "host": host or None,
                        "port": port or "8009", "type": typ})
    return targets

def gc_status():
    text = run_gc(["status"])
    if re.search(r"^\s*Idle", text):
        state = "idle"
    else:
        m = re.search(r"\(([A-Z_]+)\)", text)
        state = m.group(1) if m else "unknown"
    vol = re.search(r"volume=([0-9.]+)", text)
    mut = re.search(r"muted=(true|false)", text)
    return {
        "state": state,
        "title": tv_name() if state == "PLAYING" else None,
        "volume": float(vol.group(1)) if vol else None,
        "muted": mut.group(1) == "true" if mut else None,
    }

_targets_cache = {"t": 0, "v": None}

def gc_targets():
    now = time.time()
    if _targets_cache["v"] is not None and now - _targets_cache["t"] < 60:
        return _targets_cache["v"]
    cfg = load_cfg()
    targets = discovered_targets()
    if cfg.get("device") and not any(t.get("name") == cfg["device"] for t in targets):
        targets.append({"name": cfg["device"]})
    v = {"targets": targets, "current": cfg.get("device")}
    _targets_cache["t"] = now
    _targets_cache["v"] = v
    return v

def gc_select(name):
    cfg = load_cfg()
    cfg["device"] = name
    tmp = CFG + ".tmp"
    with open(tmp, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CFG)
    return {"ok": True, "action": "select", "target": name}

# --- foreground app: "now playing" source (persistent luna subscription) --------
APP_NAMES = {
    "com.webos.app.livetv": "Live TV",
    "com.webos.app.hdmi1": "HDMI 1",
    "com.webos.app.hdmi2": "HDMI 2",
    "com.webos.app.hdmi3": "HDMI 3",
    "com.webos.app.hdmi4": "HDMI 4",
    "youtube.leanback.v4": "YouTube",
    "com.spotify.tv.app": "Spotify",
    "com.webos.app.netflix": "Netflix",
    "com.webos.app.amazon": "Prime Video",
    "com.webos.app.apple": "Apple TV",
    "com.webos.app.discoveryplus": "Discovery+",
}

def friendly_app(appid):
    if not appid:
        return "TV Audio"
    for prefix, name in APP_NAMES.items():
        if appid.startswith(prefix):
            return name
    return appid.split(".")[-1]

_source_lock = threading.Lock()
_source = "TV Audio"

def source_watch():
    global _source
    cmd = ["luna-send", "-i",
           "luna://com.webos.service.applicationManager/getForegroundAppInfo",
           '{"subscribe":true}']
    while True:
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, text=True, bufsize=1)
            for line in proc.stdout:
                m = re.search(r'"appId"\s*:\s*"([^"]+)"', line.strip())
                if m:
                    if m.group(1) in ("com.impecabel.webostvcast", "com.github.jrocharodrigues.webostvcast"):
                        continue   # our own dialog must not become the source
                    with _source_lock:
                        _source = friendly_app(m.group(1))
                    print("source:", _source)
        except Exception as e:
            print("source: subscription error:", e)
        time.sleep(5)

# --- TV power state: event-driven (persistent luna subscription) -----------------
# No polling: one long-lived luna-send subscription pushes power-change events;
# we react the moment the TV leaves Active (auto-stop) and on wake (auto-start
# when enabled).
def cast_start():
    cfg = load_cfg()
    if not cfg.get("device"):
        return
    url = "http://%s:%d/live.wav" % (host_ip(), PORT)
    with _source_lock:
        src = _source
    try:
        run_gc(["load", url, "-c", "audio/wav", "--transcode=false", "--detach",
                "--live", "--title", src, "--artist", tv_name()],
               timeout=25, device=cfg["device"])
    except Exception as e:
        print("power: auto-start failed:", e)

def power_watch():
    was_active = True
    cmd = ["luna-send", "-i",
           "luna://com.webos.service.tvpower/power/getPowerState",
           '{"subscribe":true}']
    while True:
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, text=True, bufsize=1)
            for line in proc.stdout:
                line = line.strip()
                if not line:
                    continue
                m = re.search(r'"state"\s*:\s*"([^"]+)"', line)
                state = m.group(1) if m else None
                m = re.search(r'"onOff"\s*:\s*"([^"]+)"', line)
                onoff = m.group(1) if m else None
                off = (state is not None and state != "Active") or onoff == "off"
                if off and was_active:
                    print("power: TV leaving Active — stopping cast")
                    try:
                        run_gc(["stop"], device=load_cfg().get("device") or None)
                    except Exception as e:
                        print("power: stop failed:", e)
                    was_active = False
                elif not off and not was_active and state == "Active":
                    print("power: TV Active again")
                    if load_cfg().get("auto_start"):
                        time.sleep(5)
                        cast_start()
                    was_active = True
        except Exception as e:
            print("power: subscription error:", e)
        time.sleep(5)   # reconnect delay if the subscription drops

# --- web UI page (same as the container version) ------------------------------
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
 .now-title{font-size:1.6rem;font-weight:650}
 .label{font-size:.75rem;text-transform:uppercase;letter-spacing:.1em;color:#8a94a0;margin-bottom:.7rem;
  display:flex;justify-content:space-between;align-items:center}
 .pills{display:flex;flex-direction:column;gap:.5rem}
 .pill{display:flex;justify-content:space-between;align-items:center;padding:.9rem 1rem;
  border-radius:12px;background:#1c2734;border:1px solid #263444;color:#cfd6dd;cursor:pointer;
  font-size:1.05rem;text-align:left;transition:all .15s}
 .pill:hover{border-color:#3d4d5f;background:#22303e;color:#fff}
 .pill.active{background:#1f7a3d;border-color:#2ecc71;color:#fff}
 .pill.selected{background:#2a3f57;border-color:#4a6a8c;color:#fff}
 .pill .hint{font-size:.8rem;opacity:.7;margin-left:.6rem;white-space:nowrap}
 .controls{display:flex;align-items:center;gap:1rem;flex-wrap:wrap}
 .controls.hidden{display:none}
 #toggle{flex:1;min-width:150px;font-size:1.15rem;font-weight:600;padding:.9rem 1rem;border:0;
  border-radius:12px;background:#1f7a3d;color:#fff;cursor:pointer;transition:all .15s}
 #toggle:hover{filter:brightness(1.1)}
 #toggle.playing{background:#8c2f2f}
 #mute{background:#26323f;border:0;color:#cfd6dd;border-radius:10px;padding:.8rem 1.1rem;cursor:pointer}
 #mute:hover{background:#2d3c4d}
 .volwrap{display:flex;align-items:center;gap:.6rem;flex:2;min-width:170px}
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
  <div id="nowSub" class="label" style="margin:.4rem 0 0">waiting…</div>
 </div>
 <div class="card">
  <div class="label">Cast target — tap to play <button id="trefresh" class="pill" style="padding:.3rem .8rem">↻ rescan</button></div>
  <div id="targets" class="pills">scanning…</div>
 </div>
 <div class="card controls hidden" id="controls">
  <button id="toggle">▶ Play</button>
  <div class="volwrap">
   <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round"><path d="M3 9v6h4l6 4V5L7 9H3z"/><path d="M16 9a4 4 0 0 1 0 6"/></svg>
   <input type="range" id="vol" min="0" max="1" step="0.02" value="0.4">
   <span id="volVal">0.40</span>
  </div>
  <button id="mute">Mute</button>
 </div>
 <footer>
  <span class="chip" id="encChip">capture: …</span>
 </footer>
</div>
<div id="toast"></div>
<script>
const $=id=>document.getElementById(id);
const ICONS={
 tv:'<svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="4" width="20" height="13" rx="2"/><path d="M8 21h8"/></svg>',
 audio:'<svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2"><rect x="5" y="3" width="12" height="16" rx="2"/><circle cx="11" cy="8" r="2.5"/><circle cx="11" cy="14.5" r="1.3"/></svg>',
 group:'<svg viewBox="0 0 24 24" width="18" height="18" fill="none"><rect x="2.5" y="2.5" width="11" height="15" rx="2" stroke="currentColor" stroke-width="2"/><circle cx="8" cy="8" r="2" stroke="currentColor" stroke-width="1.6"/><circle cx="8" cy="12.5" r="1" stroke="currentColor" stroke-width="1.4"/><path fill="currentColor" fill-rule="evenodd" d="M12.5 6.5h7a2 2 0 0 1 2 2v11a2 2 0 0 1-2 2h-7a2 2 0 0 1-2-2v-11a2 2 0 0 1 2-2zM13.8 11a2.2 2.2 0 1 0 4.4 0 2.2 2.2 0 1 0-4.4 0zM14.9 16.5a1.1 1.1 0 1 0 2.2 0 1.1 1.1 0 1 0-2.2 0z"/></svg>'
};
let toastTimer=null,lastStatus=null,current='start',currentTarget=null,optimisticUntil=0,playing=false;
function toast(msg,err){const t=$('toast');t.textContent=msg;t.className=err?'err':'';
 t.style.opacity=1;clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.style.opacity=0,2600);}
async function api(path,opts){
 try{const r=await fetch('/api/'+path,opts||{method:'GET'});return await r.json();}
 catch(e){return {ok:false,error:String(e)}}
}
function busy(b,on){b.disabled=on;b.style.opacity=on?.5:1}
function setPlaying(on){
 playing=on;
 const t=$('toggle');
 if(on){t.textContent='■ Stop';t.className='playing';}
 else{t.textContent='▶ Play';t.className='';}
}
function renderPills(){
 $('controls').classList.toggle('hidden', !currentTarget);
 const el=$('targets');
 Array.from(el.children).forEach(b=>{
  const n=b.dataset.name;
  b.className='pill'+(playing&&n===currentTarget?' active':(n===currentTarget?' selected':''));
  const h=b.querySelector('.hint');
  if(h)h.textContent=playing&&n===currentTarget?'▶ playing':'';
 });
}
async function castTo(name){
 toast('Casting to '+name+'…');
 if(playing){await api('stop',{method:'POST'});}
 const r1=await api('select?target='+encodeURIComponent(name),{method:'POST'});
 if(!r1.ok){toast('Select failed: '+(r1.error||''),true);return;}
 currentTarget=name;
 const r2=await api('start',{method:'POST'});
 if(r2.ok){
  setPlaying(true);optimisticUntil=Date.now()+10000;
  toast('Playing on '+name);
 } else {
  toast('Failed: '+(r2.error||r2.out||''),true);
 }
 renderPills();refresh();
}
$('toggle').onclick=async()=>{const b=$('toggle');busy(b,true);
 if(playing){
  const r=await api('stop',{method:'POST'});
  if(r.ok){setPlaying(false);toast('Stopped');}else toast('Stop failed',true);
  renderPills();
 } else {
  if(!currentTarget){toast('Pick a cast target above',true);busy(b,false);return;}
  const r=await api('start',{method:'POST'});
  if(r.ok){setPlaying(true);optimisticUntil=Date.now()+10000;toast('Playing on '+currentTarget);}
  else toast('Failed: '+(r.error||r.out||''),true);
  renderPills();
 }
 busy(b,false);refresh();};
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
$('trefresh').onclick=()=>{toast('Rescanning devices…');loadTargets(true);};
async function loadTargets(force){
 const el=$('targets');
 if(!el.children.length)el.innerHTML='<span class="chip">scanning…</span>';
 const t=await api('targets'+(force?'?refresh=1':''));
 if(!t||!t.targets||!t.targets.length){if(!el.children.length)el.innerHTML='<span class="chip">no devices found</span>';return;}
 currentTarget=t.current||currentTarget;
 el.innerHTML='';
 for(const x of t.targets){
  const b=document.createElement('button');
  b.className='pill';
  b.dataset.name=x.name;
  b.innerHTML='<span style="display:flex;align-items:center;gap:.6rem">'+ICONS[x.type||'tv']+'<span>'+x.name+'</span></span><span class="hint"></span>';
  b.onclick=()=>castTo(x.name);
  el.appendChild(b);
 }
 renderPills();
}
function setState(s){
 const st=$('state');
 const p=String(s.state||'offline').toUpperCase();
 if(p==='PLAYING'){st.textContent='Playing';st.className='state playing';}
 else if(p==='BUFFERING'||p==='UNKNOWN'){st.textContent='Connecting';st.className='state connecting';}
 else if(p==='IDLE'){st.textContent='Idle';st.className='state';}
 else{st.textContent='Offline';st.className='state';}
 current=p==='IDLE'?'start':'stop';
 if(Date.now()>optimisticUntil){
  const live=(p!=='IDLE'&&p!=='OFFLINE');
  setPlaying(live);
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
 $('nowSub').textContent=s.state==='idle'?'Pick a target below':('Now: '+(s.source||'TV'));
 $('mute').textContent=s.muted?'Unmute':'Mute';
 if(typeof s.volume==='number'&&!isNaN(s.volume)&&document.activeElement!==$('vol')){$('vol').value=s.volume;$('volVal').textContent=s.volume.toFixed(2);}
 $('encChip').textContent=s.capture?'capture: running':'capture: restarting';
}
setInterval(refresh,4000);
refresh();loadTargets();
</script></body></html>"""


# --- HTTP server -------------------------------------------------------------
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
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif self.path.startswith("/live"):
            zero = self.path.startswith("/live0.wav")
            self.send_response(200)
            self.send_header("Content-Type", "audio/wav")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Connection", "close")
            self.end_headers()
            print("stream: client connected %.0fms after epoch" % (time.time() * 1000))
            try:
                self.wfile.write(wav_header(zero))
                # 1) burst the existing backlog at full speed so the receiver
                #    crosses its ~12MB buffering threshold in seconds
                with _lock:
                    backlog = [ _chunks[s] for s in sorted(_chunks) ]
                for data in backlog:
                    try:
                        self.wfile.write(data)
                    except (BrokenPipeError, ConnectionResetError):
                        return
                last = _seq
                # 2) then pace delivery at real-time rate (48kHz stereo 16-bit)
                start = time.time()
                sent = 0
                rate = RATE * 4
                while True:
                    with _lock:
                        if _seq > last:
                            for s in range(last + 1, _seq + 1):
                                data = _chunks.get(s)
                                if not data:
                                    continue
                                try:
                                    self.wfile.write(data)
                                except (BrokenPipeError, ConnectionResetError):
                                    return
                                sent += len(data)
                                target = start + sent / rate
                                wait = target - time.time()
                                if wait > 0:
                                    time.sleep(wait)
                            last = _seq
                    time.sleep(0.05)
            except Exception:
                pass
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
        try:
            if name == "luna":
                svc = (q.get("service") or [""])[0]
                mth = (q.get("method") or [""])[0]
                pay = (q.get("payload") or ["{}"])[0]
                if not svc or not mth:
                    return self._json({"returnValue": False,
                                       "errorText": "service and method required"}, 400)
                try:
                    out = subprocess.run(
                        ["luna-send", "-w", "30", "-n", "1", "-f",
                         "luna://%s/%s" % (svc, mth), pay],
                        capture_output=True, text=True, timeout=40)
                    self._json({"returnValue": True, "out": (out.stdout or "")[:20000]})
                except Exception as e:
                    self._json({"returnValue": False, "errorText": str(e)})
            elif name == "status":
                cfg = load_cfg()
                if not cfg.get("device"):
                    s = {"state": "idle", "title": None, "volume": None, "muted": None}
                else:
                    s = gc_status()
                s["capture"] = _running
                with _source_lock:
                    s["source"] = _source
                s["url"] = "http://%s:%d/live.wav" % (host_ip(), PORT)
                return self._json(s)
            if name == "targets":
                if (q.get("refresh") or [""])[0] == "1":
                    _targets_cache["t"] = 0   # force a fresh scan
                return self._json(gc_targets())
            if name == "select":
                t = (q.get("target") or [""])[0]
                r = gc_select(t)
                return self._json(r, 200 if r.get("ok") else 400)
            if name == "start":
                cfg = load_cfg()
                if not cfg.get("device"):
                    return self._json({"ok": False, "action": "start",
                                       "error": "select a cast target first"}, 400)
                url = "http://%s:%d/live.wav" % (host_ip(), PORT)
                with _source_lock:
                    src = _source
                text = run_gc(["load", url, "-c", "audio/wav",
                               "--transcode=false", "--detach", "--live",
                               "--title", src, "--artist", tv_name()], timeout=25)
                ok = "error" not in text.lower()
                if ok:
                    threading.Thread(target=watch_playing,
                                     args=(cfg.get("device"),), daemon=True).start()
                return self._json({"ok": ok, "action": "start",
                                   "title": tv_name(), "source": src, "url": url,
                                   "out": text.strip()[-300:],
                                   "error": None if ok else text.strip()[-300:]})
            if name == "stop":
                text = run_gc(["stop"])
                return self._json({"ok": True, "out": text.strip()[-200:]})
            if name == "volume":
                v = min(1.0, max(0.0, float((q.get("value") or ["0.4"])[0])))
                text = run_gc(["volume", "%.2f" % v])
                return self._json({"ok": "error" not in text.lower(),
                                   "error": text.strip()[-200:] if "error" in text.lower() else None})
            if name == "mute":
                state = (q.get("state") or ["toggle"])[0]
                if state == "toggle":
                    state = "off" if gc_status().get("muted") else "on"
                if state not in ("on", "off"):
                    return self._json({"ok": False, "error": "state must be on|off"}, 400)
                text = run_gc(["mute" if state == "on" else "unmute"])
                return self._json({"ok": True, "muted": state == "on"})
        except Exception as e:
            return self._json({"ok": False, "error": str(e)}, 500)
        self._json({"error": "unknown endpoint"}, 404)

def log(msg):
    print(msg, flush=True)

if __name__ == "__main__":
    os.makedirs(DIR, exist_ok=True)
    boot_delay = int(os.environ.get("BOOT_DELAY", "60"))
    if boot_delay > 0:
        log("webos-tv-native: waiting %ds for boot to settle" % boot_delay)
        time.sleep(boot_delay)
    ring_file_preload()
    threading.Thread(target=capture_loop, daemon=True).start()
    threading.Thread(target=power_watch, daemon=True).start()
    threading.Thread(target=source_watch, daemon=True).start()
    log("webos-tv-native: arecord %s -> :%d/live.wav, UI on /, sender %s"
        % (DEV, PORT, GCBIN))
    # rebind cleanly even if a previous instance lingers briefly
    H.allow_reuse_address = True
    ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
