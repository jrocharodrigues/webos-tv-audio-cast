#!/usr/bin/env python3
"""tv-send — Cast sender.

One tool per job:
  - go-chromecast: stop, volume, mute, status (reliable on Chromecast Audio)
  - pychromecast: ONLY the start-load, because it carries the title/metadata

Config: /etc/tv-cast-send.json
  {"device": "Boom Box", "host": "192.168.1.134",
   "url": "http://192.168.1.113:8082/live.mp3", "ctype": "audio/mpeg",
   "tv_name": "OLED42C34LA"}

Commands:
  tv-send start            start casting the configured stream (with TV name)
  tv-send stop
  tv-send volume 0.4
  tv-send mute on|off
  tv-send status           JSON: state/title/volume/muted
"""
import json
import os
import re
import subprocess
import sys
import time

import pychromecast

CFG = "/etc/tv-cast-send.json"
GCBIN = "/usr/local/bin/go-chromecast"
HOST_CACHE = "/srv/tv-cast/cast-host.cache"
CACHE_TTL = 900  # 15 min — refresh on every "start"

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

def tv_name(cfg):
    return cfg.get("tv_name") or "LG TV"

def discover_by_name(device, timeout=10):
    """Return (cast, ip) for a friendly name via mDNS, or (None, None)."""
    try:
        casts, browser = pychromecast.get_chromecasts(timeout=timeout)
    except Exception:
        return None, None
    if browser is not None:
        for info in browser.devices.values():
            if getattr(info, "friendly_name", None) == device:
                return pychromecast.Chromecast(info.host), info.host
    for cast in casts:
        if cast.name == device:
            return cast, cast.host
    return None, None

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

def get_cast(cfg, refresh=False):
    device = cfg.get("device")
    if not refresh:
        ip = cached_host()
        if ip:
            return pychromecast.Chromecast(ip)
    if device:
        cast, ip = discover_by_name(device)
        if cast is not None:
            save_host(ip)
            return cast
    host = cfg.get("host") or cached_host()
    if host:
        save_host(host)   # remember it so later calls stay fast
        return pychromecast.Chromecast(host)
    raise SystemExit("device %r not found via mDNS (and no host configured in %s)" % (device, CFG))

def main():
    if len(sys.argv) < 2:
        print("usage: tv-send {start|stop|volume <0-1>|mute on|off|status}")
        return 1
    cmd = sys.argv[1]
    cfg = load_cfg()

    def gc_host():
        host = cfg.get("host") or cached_host()
        if not host:
            raise SystemExit("no device host known yet — run 'start' once")
        return host

    def run_gc(args, timeout=15):
        out = subprocess.run([GCBIN, "-a", gc_host(), "-p", "8009"] + args,
                             capture_output=True, text=True, timeout=timeout)
        return (out.stdout or "") + (out.stderr or "")

    if cmd == "start":
        # pychromecast ONLY here: its load carries the title.
        cast = get_cast(cfg, refresh=True)
        try:
            cast.wait(timeout=10)
        except Exception:
            pass
        title = tv_name(cfg)
        cast.media_controller.play_media(
            cfg["url"],
            cfg.get("ctype", "audio/mpeg"),
            title=title,
        )
        try:
            cast.media_controller.block_until_active(timeout=10)
        except Exception:
            pass
        cast.disconnect()
        print(json.dumps({"ok": True, "action": "start", "title": title, "url": cfg["url"]}))
    elif cmd == "stop":
        run_gc(["stop"])
        print(json.dumps({"ok": True, "action": "stop"}))
    elif cmd == "volume":
        v = min(1.0, max(0.0, float(sys.argv[2])))
        run_gc(["volume", "%.2f" % v])
        print(json.dumps({"ok": True, "action": "volume", "volume": v}))
    elif cmd == "mute":
        on = sys.argv[2] == "on"
        run_gc(["mute" if on else "unmute"])
        print(json.dumps({"ok": True, "action": "mute", "muted": on}))
    elif cmd == "status":
        try:
            text = run_gc(["status"])
        except Exception as e:
            print(json.dumps({"state": "unknown", "title": None,
                              "volume": None, "muted": None,
                              "error": "status read failed: %s" % e}))
            return 0
        m = re.search(r"\(([A-Z_]+)\)", text)
        state = m.group(1) if m else "idle"
        title = None
        u = re.search(r"\[([^\]]+)\]", text)
        if u:
            title = u.group(1)
        vol = re.search(r"volume=([0-9.]+)", text)
        mut = re.search(r"muted=(true|false)", text)
        print(json.dumps({
            "state": state,
            "title": title,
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
