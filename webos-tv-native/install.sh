#!/bin/sh
# Build and install the Go daemon runtime inside the installed app directory.
# Usage: sh install.sh <TV_IP>
set -e

TV=""
while [ $# -gt 0 ]; do
  case "$1" in
    --auto-start) shift ;;
    --*) echo "unknown option $1"; exit 1 ;;
    *) [ -z "$TV" ] && TV="$1" || { echo "extra argument $1"; exit 1; }; shift ;;
  esac
done
[ -n "$TV" ] || { echo "usage: sh install.sh <TV_IP>"; exit 1; }
ROOT="$(cd "$(dirname "$0")" && pwd)"
APPID=com.impecabel.webostvcast
APP=/media/developer/apps/usr/palm/applications/$APPID
RUNTIME=$APP/runtime

echo "building webos-tvcast-daemon (linux/arm7)..."
(cd "$ROOT" && GOOS=linux GOARCH=arm GOARM=7 CGO_ENABLED=0 go build -ldflags="-s -w" -o "$ROOT/webos-tvcast-daemon" .)

if ! ssh "root@$TV" "ls $APP/appinfo.json >/dev/null 2>&1"; then
  echo "app not installed — run: cd ../native-overlay && sh install.sh $TV"
  exit 1
fi

ssh "root@$TV" "mkdir -p $RUNTIME/bin; rm -f $RUNTIME/bin/webos-tvcast-daemon $RUNTIME/bin/tvcast-daemon $RUNTIME/bin/go-chromecast $RUNTIME/webos-tv-native.py"
scp "$ROOT/webos-tvcast-daemon" "root@$TV:$RUNTIME/bin/webos-tvcast-daemon"
scp "$ROOT/70-webos-tv-native-cast" "root@$TV:$RUNTIME/70-webos-tv-native-cast"
ssh "root@$TV" "chmod 0755 $RUNTIME/bin/webos-tvcast-daemon $RUNTIME/70-webos-tv-native-cast; \
  [ -f $RUNTIME/webos-tv-cast-send.json ] || printf '{\"device\": null, \"tv_name\": null, \"host_ip\": \"%s\"}\n' '$TV' > $RUNTIME/webos-tv-cast-send.json"
echo "installed. Helper starts on demand when you open webOS TV Cast."
