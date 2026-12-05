#!/bin/sh
# Build the self-contained Homebrew IPK (app + helper + ARM sender +
# init.d service + postinst) and the apps.json repo manifest.
# Usage: sh build.sh
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/.."
APPID=com.github.jrocharodrigues.webostvcast
VERSION=1.0.2
WORK="$HERE/.build"
IPK="$HERE/${APPID}_${VERSION}_all.ipk"
BIN="$ROOT/webos-tv-native/go-chromecast-arm"
[ -f "$BIN" ] || { echo "missing webos-tv-native/go-chromecast-arm"; exit 1; }

rm -rf "$WORK"
mkdir -p "$WORK/usr/palm/applications/$APPID" \
         "$WORK/home/root/webos-tv-cast/bin" \
         "$WORK/var/lib/webosbrew/init.d" \
         "$WORK/control"

cp -R "$ROOT/webos-tv-app/app/." "$WORK/usr/palm/applications/$APPID/"
cp "$ROOT/webos-tv-native/webos-tv-native.py" "$WORK/home/root/webos-tv-cast/webos-tv-native.py"
cp "$BIN" "$WORK/home/root/webos-tv-cast/bin/go-chromecast"
cp "$ROOT/webos-tv-native/70-webos-tv-native-cast" "$WORK/var/lib/webosbrew/init.d/70-webos-tv-native-cast"
chmod -R a+rX "$WORK/usr" "$WORK/home" "$WORK/var"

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

cat > "$WORK/control/postinst" <<'PEOF'
#!/bin/sh
chmod 0755 /home/root/webos-tv-cast/bin/go-chromecast 2>/dev/null
chmod 0755 /var/lib/webosbrew/init.d/70-webos-tv-native-cast 2>/dev/null
mkdir -p /home/root/webos-tv-cast
[ -f /home/root/webos-tv-cast/webos-tv-cast-send.json ] || \
  printf '{"device": null, "tv_name": null, "host_ip": null, "auto_start": false}\n' \
  > /home/root/webos-tv-cast/webos-tv-cast-send.json
/var/lib/webosbrew/init.d/70-webos-tv-native-cast
exit 0
PEOF
chmod 0755 "$WORK/control/postinst"

# proven local builders: python ustar tars + GNU ar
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
        if ti.isdir():
            ti.mode = 0o777
        else:
            ti.mode = 0o755 if os.access(path, os.X_OK) else 0o644
        data = open(path, "rb").read() if ti.isfile() else None
        tf.addfile(ti, io.BytesIO(data) if data is not None else None)
    tf.close()
    open(os.path.join(work, tarname), "wb").write(buf.getvalue())

build("control.tar.gz", [(os.path.join(work, "control", n), n)
                         for n in ("control", "postinst")])
entries = []
for root in ("usr", "home", "var"):
    for dirpath, _dirnames, filenames in os.walk(os.path.join(work, root)):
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
print("ipk built:", ipk, os.path.getsize(ipk))
PYEOF

# repo manifest
SHA=$(shasum -a 256 "$IPK" | awk '{print $1}')
cat > "$ROOT/apps.json" <<EOF
{
  "paging": { "page": 1, "count": 1, "maxPage": 1, "itemsTotal": 1 },
  "packages": [
    {
      "id": "$APPID",
      "title": "webOS TV Cast",
      "description": "Cast your TV's audio to any Chromecast device or group, by name.",
      "shortDescription": "Cast your TV's audio to any Chromecast device or group, by name. Pick a speaker at cast time, control volume and mute from the TV, and switch targets on the fly.",
      "iconUri": "https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/webos-tv-app/app/icon.png",
      "manifest": {
        "id": "$APPID",
        "version": "$VERSION",
        "type": "web",
        "title": "webOS TV Cast",
        "appDescription": "Cast your TV's audio to any Chromecast device or group, by name.",
        "iconUri": "https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/webos-tv-app/app/icon.png",
        "sourceUrl": "https://github.com/jrocharodrigues/webos-tv-audio-cast",
        "rootRequired": true,
        "ipkUrl": "https://github.com/jrocharodrigues/webos-tv-audio-cast/releases/download/webos-tv-cast-v$VERSION/${APPID}_${VERSION}_all.ipk",
        "ipkHash": { "sha256": "$SHA" }
      }
    }
  ]
}
EOF
echo "apps.json written (repo root)"
echo
echo "publish:"
echo "  gh release create webos-tv-cast-v$VERSION '$IPK' --title 'webOS TV Cast v$VERSION'"
echo "  gh release upload webos-tv-cast-v$VERSION '$IPK' --clobber"
echo "  git push origin main:gh-pages   (after pushing apps.json to main, enable Pages on the repo)"
