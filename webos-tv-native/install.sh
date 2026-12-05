#!/bin/sh
# Install webos-tv-native on the rooted webOS TV (run on your Mac).
# Usage: sh install.sh <TV_IP> [--auto-start]
set -e

TV=""
AUTOSTART=off
while [ $# -gt 0 ]; do
  case "$1" in
    --auto-start) AUTOSTART=on; shift ;;
    --*) echo "unknown option $1"; exit 1 ;;
    *) [ -z "$TV" ] && TV="$1" || { echo "extra argument $1"; exit 1; }; shift ;;
  esac
done
[ -n "$TV" ] || { echo "usage: sh install.sh <TV_IP> [--auto-start]"; exit 1; }
ROOT="$(cd "$(dirname "$0")" && pwd)"

if [ ! -f "$ROOT/go-chromecast-arm" ]; then
  echo "downloading go-chromecast-arm (release asset)..."
  curl -fsSL -o "$ROOT/go-chromecast-arm" \
    "https://github.com/jrocharodrigues/webos-tv-audio-cast/releases/download/webos-tv-native-v0.3.4/go-chromecast-arm"
  chmod +x "$ROOT/go-chromecast-arm"
fi

ssh "root@$TV" "mkdir -p /home/root/webos-tv-cast/bin"
scp "$ROOT/webos-tv-native.py" "root@$TV:/home/root/webos-tv-cast/webos-tv-native.py"
# remove the target first: scp cannot overwrite a file that is being
# executed (ETXTBSY), and a cast command may be mid-flight.
ssh "root@$TV" "rm -f /home/root/webos-tv-cast/bin/go-chromecast"
scp "$ROOT/go-chromecast-arm" "root@$TV:/home/root/webos-tv-cast/bin/go-chromecast"
ssh "root@$TV" "chmod 0755 /home/root/webos-tv-cast/bin/go-chromecast"
AUTOSTART_BOOL=false
[ "$AUTOSTART" = "on" ] && AUTOSTART_BOOL=true
# device is picked at cast time; the TV name comes from the TV itself.
# host_ip = the TV's own address (the installer already has it) so the
# CCA is told a URL it can actually reach.
printf '{"device": null, "tv_name": null, "host_ip": "%s", "auto_start": %s}\n' \
  "$TV" "$AUTOSTART_BOOL" \
  | ssh "root@$TV" "cat > /home/root/webos-tv-cast/webos-tv-cast-send.json"

# kill the container-era daemon (it pushes PCM to the old helper) — we capture locally now
ssh "root@$TV" "kill \$(ps -w | grep 'init.d/70-webos-tv-audio-cast\$' | grep -v grep | awk '{print \$1}') \$(pidof arecord) 2>/dev/null; true"

scp "$ROOT/70-webos-tv-native-cast" "root@$TV:/var/lib/webosbrew/init.d/70-webos-tv-native-cast"
ssh "root@$TV" "chmod +x /var/lib/webosbrew/init.d/70-webos-tv-native-cast"
# from-zero restart: kill ANY instance (boot-time or ssh-time) via a
# /proc scan — the only reliable probe on webOS — then start fresh.
ssh "root@$TV" "for d in /proc/[0-9]*; do [ -r \$d/cmdline ] || continue; c=\$(tr '\\0' ' ' < \$d/cmdline 2>/dev/null); case \"\$c\" in *python3*webos-tv-native.p[y]*) kill \${d#/proc/} 2>/dev/null;; esac; done; killall arecord 2>/dev/null; sleep 2; rm -f /tmp/webos-tv-native-cast.pid; mkdir -p /var/lib/webosbrew/init.d && /var/lib/webosbrew/init.d/70-webos-tv-native-cast"
sleep 3

echo "installed. Web UI: http://$TV:8081"
echo "check log:  ssh root@$TV 'tail -20 /tmp/webos-tv-native-cast.log'"
