#!/bin/sh
# Install webos-tv-native on the rooted webOS TV (run on your Mac).
# Usage: sh install.sh <TV_IP> [--device NAME] [--name TV_NAME] [--auto-start]
set -e

TV=""
DEVICE=""
TVNAME=""
AUTOSTART=off
while [ $# -gt 0 ]; do
  case "$1" in
    --device) DEVICE="$2"; shift 2 ;;
    --name) TVNAME="$2"; shift 2 ;;
    --auto-start) AUTOSTART=on; shift ;;
    --*) echo "unknown option $1"; exit 1 ;;
    *) [ -z "$TV" ] && TV="$1" || { echo "extra argument $1"; exit 1; }; shift ;;
  esac
done
[ -n "$TV" ] || { echo "usage: sh install.sh <TV_IP> [--device NAME] [--name TV_NAME] [--auto-start]"; exit 1; }
ROOT="$(cd "$(dirname "$0")" && pwd)"

if [ ! -f "$ROOT/go-chromecast-arm" ]; then
  echo "downloading go-chromecast-arm (release asset)..."
  curl -fsSL -o "$ROOT/go-chromecast-arm" \
    "https://github.com/jrocharodrigues/webos-tv-audio-cast/releases/download/webos-tv-native-v0.3.4/go-chromecast-arm"
  chmod +x "$ROOT/go-chromecast-arm"
fi

ssh "root@$TV" "mkdir -p /home/root/webos-tv-cast/bin"
scp "$ROOT/webos-tv-native.py" "root@$TV:/home/root/webos-tv-cast/webos-tv-native.py"
scp "$ROOT/go-chromecast-arm" "root@$TV:/home/root/webos-tv-cast/bin/go-chromecast"
ssh "root@$TV" "chmod 0755 /home/root/webos-tv-cast/bin/go-chromecast"
AUTOSTART_BOOL=false
[ "$AUTOSTART" = "on" ] && AUTOSTART_BOOL=true
if [ -n "$TVNAME" ]; then
  TVNAME_JSON="\"$TVNAME\""
else
  TVNAME_JSON=null   # auto-detected on the TV (its own model name)
fi
printf '{"device": %s, "tv_name": %s, "host_ip": null, "auto_start": %s}\n' \
  "$( [ -n "$DEVICE" ] && printf '"%s"' "$DEVICE" || printf 'null' )" \
  "$TVNAME_JSON" "$AUTOSTART_BOOL" \
  | ssh "root@$TV" "cat > /home/root/webos-tv-cast/webos-tv-cast-send.json"

# kill the container-era daemon (it pushes PCM to the old helper) — we capture locally now
ssh "root@$TV" "kill \$(ps -w | grep 'init.d/70-webos-tv-audio-cast\$' | grep -v grep | awk '{print \$1}') \$(pidof arecord) 2>/dev/null; true"

scp "$ROOT/70-webos-tv-native-cast" "root@$TV:/var/lib/webosbrew/init.d/70-webos-tv-native-cast"
ssh "root@$TV" "chmod +x /var/lib/webosbrew/init.d/70-webos-tv-native-cast"
ssh "root@$TV" "mkdir -p /var/lib/webosbrew/init.d && /var/lib/webosbrew/init.d/70-webos-tv-native-cast"
sleep 3

echo "installed. Web UI: http://$TV:8081"
echo "check log:  ssh root@$TV 'tail -20 /tmp/webos-tv-native-cast.log'"
