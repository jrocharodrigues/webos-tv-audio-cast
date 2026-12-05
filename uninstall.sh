#!/bin/sh
# webOS TV Cast — remove EVERYTHING from the TV and stop all processes.
# Usage: sh uninstall.sh <TV_IP>
set -e

TV="${1:?usage: sh uninstall.sh <TV_IP>}"
APPID=com.github.jrocharodrigues.webostvcast
OLDAPPID=com.github.jrocharodrigues.tvcast

ssh "root@$TV" "APPID=$APPID OLDAPPID=$OLDAPPID sh -s" <<'EOF'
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
luna-send -n 1 -f luna://com.webos.appInstallService/dev/remove "{\"id\":\"$OLDAPPID\"}" 2>/dev/null || true
sleep 2

echo "== 3) remove files"
rm -rf /home/root/webos-tv-cast
rm -rf "/media/developer/apps/usr/palm/applications/$APPID" \
       "/media/developer/apps/usr/palm/applications/._$APPID" \
       "/media/developer/apps/usr/palm/applications/$OLDAPPID" \
       "/media/developer/apps/usr/palm/applications/._$OLDAPPID"
rm -f /media/developer/apps/webostvcast.ipk \
      /tmp/webos-tv-native-cast.pid /tmp/webos-tv-native-cast.log \
      /tmp/test-wav.sh /tmp/webostvcast-install.log
rm -rf /media/developer/apps/var/lib/opkg/info/com.github.jrocharodrigues.webostvcast* \
       /media/developer/apps/var/lib/opkg/info/com.github.jrocharodrigues.tvcast*
rm -f /var/lib/webosbrew/init.d/70-webos-tv-native-cast \
      /var/lib/webosbrew/init.d/70-webos-tv-audio-cast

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
echo "NOTE: if you plan to REINSTALL afterwards, reboot the TV first —"
echo "      webOS fails IPKG installs that follow an app removal until reboot."
echo
