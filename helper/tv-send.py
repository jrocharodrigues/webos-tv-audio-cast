#!/usr/bin/env python3
"""tv-send — Cast sender. Single tool: go-chromecast (proven reliable on
Chromecast Audio: load, stop, volume, mute, status).

Config: /etc/tv-cast-send.json
  {"host": "192.168.1.134", "url": "http://192.168.1.113:8082/live.mp3",
   "ctype": "audio/mpeg", "tv_name": "OLED42C34LA"}

Commands:
  tv-send start            start casting the configured stream
  tv-send stop
  tv-send volume 0.4
  tv-send mute on|off
  tv-send status           JSON: state/title/volume/muted

Note: the Cast device shows the stream URL as its media title; the TV name
(tv_name) is shown in the web UI / CLI status.
"""
import json
import os
import re
import subprocess
import sys
import time

CFG = "/etc/tv-cast-send.json"
TARGETS = "/etc/tv-cast-targets.json"
GCBIN = "/usr/local/bin/go-chromecast"
HOST_CACHE = "/srv/tv-cast/cast-host.cache"
CACHE_TTL = 900  # 15 min

def load_targets():
    try:
        with open(TARGETS) as f:
            return json.load(f).get("targets", [])
    except Exception:
        return []

def save_cfg(cfg):
    tmp = CFG + ".tmp"
    with open(tmp, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CFG)

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

def tv_name(cfg):
    return cfg.get("tv_name") or "LG TV"

def cached_host():
    try:
        with open(HOST_CACHE) as f:
            ip = f.read().strip()
        if ip and time.time() - os.path.getmtime(HOST_CACHE) < CACHE_TTL:
            return ip
    except Exception:
        pass
    return None

def save_host(ip):
    if not ip:
        return
    try:
        with open(HOST_CACHE + ".tmp", "w") as f:
            f.write(ip)
        os.replace(HOST_CACHE + ".tmp", HOST_CACHE)
    except Exception:
        pass

def main():
    if len(sys.argv) < 2:
        print("usage: tv-send {start|stop|volume <0-1>|mute on|off|status}")
        return 1
    cmd = sys.argv[1]
    cfg = load_cfg()

    def gc_host():
        host = cfg.get("host") or cached_host()
        if not host:
            raise SystemExit('no device host known — set "host" in %s (or run once with CAST_ADDR)' % CFG)
        return host

    def run_gc(args, timeout=15):
        out = subprocess.run([GCBIN, "-a", gc_host(), "-p", "8009"] + args,
                             capture_output=True, text=True, timeout=timeout)
        return (out.stdout or "") + (out.stderr or "")

    if cmd == "start":
        save_host(gc_host())
        text = run_gc(["load", cfg["url"], "-c", cfg.get("ctype", "audio/mpeg"),
                       "--transcode=false", "--detach"], timeout=25)
        ok = "error" not in text.lower()
        print(json.dumps({"ok": ok, "action": "start", "title": tv_name(cfg),
                          "url": cfg["url"], "out": text.strip()[-200:]}))
    elif cmd == "stop":
        text = run_gc(["stop"])
        print(json.dumps({"ok": True, "action": "stop", "out": text.strip()[-200:]}))
    elif cmd == "volume":
        v = min(1.0, max(0.0, float(sys.argv[2])))
        run_gc(["volume", "%.2f" % v])
        print(json.dumps({"ok": True, "action": "volume", "volume": v}))
    elif cmd == "mute":
        on = sys.argv[2] == "on"
        run_gc(["mute" if on else "unmute"])
        print(json.dumps({"ok": True, "action": "mute", "muted": on}))
    elif cmd == "targets":
        print(json.dumps({"targets": load_targets(), "current": cfg.get("host")}))
    elif cmd == "select":
        name = sys.argv[2] if len(sys.argv) > 2 else ""
        for t in load_targets():
            if t.get("name") == name:
                cfg["host"] = t.get("host")
                cfg["device"] = t.get("name")
                save_cfg(cfg)
                save_host(t.get("host"))
                print(json.dumps({"ok": True, "action": "select", "target": name,
                                  "host": t.get("host")}))
                return 0
        print(json.dumps({"ok": False, "error": "no such target: %r" % name}))
        return 1
    elif cmd == "status":
        try:
            text = run_gc(["status"])
        except Exception as e:
            print(json.dumps({"state": "unknown", "title": None,
                              "volume": None, "muted": None,
                              "error": "status read failed: %s" % e}))
            return 0
        if re.search(r"^\s*Idle", text):
            state = "idle"
        else:
            m = re.search(r"\(([A-Z_]+)\)", text)
            state = m.group(1) if m else "unknown"
        vol = re.search(r"volume=([0-9.]+)", text)
        mut = re.search(r"muted=(true|false)", text)
        print(json.dumps({
            "state": state,
            "title": tv_name(cfg) if state == "PLAYING" else None,
            "volume": float(vol.group(1)) if vol else None,
            "muted": mut.group(1) == "true" if mut else None,
        }))
    else:
        print("unknown command %r" % cmd)
        return 1
    return 0

if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:
        print(json.dumps({"ok": False, "error": str(e)}))
        sys.exit(1)
