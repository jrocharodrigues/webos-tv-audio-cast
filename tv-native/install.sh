#!/bin/sh
# Install tv-native on the rooted webOS TV (run on your Mac).
# Requires: go-chromecast-arm built on the Proxmox host first (see README),
#           scp'd to ./go-chromecast-arm next to this script.
# Usage: sh install.sh <TV_IP> [device_name]
set -e

TV="${1:?usage: sh install.sh <TV_IP> [device_name]}"
DEVICE="${2:-Boom Box}"
TVNAME="${3:-OLED42C34LA}"
ROOT="$(cd "$(dirname "$0")" && pwd)"

[ -f "$ROOT/go-chromecast-arm" ] || {
  echo "missing ./go-chromecast-arm — build it on the Proxmox host first:"
  echo "  ssh root@<proxmox> 'apt-get install -y -qq golang && cd /tmp && rm -rf gc && git clone -q --depth 1 --branch v0.3.4 https://github.com/vishen/go-chromecast gc && cd gc && GOOS=linux GOARCH=arm GOARM=7 CGO_ENABLED=0 go build -o go-chromecast-arm .'"
  echo "  scp root@<proxmox>:/tmp/gc/go-chromecast-arm $ROOT/"
  exit 1
}

ssh "root@$TV" "mkdir -p /home/root/tv-cast/bin"
scp "$ROOT/tv-native.py" "root@$TV:/home/root/tv-cast/tv-native.py"
scp "$ROOT/go-chromecast-arm" "root@$TV:/home/root/tv-cast/bin/go-chromecast"
ssh "root@$TV" "chmod 0755 /home/root/tv-cast/bin/go-chromecast"
printf '{"device": "%s", "tv_name": "%s", "host_ip": null}\n' "$DEVICE" "$TVNAME" \
  | ssh "root@$TV" "cat > /home/root/tv-cast/tv-cast-send.json"

# kill the container-era daemon (it pushes PCM to the old helper) — we capture locally now
ssh "root@$TV" "kill \$(ps -w | grep 'init.d/70-tv-audio-cast\$' | grep -v grep | awk '{print \$1}') \$(pidof arecord) 2>/dev/null; true"

scp "$ROOT/70-tv-native-cast" "root@$TV:/var/lib/webosbrew/init.d/70-tv-native-cast"
ssh "root@$TV" "chmod +x /var/lib/webosbrew/init.d/70-tv-native-cast"
ssh "root@$TV" "mkdir -p /var/lib/webosbrew/init.d && /var/lib/webosbrew/init.d/70-tv-native-cast"
sleep 3

echo "installed. Web UI: http://$TV:8081"
echo "check log:  ssh root@$TV 'tail -20 /tmp/tv-native-cast.log'"
