#!/bin/sh
# webOS TV Cast — one-command install on a rooted webOS TV.
#
#   sh install.sh <TV_IP> [--auto-start]
#
# Installs BOTH pieces:
#   1. the helper service (capture → streaming WAV → Cast control, runs at boot)
#   2. the TV app (webOS TV Cast in the app list)
#
# Everything else is self-discovered: the cast device is picked on the TV
# at cast time, the TV name comes from the device itself.
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
TV=""
AUTO=""
while [ $# -gt 0 ]; do
  case "$1" in
    --auto-start) AUTO="--auto-start"; shift ;;
    --*) echo "unknown option $1"; exit 1 ;;
    *) [ -z "$TV" ] && TV="$1" || { echo "extra argument $1"; exit 1; }; shift ;;
  esac
done
[ -n "$TV" ] || { echo "usage: sh install.sh <TV_IP> [--auto-start]"; exit 1; }

echo "==> [1/2] TV app (native overlay — the runtime installs into its directory)"
sh "$HERE/native-overlay/install.sh" "$TV"

echo "==> [2/2] helper service (webos-tv-native)"
sh "$HERE/webos-tv-native/install.sh" "$TV" $AUTO

echo
echo "done."
echo "  web UI:  http://$TV:8081"
echo "  app:     webOS TV Cast (TV app list — press Cast, pick a target)"
echo "  log:     ssh root@$TV 'tail -20 /tmp/webos-tv-native-cast.log'"
