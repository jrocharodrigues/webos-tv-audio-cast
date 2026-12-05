#!/bin/sh
# Build the webOS TV Cast app IPK on the Mac and install it on the TV.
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
Description: webOS TV Cast — cast TV audio to Chromecast devices
EOF

( cd "$WORK/control" && tar czf "$WORK/control.tar.gz" control )
( cd "$WORK" && tar czf "$WORK/data.tar.gz" usr )

# Build a GNU-format ar archive (webOS's IPK parser does not accept
# the BSD ar format macOS's /usr/bin/ar produces). Pure Python, no deps.
python3 - "$IPK" "$WORK" <<'PYEOF'
import sys, os
ipk, work = sys.argv[1], sys.argv[2]
members = ["debian-binary", "control.tar.gz", "data.tar.gz"]
with open(os.path.join(work, "debian-binary"), "w") as f:
    f.write("2.0\n")

def gnu_ar_entry(name, data):
    hdr = name.ljust(16)[:16] + "0".ljust(12) + "0".ljust(6) + "0".ljust(6) \
        + "100644".ljust(8) + str(len(data)).ljust(10) + "`\n"
    return hdr.encode() + data + (b"\n" if len(data) % 2 else b"")

out = b"!<arch>\n"
for m in members:
    with open(os.path.join(work, m), "rb") as f:
        out += gnu_ar_entry(m, f.read())
with open(ipk, "wb") as f:
    f.write(out)
print("built:", ipk)
PYEOF

scp "$IPK" "root@$TV:/tmp/webostvcast.ipk"

# install with subscribe:true and print the service's own response
INSTALL_RESP=$(ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.appInstallService/dev/install '{\"id\":\"$APPID\",\"ipkUrl\":\"/tmp/webostvcast.ipk\",\"subscribe\":true}'")
echo "$INSTALL_RESP"
echo "$INSTALL_RESP" | grep -q '"returnValue"[[:space:]]*:[[:space:]]*true' || {
  echo "INSTALL FAILED — response above"; exit 1; }
sleep 2

echo "verify installed:"
ssh "root@$TV" "ls /media/cryptofs/apps/usr/palm/applications/ 2>/dev/null | grep -i webostvcast || ls /usr/palm/applications/ 2>/dev/null | grep -i webostvcast || echo 'app dir NOT FOUND'"
echo "launch:"
ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.service.applicationManager/launch '{\"id\":\"$APPID\"}'"
