#!/usr/bin/env python3
"""webos-tv-cast-send — Cast sender. Single tool: go-chromecast.

Fully name-based: the Cast device is addressed by its friendly name
("Boom Box", "Home group", ...) and resolved via mDNS by go-chromecast
itself (verified working inside the helper LXC). The optional "host" in
the config is only a fallback when discovery fails.

Config: /etc/webos-tv-cast-send.json
  {"device": "Boom Box", "host": null, "url": "http://192.168.1.113:8082/live.mp3",
   "ctype": "audio/mpeg", "tv_name": "OLED42C34LA"}

Commands:
  webos-tv-cast-send targets           auto-discovered device/group list + current
  webos-tv-cast-send select <name>     switch the active target by friendly name
  webos-tv-cast-send start / stop / volume <0-1> / mute on|off / status
"""
import json
import os
import re
import subprocess
import sys
import time

CFG = "/etc/webos-tv-cast-send.json"
TARGETS = "/etc/webos-tv-cast-targets.json"
GCBIN = "/usr/local/bin/go-chromecast"
HOST_CACHE = "/srv/webos-tv-cast/cast-host.cache"
CACHE_TTL = 900  # 15 min

def load_cfg():
    try:
        with open(CFG) as f:
            return json.load(f)
    except Exception:
        return {}

def save_cfg(cfg):
    tmp = CFG + ".tmp"
    with open(tmp, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CFG)

def tv_name(cfg):
    return cfg.get("tv_name") or "LG TV"

def load_static_targets():
    try:
        with open(TARGETS) as f:
            return json.load(f).get("targets", [])
    except Exception:
        return []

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

def discovered_targets(timeout=8):
    """Parse 'go-chromecast ls' (mDNS) into [{name, host}]."""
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
        host = a.group(1).rsplit(":", 1)[0] if a else None
        targets.append({"name": m.group(1), "host": host})
    return targets

def main():
    if len(sys.argv) < 2:
        print("usage: webos-tv-cast-send {targets|select <name>|start|stop|volume <0-1>|mute on|off|status}")
        return 1
    cmd = sys.argv[1]
    cfg = load_cfg()

    def run_gc(args, timeout=15):
        # name first (mDNS resolution, works in the LXC); host as fallback.
        name = cfg.get("device")
        if name:
            out = subprocess.run([GCBIN, "-n", name] + args,
                                 capture_output=True, text=True, timeout=timeout)
            text = (out.stdout or "") + (out.stderr or "")
            if "no cast devices found" not in text and "unable to find" not in text:
                return text
        host = cfg.get("host") or cached_host()
        if host:
            out = subprocess.run([GCBIN, "-a", host, "-p", "8009"] + args,
                                 capture_output=True, text=True, timeout=timeout)
            return (out.stdout or "") + (out.stderr or "")
        raise SystemExit("device %r not found via mDNS (and no fallback host configured)" % (name or "?"))

    if cmd == "targets":
        targets = discovered_targets() or load_static_targets()
        # keep the current device visible even if it didn't answer discovery
        if cfg.get("device") and not any(t.get("name") == cfg["device"] for t in targets):
            targets.append({"name": cfg["device"], "host": cfg.get("host")})
        print(json.dumps({"targets": targets, "current": cfg.get("device")}))
    elif cmd == "select":
        name = sys.argv[2] if len(sys.argv) > 2 else ""
        host = None
        for t in discovered_targets() + load_static_targets():
            if t.get("name") == name:
                host = t.get("host")
                break
        cfg["device"] = name
        if host:
            cfg["host"] = host
            save_host(host)
        save_cfg(cfg)
        print(json.dumps({"ok": True, "action": "select", "target": name, "host": host}))
    elif cmd == "start":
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
