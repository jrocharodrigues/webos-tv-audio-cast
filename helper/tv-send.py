#!/usr/bin/env python3
"""tv-send — Cast sender with device discovery, volume, mute and metadata.

Config: /etc/tv-cast-send.json
  {"device": "Boom Box", "host": null, "url": "http://192.168.1.113:8082/live.mp3",
   "ctype": "audio/mpeg"}

Discovery: by friendly name first (mDNS via zeroconf), falling back to the
pinned "host" when discovery can't see the device (some LXC bridges block
multicast). Metadata title comes from /srv/tv-cast/now.json (pushed by the
TV daemon with the foreground app/input).

Commands:
  tv-send start            start casting the configured stream
  tv-send stop
  tv-send volume 0.4       set device volume 0.0-1.0
  tv-send mute on|off
  tv-send status           JSON: state/title/volume/muted/now
"""
import json
import os
import sys
import time

import pychromecast

CFG = "/etc/tv-cast-send.json"
STATE = "/srv/tv-cast/now.json"

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

def now_title():
    try:
        with open(STATE) as f:
            return json.load(f).get("title", "TV Audio")
    except Exception:
        return "TV Audio"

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
        return pychromecast.Chromecast(host), True
    raise SystemExit("device %r not found via mDNS (and no host configured in %s)" % (device, CFG))

def main():
    if len(sys.argv) < 2:
        print("usage: tv-send {start|stop|volume <0-1>|mute on|off|status}")
        return 1
    cmd = sys.argv[1]
    cfg = load_cfg()
    cast, _ok = get_cast(cfg, refresh=(cmd == "start"))
    cast.wait(timeout=10)
    mc = cast.media_controller

    if cmd == "start":
        title = now_title()
        mc.play_media(
            cfg["url"],
            cfg.get("ctype", "audio/mpeg"),
            title=title,
            metadata={"metadataType": 3, "title": title, "artist": "LG TV"},
        )
        mc.block_until_active(timeout=10)
        print(json.dumps({"ok": True, "action": "start", "title": title, "url": cfg["url"]}))
    elif cmd == "stop":
        mc.stop()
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
        cast.media_controller.update_status()
        st = mc.status
        print(json.dumps({
            "state": str(st.player_state) if st else "idle",
            "title": st.title if st else None,
            "volume": round(cast.status.volume_level, 2) if cast.status else None,
            "muted": bool(cast.status.volume_muted) if cast.status else None,
            "now": now_title(),
        }))
    else:
        print("unknown command %r" % cmd)
        return 1
    cast.disconnect()
    return 0

if __name__ == "__main__":
    sys.exit(main())
