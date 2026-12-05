#!/bin/sh
# Build and install the webOS TV Cast app. Package is built locally (pure
# python — GNU ar + ustar tars, known-good ownership/mtime) and installed
# via dev/install. Usage: sh install.sh <TV_IP>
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
find "$WORK" -name '._*' -delete
export COPYFILE_DISABLE=1
chmod -R a+rX "$WORK/usr"
find "$WORK" -type d -exec chmod 777 {} \;

cat > "$WORK/control/control" <<EOF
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

python3 - "$WORK" "$IPK" <<'PYEOF'
import io, os, sys, tarfile
work, ipk = sys.argv[1], sys.argv[2]

def build(tarname, entries):
    buf = io.BytesIO()
    tf = tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.USTAR_FORMAT)
    for path, arcname in entries:
        ti = tf.gettarinfo(path, arcname=arcname)
        ti.uid = 1001
        ti.gid = 1001
        ti.uname = ""
        ti.gname = ""
        ti.mtime = 1795560088
        ti.mode = 0o777 if ti.isdir() else 0o644
        data = open(path, "rb").read() if ti.isfile() else None
        tf.addfile(ti, io.BytesIO(data) if data is not None else None)
    tf.close()
    open(os.path.join(work, tarname), "wb").write(buf.getvalue())

build("control.tar.gz", [(os.path.join(work, "control", "control"), "control")])
entries = []
for dirpath, _dirnames, filenames in os.walk(os.path.join(work, "usr")):
    entries.append((dirpath, os.path.relpath(dirpath, work)))
    for fn in filenames:
        entries.append((os.path.join(dirpath, fn),
                        os.path.relpath(os.path.join(dirpath, fn), work)))
build("data.tar.gz", entries)

open(os.path.join(work, "debian-binary"), "w").write("2.0\n")
members = ["debian-binary", "control.tar.gz", "data.tar.gz"]

def entry(name, data):
    hdr = name.ljust(16)[:16] + "1795560088".ljust(12) + "0".ljust(6) + "0".ljust(6) \
        + "100644".ljust(8) + str(len(data)).ljust(10) + "`\n"
    return hdr.encode() + data + (b"\n" if len(data) % 2 else b"")

out = b"!<arch>\n"
for m in members:
    with open(os.path.join(work, m), "rb") as f:
        out += entry(m, f.read())
open(ipk, "wb").write(out)
print("ipk built:", os.path.basename(ipk), os.path.getsize(ipk))
PYEOF

# stage where the install service can read it
ssh "root@$TV" "mkdir -p /media/developer/apps"
scp "$IPK" "root@$TV:/media/developer/apps/webostvcast.ipk"

echo "=== install:"
ssh "root@$TV" "luna-send -n 3 -f luna://com.webos.appInstallService/dev/install '{\"id\":\"$APPID\",\"ipkUrl\":\"/media/developer/apps/webostvcast.ipk\",\"subscribe\":true}'" | grep -E 'returnValue|errorText|state' || true

echo "=== files:"
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
  if ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1"; then
    echo "files: ok"
    break
  fi
  sleep 1
done
ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1" || { echo "files: MISSING"; exit 1; }

echo "=== launch:"
for i in 1 2 3 4 5 6 7 8 9 10; do
  R=$(ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.service.applicationManager/launch '{\"id\":\"$APPID\"}'")
  if echo "$R" | grep -q '"returnValue":true'; then
    echo "launched: ok"
    exit 0
  fi
  sleep 1
done
echo "launched: no (open it from the TV app list)"
