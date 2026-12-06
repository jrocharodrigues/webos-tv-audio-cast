#!/bin/sh
# Build the self-contained Homebrew IPK for the unified native overlay app:
#   - native overlay binary (tvcast-overlay) + appinfo.json + icons
#   - runtime files live INSIDE the app dir (usr/palm/applications/<id>/runtime)
#   - nothing ships to /home/root or /var (opkg must never touch root's home)
# Usage: sh build.sh
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/.."
APPID=com.impecabel.webostvcast
VERSION=2.0.0
SDK="${WEBOS_SDK:-$ROOT/../webos-sdk/arm-webos-linux-gnueabi_sdk-buildroot}"
TOOLCHAIN="$SDK/share/buildroot/toolchainfile.cmake"
WORK="$HERE/.build"
IPK="$HERE/${APPID}_${VERSION}_arm.ipk"
BIN="$ROOT/webos-tv-native/go-chromecast-arm"
[ -f "$BIN" ] || { echo "missing webos-tv-native/go-chromecast-arm"; exit 1; }
[ -f "$TOOLCHAIN" ] || { echo "missing webOS SDK toolchain at $TOOLCHAIN (set WEBOS_SDK)"; exit 1; }

export PATH="/opt/homebrew/bin:$PATH"
cmake -B "$ROOT/native-overlay/build" -S "$ROOT/native-overlay" -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" >/dev/null
cmake --build "$ROOT/native-overlay/build" -j4

rm -rf "$WORK"
APPDIR="$WORK/usr/palm/applications/$APPID"
RUNTIME="$APPDIR/runtime"
mkdir -p "$RUNTIME/bin" "$WORK/control"

cp "$ROOT/native-overlay/build/tvcast-overlay" "$APPDIR/tvcast-overlay"
cp "$ROOT/native-overlay/appinfo.json" "$APPDIR/appinfo.json"
cp "$ROOT/native-overlay/icon.png" "$APPDIR/icon.png"
cp "$ROOT/native-overlay/largeIcon.png" "$APPDIR/largeIcon.png"
cp "$ROOT/webos-tv-native/webos-tv-native.py" "$RUNTIME/webos-tv-native.py"
cp "$BIN" "$RUNTIME/bin/go-chromecast"
cp "$ROOT/webos-tv-native/70-webos-tv-native-cast" "$RUNTIME/70-webos-tv-native-cast"
chmod -R a+rX "$WORK/usr"
chmod 0755 "$APPDIR/tvcast-overlay" "$RUNTIME/bin/go-chromecast" "$RUNTIME/70-webos-tv-native-cast"

cat > "$WORK/control/control" <<EOF
Package: $APPID
Version: $VERSION
Section: misc
Priority: optional
Architecture: arm
Installed-Size: 64
Maintainer: N/A <nobody@example.com>
Description: webOS TV Cast - native transparent overlay to cast TV audio to Chromecast
webOS-Package-Format-Version: 2
webOS-Packager-Version: x.y.x
EOF

python3 - "$WORK" "$IPK" "$APPID" <<'PYEOF'
import io, os, sys, tarfile
work, ipk, appid = sys.argv[1], sys.argv[2], sys.argv[3]

def build(tarname, entries, fmt=tarfile.USTAR_FORMAT):
    buf = io.BytesIO()
    tf = tarfile.open(fileobj=buf, mode="w:gz", format=fmt)
    for path, arcname in entries:
        ti = tf.gettarinfo(path, arcname=arcname)
        ti.uid = 0
        ti.gid = 0
        ti.uname = ""
        ti.gname = ""
        ti.mtime = 1795560088
        if ti.isdir():
            ti.mode = 0o755
        else:
            ti.mode = 0o755 if os.access(path, os.X_OK) else 0o644
        data = open(path, "rb").read() if ti.isfile() else None
        tf.addfile(ti, io.BytesIO(data) if data is not None else None)
    tf.close()
    open(os.path.join(work, tarname), "wb").write(buf.getvalue())

build("control.tar.gz", [(os.path.join(work, "control", n), n)
                         for n in ("control",)])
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

# repo manifests (root apps.json + webosbrew-repo/apps.json)
SHA=$(shasum -a 256 "$IPK" | awk '{print $1}')
cat > "$ROOT/apps.json" <<EOF
{
  "paging": { "page": 1, "count": 1, "maxPage": 1, "itemsTotal": 1 },
  "packages": [
    {
      "id": "$APPID",
      "title": "webOS TV Cast",
      "description": "Cast your TV's audio to any Chromecast device or group, by name.",
      "shortDescription": "Cast your TV's audio to any Chromecast device or group, by name.",
      "iconUri": "https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/native-overlay/icon.png",
      "manifest": {
        "id": "$APPID",
        "version": "$VERSION",
        "type": "native",
        "title": "webOS TV Cast",
        "appDescription": "Cast your TV's audio to any Chromecast device or group, by name.",
        "iconUri": "https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/native-overlay/icon.png",
        "sourceUrl": "https://github.com/jrocharodrigues/webos-tv-audio-cast",
        "rootRequired": true,
        "ipkUrl": "https://github.com/jrocharodrigues/webos-tv-audio-cast/releases/download/webos-tv-cast-v$VERSION/${APPID}_${VERSION}_arm.ipk",
        "ipkHash": { "sha256": "$SHA" }
      }
    }
  ]
}
EOF
cp "$ROOT/apps.json" "$HERE/apps.json"
echo "apps.json + webosbrew-repo/apps.json written"
echo
echo "publish:"
echo "  gh release create webos-tv-cast-v$VERSION '$IPK' --title 'webOS TV Cast v$VERSION'"
echo "  git push origin main:gh-pages"
