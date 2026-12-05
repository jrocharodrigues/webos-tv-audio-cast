#!/bin/sh
# Build the webOS TV Cast app IPK on the Mac and install it on the TV.
# Usage: sh install.sh <TV_IP>
# Output is quiet and ends with an explicit verdict on every step.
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
# strip macOS AppleDouble metadata files; keep tar from adding them back
find "$WORK" -name '._*' -delete
export COPYFILE_DISABLE=1
# normalize permissions: world-readable files, traversable dirs
# (Mac source files are 0600 — webOS's app process must be able to read them)
chmod -R a+rX "$WORK/usr"

# control must match what webOS's parser accepts: ASCII only, no comments,
# Architecture "all" (fresh installs validate it; "arm" is rejected).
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

# build the tars in Python: exact control over ownership (1001:1001,
# like the known-good package) and modes (dirs 777, files 644).
python3 - "$WORK" <<'TAREOF'
import io, os, sys, tarfile
work = sys.argv[1]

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
print("tars built (python, 1001:1001)")
TAREOF

# Build a GNU-format ar archive (webOS's IPK parser does not accept
# the BSD ar format macOS's /usr/bin/ar produces). Pure Python, no deps.
python3 - "$IPK" "$WORK" <<'PYEOF'
import sys, os
ipk, work = sys.argv[1], sys.argv[2]
members = ["debian-binary", "control.tar.gz", "data.tar.gz"]
with open(os.path.join(work, "debian-binary"), "w") as f:
    f.write("2.0\n")

def gnu_ar_entry(name, data):
    hdr = name.ljust(16)[:16] + "1795560088".ljust(12) + "0".ljust(6) + "0".ljust(6) \
        + "100644".ljust(8) + str(len(data)).ljust(10) + "`\n"
    return hdr.encode() + data + (b"\n" if len(data) % 2 else b"")

out = b"!<arch>\n"
for m in members:
    with open(os.path.join(work, m), "rb") as f:
        out += gnu_ar_entry(m, f.read())
with open(ipk, "wb") as f:
    f.write(out)
PYEOF
echo "ipk built: $(basename "$IPK")"

# /tmp is per-app-jail on webOS — the install service cannot read files
# there. Stage in /media/developer/apps (the dev-mode area it CAN read).
ssh "root@$TV" "mkdir -p /media/developer/apps"
scp "$IPK" "root@$TV:/media/developer/apps/webostvcast.ipk"

# NOTE: never dev/remove before install — remove-then-reinstall corrupts
# webOS's appinstall state (FAILED_IPKG_INSTALL) until a reboot.
# Installing over an existing version is reliable; removal is uninstall.sh's job.
INSTALL_OUT=$(ssh "root@$TV" "luna-send -n 3 -f luna://com.webos.appInstallService/dev/install '{\"id\":\"$APPID\",\"ipkUrl\":\"/media/developer/apps/webostvcast.ipk\",\"subscribe\":true}'")
if echo "$INSTALL_OUT" | grep -q '"errorText"'; then
  echo "install: FAILED"
  echo "$INSTALL_OUT"
  exit 1
fi
echo "install: ok"

for i in 1 2 3 4 5 6 7 8 9 10; do
  if ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1"; then
    echo "files: ok"
    break
  fi
  sleep 3
done
if ! ssh "root@$TV" "ls /media/developer/apps/usr/palm/applications/$APPID/index.html >/dev/null 2>&1"; then
  echo "files: MISSING"
  echo "hint: if the app was recently removed (uninstall.sh), reboot the TV and retry —"
  echo "      webOS rejects installs that follow an app removal until a reboot."
  exit 1
fi

# launch (waits for async registration, quiet)
for i in 1 2 3 4 5 6; do
  R=$(ssh "root@$TV" "luna-send -n 1 -f luna://com.webos.service.applicationManager/launch '{\"id\":\"$APPID\"}'")
  if echo "$R" | grep -q '"returnValue":true'; then
    echo "launched: ok"
    exit 0
  fi
  sleep 3
done
echo "launched: no (app is registering — open it from the TV app list)"
