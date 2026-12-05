#!/bin/sh
# Install the webOS TV Cast runtime the way established Homebrew apps do:
# files live INSIDE the app dir, the init.d entry is a symlink into it.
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
APPID=com.github.jrocharodrigues.webostvcast
APP=/media/developer/apps/usr/palm/applications/$APPID
RUNTIME=$APP/runtime

if [ ! -f "$ROOT/go-chromecast-arm" ]; then
  echo "downloading go-chromecast-arm (release asset)..."
  curl -fsSL -o "$ROOT/go-chromecast-arm" \
    "https://github.com/jrocharodrigues/webos-tv-audio-cast/releases/download/webos-tv-native-v0.3.4/go-chromecast-arm"
  chmod +x "$ROOT/go-chromecast-arm"
fi

# the app must be installed first (its dir is where the runtime lives)
if ! ssh "root@$TV" "ls $APP/index.html >/dev/null 2>&1"; then
  echo "app not installed — run: cd ../webos-tv-app && sh install.sh $TV"
  exit 1
fi

ssh "root@$TV" "mkdir -p $RUNTIME/bin"
scp "$ROOT/webos-tv-native.py" "root@$TV:$RUNTIME/webos-tv-native.py"
ssh "root@$TV" "rm -f $RUNTIME/bin/go-chromecast"
scp "$ROOT/go-chromecast-arm" "root@$TV:$RUNTIME/bin/go-chromecast"
scp "$ROOT/70-webos-tv-native-cast" "root@$TV:$RUNTIME/70-webos-tv-native-cast"
ssh "root@$TV" "chmod 0755 $RUNTIME/bin/go-chromecast $RUNTIME/70-webos-tv-native-cast; \
  [ -f $RUNTIME/webos-tv-cast-send.json ] || printf '{\"device\": null, \"tv_name\": null, \"host_ip\": \"%s\", \"auto_start\": %s}\n' '$TV' '$([ "$AUTOSTART" = on ] && echo true || echo false)' > $RUNTIME/webos-tv-cast-send.json; \
  mkdir -p /var/lib/webosbrew/init.d; \
  ln -sf $RUNTIME/70-webos-tv-native-cast /var/lib/webosbrew/init.d/70-webos-tv-native-cast; \
  /var/lib/webosbrew/init.d/70-webos-tv-native-cast restart"
sleep 2
echo "installed. Web UI: http://$TV:8081"
echo "check log:  ssh root@$TV 'tail -20 /tmp/webos-tv-native-cast.log'"
