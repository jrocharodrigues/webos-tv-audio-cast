#!/bin/sh
# Run INSIDE the helper LXC: sh /root/setup-helper.sh
# Installs ffmpeg + nginx + go-chromecast and the tv-cast-hls service.
set -e

echo "==> packages"
apt-get update -qq
apt-get install -y -qq ffmpeg nginx curl ca-certificates python3

echo "==> go-chromecast (sender)"
cd /tmp
curl -fsSLo gc.tar.gz \
  https://github.com/vishen/go-chromecast/releases/download/v0.3.4/go-chromecast_Linux_x86_64.tar.gz
tar xzf gc.tar.gz
install -m 0755 go-chromecast /usr/local/bin/go-chromecast
rm -f gc.tar.gz go-chromecast

echo "==> hls dir + services"
mkdir -p /srv/tv-cast/hls
install -m 0644 /root/tv-cast-hls.service /etc/systemd/system/tv-cast-hls.service
install -m 0644 /root/nginx-tv-cast.conf /etc/nginx/sites-available/tv-cast
ln -sf ../sites-available/tv-cast /etc/nginx/sites-enabled/tv-cast
rm -f /etc/nginx/sites-enabled/default

nginx -t
systemctl reload nginx
systemctl daemon-reload
systemctl enable --now tv-cast-hls

install -m 0755 /root/castctl /usr/local/bin/castctl

echo "==> web UI (port 8081)"
install -m 0755 /root/tv-cast-ui.py /usr/local/bin/tv-cast-ui.py
install -m 0644 /root/tv-cast-ui.service /etc/systemd/system/tv-cast-ui.service
systemctl daemon-reload
systemctl enable --now tv-cast-ui

echo "==> done. Edit /usr/local/bin/castctl (HELPER_IP, DEVICE), then: castctl start"
echo "    Web UI: http://<helper-ip>:8081"
systemctl is-active tv-cast-hls nginx tv-cast-ui
