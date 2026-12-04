#!/usr/bin/env python3
"""tv-send — Cast sender with device discovery, volume, mute and metadata.

Config: /etc/tv-cast-send.json
  {"device": "Boom Box", "host": null, "url": "http://192.168.1.113:8082/live.mp3",
   "ctype": "audio/mpeg", "tv_name": "LG TV"}

Discovery: by friendly name first (mDNS via zeroconf), falling back to the
pinned "host" when discovery can't see the device (some LXC bridges block
multicast). Metadata shown on the device is just the TV's name (tv_name).

Commands:
  tv-send start            start casting the configured stream
  tv-send stop
  tv-send volume 0.4       set device volume 0.0-1.0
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

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

def tv_name(cfg):
    return cfg.get("tv_name") or "LG TV"

HOST_CACHE = "/srv/tv-cast/cast-host.cache"
CACHE_TTL = 900  # 15 min — refresh on every "start"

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
    # 1. fresh cache (fast path for volume/mute/status)
    if not refresh:
        ip = cached_host()
        if ip:
            return pychromecast.Chromecast(ip), True
    # 2. mDNS discovery by friendly name
    if device:
        cast, ip = discover_by_name(device)
        if cast is not None:
            save_host(ip)
            return cast, True
    # 3. pinned host / stale cache as resilience fallback
    host = cfg.get("host") or cached_host()
    if host:
        save_host(host)   # remember it so volume/mute/status stay fast
        return pychromecast.Chromecast(host), True
    raise SystemExit("device %r not found via mDNS (and no host configured in %s)" % (device, CFG))

def main():
    if len(sys.argv) < 2:
        print("usage: tv-send {start|stop|volume <0-1>|mute on|off|status}")
        return 1
    cmd = sys.argv[1]
    cfg = load_cfg()
    cast, _ok = get_cast(cfg, refresh=(cmd == "start"))
    try:
        cast.wait(timeout=10)
    except Exception:
        # Receiver app not running (e.g. right after stop/quit_app):
        # report idle instead of failing the whole call.
        if cmd == "status":
            print(json.dumps({"state": "idle", "title": None, "volume": None, "muted": None}))
            return 0
        raise
    mc = cast.media_controller

    if cmd == "start":
        title = tv_name(cfg)
        # title= only: a metadata={} dict left the receiver session empty on
        # Chromecast Audio (load accepted, nothing loaded). The title alone
        # still shows the TV name on the device.
        mc.play_media(
            cfg["url"],
            cfg.get("ctype", "audio/mpeg"),
            title=title,
        )
        mc.block_until_active(timeout=10)
        print(json.dumps({"ok": True, "action": "start", "title": title, "url": cfg["url"]}))
    elif cmd == "stop":
        try:
            mc.stop()
        except Exception:
            pass
        try:
            cast.quit_app()   # hard-stop: kills the receiver session entirely
        except Exception:
            pass
        print(json.dumps({"ok": True, "action": "stop"}))
    elif cmd == "volume":
        v = min(1.0, max(0.0, float(sys.argv[2])))
        cast.set_volume(v)
        print(json.dumps({"ok": True, "action": "volume", "volume": v}))
    elif cmd == "mute":
        on = sys.argv[2] == "on"
        cast.set_volume_muted(on)
        print(json.dumps({"ok": True, "action": "mute", "muted": on}))
    elif cmd == "status":
        # pychromecast's media-status reporting is unreliable on Chromecast
        # Audio (stays UNKNOWN/empty even while playing). go-chromecast reads
        # the receiver state reliably — it showed PLAYING correctly from day 1.
        host = cfg.get("host") or cached_host()
        if not host:
            print(json.dumps({"state": "unknown", "title": None,
                              "volume": None, "muted": None,
                              "error": "no device host known yet"}))
            return 0
        try:
            out = subprocess.run([GCBIN, "-a", host, "-p", "8009", "status"],
                                 capture_output=True, text=True, timeout=15)
            text = (out.stdout or "") + (out.stderr or "")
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
    cast.disconnect()
    return 0

if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:
        print(json.dumps({"ok": False, "error": str(e)}))
        sys.exit(1)
