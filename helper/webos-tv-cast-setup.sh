#!/bin/sh
# Run INSIDE the helper LXC (installed by install.sh, or manually):
#   env CAST_MODE=mp3 HELPER_IP=192.168.1.113 CAST_DEVICE="Boom Box" \
#       [CAST_ADDR=192.168.1.134] [TV_NAME="OLED42C34LA"] bash webos-tv-cast-setup.sh
#
# Architecture:
#   TV (arecord|nc) -> ffmpeg (s16le -> mp3, growing file)
#        -> webos-tv-cast-stream.py (chunked endless HTTP, :8082)
#        -> webos-tv-cast-send.py (go-chromecast: load, stop, volume, mute, status)
#        -> Cast device. Web UI on :8081.
#
# CAST_MODE=mp3  (default) audio-only Cast devices: Chromecast Audio / Nest
# CAST_MODE=hls  video Cast devices: Chromecast with Google TV etc.
# Idempotent: safe to re-run.
set -e

BASE_URL="${BASE_URL:-https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main}"
HELPER_IP="${HELPER_IP:-}"
CAST_DEVICE="${CAST_DEVICE:-Chromecast Audio}"
CAST_ADDR="${CAST_ADDR:-}"
CAST_MODE="${CAST_MODE:-wav}"
TV_NAME="${TV_NAME:-LG TV}"

fetch() { # fetch <repo-relative path> <dest>
  echo "fetching $1"
  curl -fsSL "$BASE_URL/$1" -o "/root/$2"
}

echo "==> packages"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq ffmpeg nginx curl ca-certificates python3

echo "==> go-chromecast (reliable status readout for the UI/CLI)"
cd /tmp
curl -fsSLo gc.tar.gz \
  https://github.com/vishen/go-chromecast/releases/download/v0.3.4/go-chromecast_Linux_x86_64.tar.gz
tar xzf gc.tar.gz
install -m 0755 go-chromecast /usr/local/bin/go-chromecast
ln -sf /usr/local/bin/go-chromecast /usr/bin/go-chromecast
rm -f gc.tar.gz go-chromecast

echo "==> project files"
fetch helper/webos-tv-cast-hls.service   webos-tv-cast-hls.service
fetch helper/webos-tv-cast-mp3.service   webos-tv-cast-mp3.service
fetch helper/webos-tv-cast-wav.service   webos-tv-cast-wav.service
fetch helper/webos-tv-cast-stream.service     webos-tv-cast-stream.service
fetch helper/webos-tv-cast-nginx.conf    webos-tv-cast-nginx.conf
fetch helper/webos-tv-castctl               webos-tv-castctl
fetch helper/webos-tv-cast-send.py            webos-tv-cast-send.py
fetch helper/webos-tv-cast-stream.py          webos-tv-cast-stream.py
fetch helper/webos-tv-cast-ui.py         webos-tv-cast-ui.py
fetch helper/webos-tv-cast-ui.service    webos-tv-cast-ui.service

echo "==> sender config"
case "$CAST_MODE" in
  hls)
    URL="http://$HELPER_IP:8080/tv.m3u8"; CT="application/x-mpegURL"; SEG="webos-tv-cast-hls" ;;
  wav)
    URL="http://$HELPER_IP:8082/live.wav"; CT="audio/wav"; SEG="webos-tv-cast-wav" ;;
  *)
    CAST_MODE=mp3
    URL="http://$HELPER_IP:8082/live.mp3"; CT="audio/mpeg"; SEG="webos-tv-cast-mp3" ;;
esac
printf '{"device": "%s", "host": %s, "url": "%s", "ctype": "%s", "tv_name": "%s"}\n' \
  "$CAST_DEVICE" "$( [ -n "$CAST_ADDR" ] && printf '"%s"' "$CAST_ADDR" || printf 'null' )" "$URL" "$CT" "$TV_NAME" \
  > /etc/webos-tv-cast-send.json
sed -i "s|^SEG_UNIT=.*|SEG_UNIT=\"$SEG\"|" /root/webos-tv-castctl

# cast targets (name=host pairs, comma separated; groups get their leader IP)
CAST_TARGETS="${CAST_TARGETS:-}"
[ -z "$CAST_TARGETS" ] && CAST_TARGETS="$CAST_DEVICE=${CAST_ADDR:-}"
printf '{"targets": [' > /etc/webos-tv-cast-targets.json
FIRST=1
OLDIFS=$IFS; IFS=','
for t in $CAST_TARGETS; do
  name="${t%%=*}"; host="${t#*=}"
  [ -n "$host" ] || continue
  [ "$FIRST" -eq 1 ] || printf ',' >> /etc/webos-tv-cast-targets.json
  printf '{"name": "%s", "host": "%s"}' "$name" "$host" >> /etc/webos-tv-cast-targets.json
  FIRST=0
