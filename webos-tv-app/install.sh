#!/bin/sh
# Build the TV Audio Cast webOS app IPK on the Mac and install it on the TV.
# Usage: sh install.sh <TV_IP>
set -e

TV="${1:?usage: sh install.sh <TV_IP>}"
APPID=com.github.jrocharodrigues.webostvcast
VERSION=1.0.0
ROOT="$(cd "$(dirname "$0")" && pwd)"
WORK="$ROOT/.build"
IPK="$ROOT/${APPID}_${VERSION}_arm.ipk"

rm -rf "$WORK"
mkdir -p "$WORK/usr/palm/applications/$APPID" "$WORK/control"
cp -R "$ROOT/app/." "$WORK/usr/palm/applications/$APPID/"

cat > "$WORK/control/control" <<EOF
Package: $APPID
Version: $VERSION
Section: misc
Priority: optional
Architecture: arm
Maintainer: jrocharodrigues <jrocharodrigues@users.noreply.github.com>
Description: TV audio cast controller (webos-tv-audio-cast)
EOF

( cd "$WORK/control" && tar czf "$WORK/control.tar.gz" control )
( cd "$WORK" && tar czf "$WORK/data.tar.gz" usr )
echo "2.0" > "$WORK/debian-binary"
rm -f "$IPK"
( cd "$WORK" && ar -r "$IPK" debian-binary control.tar.gz data.tar.gz )
echo "built: $IPK"

scp "$IPK" "root@$TV:/tmp/tvcast.ipk"
ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.appInstallService/dev/install '{\"id\":\"$APPID\",\"ipkUrl\":\"/tmp/tvcast.ipk\",\"subscribe\":false}'"
echo "installed on $TV — launch from the app list (TV Audio Cast), or:"
echo "  ssh root@$TV 'luna-send -n 1 -f luna://com.webos.service.applicationManager/launch \"{\\\"id\\\":\\\"$APPID\\\"}\"'"
