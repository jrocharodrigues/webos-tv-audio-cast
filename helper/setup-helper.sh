#!/bin/sh
# Run INSIDE the helper LXC (installed by install.sh, or manually):
#   env HELPER_IP=192.168.1.50 CAST_DEVICE="Living Room Speaker" bash setup-helper.sh
# Installs ffmpeg + nginx + go-chromecast + the tv-cast services, and writes
# HELPER_IP / CAST_DEVICE into /usr/local/bin/castctl.
# Companion files are fetched from the repo when not already present in /root.
set -e

BASE_URL="${BASE_URL:-https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main}"
HELPER_IP="${HELPER_IP:-}"
CAST_DEVICE="${CAST_DEVICE:-}"

fetch() { # fetch <repo-relative path> <dest>
  echo "fetching $1"
  curl -fsSL "$BASE_URL/$1" -o "/root/$2"
}

echo "==> packages"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq ffmpeg nginx curl ca-certificates python3 icecast2

echo "==> icecast (for audio-only Cast devices: Chromecast Audio / Nest)"
sed -i 's|<source-password>[^<]*</source-password>|<source-password>tvcast</source-password>|; s|<relay-password>[^<]*</relay-password>|<relay-password>tvcast</relay-password>|; s|<burst-size>[0-9]*</burst-size>|<burst-size>32768</burst-size>|' /etc/icecast2/icecast.xml
systemctl disable icecast2 2>/dev/null || true   # don't use the LSB unit

echo "==> go-chromecast (sender)"
cd /tmp
curl -fsSLo gc.tar.gz \
  https://github.com/vishen/go-chromecast/releases/download/v0.3.4/go-chromecast_Linux_x86_64.tar.gz
tar xzf gc.tar.gz
install -m 0755 go-chromecast /usr/local/bin/go-chromecast
rm -f gc.tar.gz go-chromecast

echo "==> project files"
fetch helper/tv-cast-hls.service   tv-cast-hls.service
fetch helper/tv-cast-mp3.service   tv-cast-mp3.service
fetch helper/tv-cast-icecast.service tv-cast-icecast.service
fetch helper/nginx-tv-cast.conf    nginx-tv-cast.conf
fetch helper/castctl               castctl
fetch helper/tv-cast-ui.py         tv-cast-ui.py
fetch helper/tv-cast-ui.service    tv-cast-ui.service

# CAST_MODE=mp3 selects the audio-only-device path (Chromecast Audio / Nest):
# Icecast MP3 stream instead of the HLS segmenter.
CAST_MODE="${CAST_MODE:-hls}"
if [ "$CAST_MODE" = "mp3" ]; then
  sed -i "s|^STREAM_URL=.*|STREAM_URL=\"http://$HELPER_IP:8000/tv\"|; s|^STREAM_CT=.*|STREAM_CT=\"audio/mpeg\"|; s|^SEG_UNIT=.*|SEG_UNIT=\"tv-cast-mp3\"|" /root/castctl
fi

if [ -n "$HELPER_IP" ]; then
  sed -i "s|^HELPER_IP=.*|HELPER_IP=\"$HELPER_IP\"|" /root/castctl
fi
if [ -n "$CAST_DEVICE" ]; then
  sed -i "s|^DEVICE=.*|DEVICE=\"$CAST_DEVICE\"|" /root/castctl
fi

echo "==> hls dir + services"
mkdir -p /srv/tv-cast/hls
# No login: lock root, like a UI-created Proxmox CT. Access is from the host:
#   pct enter <CTID>  /  pct exec <CTID> -- <cmd>
passwd -l root >/dev/null 2>&1 || true
install -m 0644 /root/tv-cast-hls.service /etc/systemd/system/tv-cast-hls.service
install -m 0644 /root/tv-cast-mp3.service /etc/systemd/system/tv-cast-mp3.service
install -m 0644 /root/tv-cast-icecast.service /etc/systemd/system/tv-cast-icecast.service
install -m 0644 /root/nginx-tv-cast.conf /etc/nginx/sites-available/tv-cast
ln -sf ../sites-available/tv-cast /etc/nginx/sites-enabled/tv-cast
rm -f /etc/nginx/sites-enabled/default

nginx -t
systemctl reload nginx
systemctl daemon-reload
systemctl enable --now tv-cast-icecast
if [ "$CAST_MODE" = "mp3" ]; then
  systemctl disable tv-cast-hls 2>/dev/null || true
  systemctl enable --now tv-cast-mp3
else
  systemctl disable tv-cast-mp3 2>/dev/null || true
  systemctl enable --now tv-cast-hls
fi

install -m 0755 /root/castctl /usr/local/bin/castctl
install -m 0755 /root/tv-cast-ui.py /usr/local/bin/tv-cast-ui.py
install -m 0644 /root/tv-cast-ui.service /etc/systemd/system/tv-cast-ui.service
systemctl daemon-reload
systemctl enable --now tv-cast-ui

echo "==> done"
echo "    Web UI:   http://$(hostname -I | awk '{print $1}'):8081"
echo "    castctl:  start | stop | volume 0.4 | status | tv-mute on|off"
systemctl is-active tv-cast-hls nginx tv-cast-ui