done
IFS=$OLDIFS
printf ']}\n' >> /etc/webos-tv-cast-targets.json

echo "==> install everything (units + binaries first, THEN enable services)"
mkdir -p /srv/webos-tv-cast/hls
# Root access: set ROOT_PASSWORD to allow 'pct enter' login; default is
# locked (host access via pct exec only, like a UI-created CT).
if [ -n "$ROOT_PASSWORD" ]; then
  echo "root:$ROOT_PASSWORD" | chpasswd
else
  passwd -l root >/dev/null 2>&1 || true
fi

# Console autologin: Proxmox UI -> Shell opens a root shell, no login prompt.
# (Same drop-in Proxmox itself uses: clear ExecStart, autologin on tty%I.)
rm -f /etc/systemd/system/console-getty.service
mkdir -p /etc/systemd/system/container-getty@1.service.d
cat > /etc/systemd/system/container-getty@1.service.d/override.conf <<'UNIT'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root --noclear --keep-baud tty%I 115200,38400,9600 $TERM
UNIT
systemctl disable console-getty.service 2>/dev/null || true
systemctl daemon-reload
systemctl restart container-getty@1.service container-getty@2.service 2>/dev/null || true
systemctl disable icecast2 2>/dev/null || true   # legacy leftovers

# systemd units
install -m 0644 /root/webos-tv-cast-hls.service /etc/systemd/system/webos-tv-cast-hls.service
install -m 0644 /root/webos-tv-cast-mp3.service /etc/systemd/system/webos-tv-cast-mp3.service
install -m 0644 /root/webos-tv-cast-wav.service /etc/systemd/system/webos-tv-cast-wav.service
install -m 0644 /root/webos-tv-cast-stream.service /etc/systemd/system/webos-tv-cast-stream.service
install -m 0644 /root/webos-tv-cast-ui.service /etc/systemd/system/webos-tv-cast-ui.service

# binaries / scripts
install -m 0755 /root/webos-tv-castctl /usr/local/bin/webos-tv-castctl
install -m 0755 /root/webos-tv-cast-send.py /usr/local/bin/webos-tv-cast-send.py
install -m 0755 /root/webos-tv-cast-stream.py /usr/local/bin/webos-tv-cast-stream.py
install -m 0755 /root/webos-tv-cast-ui.py /usr/local/bin/webos-tv-cast-ui.py
# 'pct exec' PATH may not include /usr/local/bin — /usr/bin always resolves
ln -sf /usr/local/bin/webos-tv-castctl /usr/bin/webos-tv-castctl

# nginx (only used by the HLS mode, harmless otherwise)
install -m 0644 /root/webos-tv-cast-nginx.conf /etc/nginx/sites-available/webos-tv-cast
ln -sf ../sites-available/webos-tv-cast /etc/nginx/sites-enabled/webos-tv-cast
rm -f /etc/nginx/sites-enabled/default
nginx -t
systemctl reload nginx

systemctl daemon-reload

echo "==> enable services"
case "$CAST_MODE" in
  hls)
    systemctl disable --now webos-tv-cast-mp3 webos-tv-cast-wav webos-tv-cast-stream 2>/dev/null || true
    systemctl enable --now webos-tv-cast-hls ;;
  wav)
    systemctl disable --now webos-tv-cast-hls webos-tv-cast-mp3 2>/dev/null || true
    systemctl enable --now webos-tv-cast-stream webos-tv-cast-wav ;;
  *)
    systemctl disable --now webos-tv-cast-hls webos-tv-cast-wav 2>/dev/null || true
    systemctl enable --now webos-tv-cast-stream webos-tv-cast-mp3 ;;
esac
systemctl enable --now webos-tv-cast-ui

echo "==> done"
echo "    Web UI:    http://$(hostname -I | awk '{print $1}'):8081"
echo "    Stream:    $URL"
echo "    webos-tv-castctl:   start | stop | status | volume 0.4 | mute on|off"
[ -x /usr/local/bin/webos-tv-castctl ] || { echo "ERROR: webos-tv-castctl missing after install"; exit 1; }
systemctl is-active webos-tv-cast-stream "$SEG" webos-tv-cast-ui nginx || true
