#!/bin/sh
# webOS TV Cast — remove EVERYTHING from the TV and stop all processes.
# Usage: sh uninstall.sh <TV_IP>
set -e

TV="${1:?usage: sh uninstall.sh <TV_IP> [--reboot]}"
REBOOT=0
[ "${2:-}" = "--reboot" ] && REBOOT=1
APPID=com.impecabel.webostvcast
APPID2=com.github.jrocharodrigues.webostvcast
OLDAPPID=com.github.jrocharodrigues.tvcast

ssh "root@$TV" "APPID=$APPID APPID2=$APPID2 OLDAPPID=$OLDAPPID sh -s" <<'EOF'
echo "== 1) stop every helper instance + captures (self-safe /proc scan)"
for d in /proc/[0-9]*; do
  [ -r "$d/cmdline" ] || continue
  c=$(tr '\0' ' ' < "$d/cmdline" 2>/dev/null)
  case "$c" in
    *python3*webos-tv-native.p[y]*) kill "${d#/proc/}" 2>/dev/null && echo "killed ${d#/proc/}" ;;
  esac
done
killall arecord 2>/dev/null || true
sleep 2

echo "== 2) remove the app(s)"
luna-send -n 1 -f luna://com.webos.appInstallService/dev/remove "{\"id\":\"$APPID\"}" 2>/dev/null || true
luna-send -n 1 -f luna://com.webos.appInstallService/dev/remove "{\"id\":\"$APPID2\"}" 2>/dev/null || true
luna-send -n 1 -f luna://com.webos.appInstallService/dev/remove "{\"id\":\"$OLDAPPID\"}" 2>/dev/null || true
sleep 2

echo "== 3) remove files"
rm -rf /home/root/webos-tv-cast   # legacy manual-install layout (pre-runtime)
rm -rf "/media/developer/apps/usr/palm/applications/$APPID" \
       "/media/developer/apps/usr/palm/applications/._$APPID" \
       "/media/developer/apps/usr/palm/applications/$APPID2" \
       "/media/developer/apps/usr/palm/applications/._$APPID2" \
       "/media/developer/apps/usr/palm/applications/$OLDAPPID" \
       "/media/developer/apps/usr/palm/applications/._$OLDAPPID"
rm -f /media/developer/apps/webostvcast.ipk \
      /tmp/webos-tv-native-cast.pid /tmp/webos-tv-native-cast.log \
      /tmp/test-wav.sh /tmp/webostvcast-install.log /tmp/webos-tv-native-ring.bin
rm -rf /media/developer/apps/var/lib/opkg/info/com.impecabel.webostvcast* \
       /media/developer/apps/var/lib/opkg/info/com.github.jrocharodrigues.webostvcast* \
       /media/developer/apps/var/lib/opkg/info/com.github.jrocharodrigues.tvcast*
# strip the opkg status blocks too — dev/remove leaves them behind, and a
# leftover block poisons every future install under that id
for PKG in com.impecabel.webostvcast com.github.jrocharodrigues.webostvcast com.github.jrocharodrigues.webostvcast2 com.github.jrocharodrigues.tvcast; do
  if grep -q "^Package: $PKG\$" /media/developer/apps/var/lib/opkg/status 2>/dev/null; then
    awk -v p="$PKG" 'BEGIN{s=0} $0=="Package: "p{s=1} !s{print} s&&/^$/{s=0}' \
      /media/developer/apps/var/lib/opkg/status > /tmp/opkg-status.new
    cat /tmp/opkg-status.new > /media/developer/apps/var/lib/opkg/status
    echo "opkg status block removed: $PKG"
  fi
done
rm -f /var/lib/webosbrew/init.d/70-webos-tv-native-cast \
      /var/lib/webosbrew/init.d/70-webos-tv-audio-cast \
      /var/lib/webosbrew/70-webos-tv-native-cast.disabled \
      /var/lib/webosbrew/startup.d/70-webos-tv-native-cast

echo "== 4) verification"
echo "--- remaining processes:"
found=0
for d in /proc/[0-9]*; do
  [ -r "$d/cmdline" ] || continue
  c=$(tr '\0' ' ' < "$d/cmdline" 2>/dev/null)
  case "$c" in
    *webos-tv-native.p[y]*|*arecord*) echo "  $d: $c"; found=1 ;;
  esac
done
[ "$found" = 0 ] && echo "  none"
echo "--- remaining files:"
find /home/root /media/developer/apps /var/lib/webosbrew -maxdepth 6 \
  \( -iname "*webostvcast*" -o -iname "*webos-tv-cast*" -o -iname "*webos-tv-native*" \) 2>/dev/null || true
echo "--- port 8081:"
netstat -tln 2>/dev/null | grep 8081 || echo "  free"
echo "CLEAN"
echo
echo "note: the launcher tile clears on the next reboot (webOS caches it)."
if [ "$REBOOT" = 1 ]; then
  echo "rebooting the TV now..."
  ssh "root@$TV" "reboot"
fi
