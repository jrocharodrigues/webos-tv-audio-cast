#!/bin/sh
# Build and install the webOS TV Cast app — package built ON the TV
# with the TV's own tools (busybox tar + python ar), so the parser
# always accepts it. Usage: sh install.sh <TV_IP>
set -e

TV="${1:?usage: sh install.sh <TV_IP>}"
APPID=com.github.jrocharodrigues.webostvcast2
VERSION=1.0.0
ROOT="$(cd "$(dirname "$0")" && pwd)"

# stage the app files on the TV
ssh "root@$TV" "rm -rf /tmp/pkg /media/developer/apps/webostvcast.ipk; mkdir -p /tmp/pkg/usr/palm/applications/$APPID /tmp/pkg/control"
scp -r "$ROOT/app/." "root@$TV:/tmp/pkg/usr/palm/applications/$APPID/"
# scp preserves the Mac's 0600 modes — WAM must be able to read the app files
ssh "root@$TV" "chmod -R a+rX /tmp/pkg/usr"
scp "$ROOT/mkar.py" "root@$TV:/tmp/pkg/mkar.py"

# control file (ASCII, known-good fields)
cat <<EOF | ssh "root@$TV" "cat > /tmp/pkg/control/control"
Package: $APPID
Version: $VERSION
Section: misc
Priority: optional
Architecture: all
Installed-Size: 64
Maintainer: N/A <nobody@example.com>
Description: webOS TV Cast - cast TV audio to Chromecast devices
webOS-Package-Format-Version: 2
webOS-Packager-Version: x.y.x
EOF

echo "=== build on the TV:"
ssh "root@$TV" "cd /tmp/pkg/control && tar czf /tmp/pkg/control.tar.gz control && cd /tmp/pkg && tar czf /tmp/pkg/data.tar.gz usr && /usr/bin/python3 /tmp/pkg/mkar.py && cp /tmp/pkg/webostvcast.ipk /media/developer/apps/webostvcast.ipk && ls -la /media/developer/apps/webostvcast.ipk"

echo "=== install:"
ssh "root@$TV" "luna-send -n 3 -f luna://com.webos.appInstallService/dev/install '{\"id\":\"$APPID\",\"ipkUrl\":\"/media/developer/apps/webostvcast.ipk\",\"subscribe\":true}'" | grep -E 'returnValue|errorText|state' || true

echo "=== files:"
for i in 1 2 3 4 5 6 7 8 9 10; do
  if ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1"; then
    echo "files: ok"
    break
  fi
  sleep 3
done
ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1" || { echo "files: MISSING"; exit 1; }

echo "=== launch:"
for i in 1 2 3 4 5 6; do
  R=$(ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.service.applicationManager/launch '{\"id\":\"$APPID\"}'")
  if echo "$R" | grep -q '"returnValue":true'; then
    echo "launched: ok"
    exit 0
  fi
  sleep 3
done
echo "launched: no (open it from the TV app list)"
