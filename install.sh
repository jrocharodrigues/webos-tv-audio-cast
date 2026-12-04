#!/usr/bin/env bash
# webos-tv-audio-cast — one-command installer (Proxmox host)
# Creates the helper LXC and configures everything inside it.
# No prompts: sensible defaults for everything. Customize via environment
# variables only if you want to change a default.
#
# Usage (on the Proxmox host, as root):
#   bash -c "$(curl -fsSL https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/install.sh)"
#
# Optional overrides:
#   CTID=2000                 container ID (default: next free on the cluster)
#   STORAGE=zfs-pool          storage for the disk (default: local-lvm, else first rootdir storage)
#   TEMPLATE=debian-...       pin a template (default: newest debian-12-standard your mirror offers)
#   BRIDGE=vmbr1              network bridge (default: vmbr0)
#   STATIC_IP=192.168.1.50/24 static IP/CIDR (default: DHCP)
#   GATEWAY=192.168.1.1       required when STATIC_IP is set
#   CAST_DEVICE="Boom Box"    Chromecast name (default: "Chromecast Audio")
#   CAST_ADDR=192.168.1.134   fallback IP when mDNS discovery can't see it
#   CAST_MODE=mp3|hls         audio-only vs video Cast device (default: mp3)
#   TV_NAME="OLED42C34LA"     metadata shown on the device (default: "LG TV")
#   MEMORY=1024 CORES=2       container resources (defaults: 512 MB / 1 core)

set -eE -o pipefail

CTID="${CTID:-}"
STORAGE="${STORAGE:-}"
TEMPLATE="${TEMPLATE:-}"
BRIDGE="${BRIDGE:-vmbr0}"
MEMORY="${MEMORY:-512}"
CORES="${CORES:-1}"
STATIC_IP="${STATIC_IP:-}"
GATEWAY="${GATEWAY:-}"
CAST_DEVICE="${CAST_DEVICE:-Chromecast Audio}"
CAST_ADDR="${CAST_ADDR:-}"
CAST_MODE="${CAST_MODE:-mp3}"
TV_NAME="${TV_NAME:-LG TV}"
RAW="https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main"

RD=$(printf '\033[01;31m'); GN=$(printf '\033[1;32m'); YW=$(printf '\033[1;33m'); CL=$(printf '\033[0m')
msg() { echo -e "${GN}[info]${CL} $*"; }
warn() { echo -e "${YW}[warn]${CL} $*"; }
fail() { echo -e "${RD}[error]${CL} $*" >&2; exit 1; }

cat <<'BANNER'

  _    _      _                 _          ___   ___                _
 | |  | |    | |               | |        / _ \ / _ \              | |
 | |  | | ___| |__   ___  ___  | |_ __ _ / /_\ / /_\ \__ _ ___  ___| |_
 | |/\| |/ _ \ '_ \ / _ \/ __| | __/ _\` |  _  |  _  / _\` / __|/ _ \ __|
 \  /\  /  __/ |_) | (_) \__ \ | || (_| | | | | | | | (_| \__ \  __/ |_
  \/  \/ \___|_.__/ \___/|___/  \__\__,_\_| |_\_| |_/\__,_|___/\___|\__|

        webOS TV  ->  Chromecast Audio   |   one-command installer
BANNER

[ "$(id -u)" -eq 0 ] || fail "run as root"
command -v pct >/dev/null 2>&1 || fail "pct not found — run this on a Proxmox host"

# --- CTID: next free on the cluster (pvesh), like the community-scripts --------
if [ -z "$CTID" ]; then
  NEXTID=$(pvesh get /cluster/nextid 2>/dev/null | tr -dc '0-9')
  if [ -n "$NEXTID" ]; then
    CTID=$NEXTID
  else
    # fallback if pvesh is unavailable: highest existing CTID + 1
    HIGH=$(ls /etc/pve/lxc/*.conf 2>/dev/null | sed -n 's|.*/\([0-9][0-9]*\)\.conf|\1|p' | sort -n | tail -1)
    CTID=$(( ${HIGH:-99} + 1 ))
    while [ -f "/etc/pve/lxc/$CTID.conf" ]; do CTID=$((CTID + 1)); done
  fi
fi
[ -f "/etc/pve/lxc/$CTID.conf" ] && fail "CT $CTID already exists — remove it or set CTID="

# --- Storage: local-lvm when present, else the first rootdir storage ------------
if [ -z "$STORAGE" ]; then
  STORAGES=$(pvesm status -content rootdir 2>/dev/null | awk 'NR>1 {print $1}' | tr '\n' ' ')
  STORAGE=local
  echo " $STORAGES" | grep -qw "local-lvm" && STORAGE=local-lvm
  [ -n "$STORAGES" ] || warn "no rootdir storage found via pvesm — defaulting to 'local'"
fi

if [ -n "$STATIC_IP" ] && [ -z "$GATEWAY" ]; then
  fail "STATIC_IP set but GATEWAY missing (needed for the container's network config)"
fi

# --- Template: newest debian-12-standard unless TEMPLATE is pinned ---------------
TMPL_AVAIL="$(pveam available 2>/dev/null || true)"
if [ -z "$TEMPLATE" ]; then
  TEMPLATE=$(echo "$TMPL_AVAIL" | awk '{print $2}' | grep '^debian-12-standard_.*_amd64\.tar\.zst$' | sort -V | tail -1)
  [ -n "$TEMPLATE" ] || fail "no debian-12-standard template offered by your mirror — run 'pveam available' and set TEMPLATE="
else
  if ! echo "$TMPL_AVAIL" | grep -q "$TEMPLATE"; then
    fail "template '$TEMPLATE' is not offered by your mirror. 'pveam available' shows:$(echo "$TMPL_AVAIL" | grep -i debian | sed 's/^/\n  /')"
  fi
fi

if ! pveam list local 2>/dev/null | grep -q "$TEMPLATE"; then
  msg "Template $TEMPLATE missing — downloading (this can take a minute)..."
  pveam update >/dev/null
  pveam download local "$TEMPLATE" || fail "template download failed — check 'pveam list local' / storage, or set TEMPLATE="
fi

msg "Settings:"
echo "  CTID        = $CTID"
echo "  Storage     = $STORAGE"
echo "  Template    = $TEMPLATE"
echo "  Bridge      = $BRIDGE"
echo "  Memory/Core = ${MEMORY}MB / $CORES"
echo "  Network     = ${STATIC_IP:-dhcp}"
echo "  Cast device = $CAST_DEVICE"
echo "  Cast mode   = $CAST_MODE"
echo "  TV name     = $TV_NAME"
echo

# --- Create + start the container -----------------------------------------------
NET="name=eth0,bridge=$BRIDGE,ip=dhcp"
[ -n "$STATIC_IP" ] && NET="name=eth0,bridge=$BRIDGE,ip=$STATIC_IP,gw=$GATEWAY"
NS=$(grep -m1 '^nameserver' /etc/resolv.conf 2>/dev/null | awk '{print $2}')
msg "Creating CT $CTID (webos-tv-cast)..."
pct create "$CTID" "local:vztmpl/$TEMPLATE" \
  --hostname webos-tv-cast \
  --memory "$MEMORY" --cores "$CORES" --swap 512 \
  --rootfs "$STORAGE":4 \
  --net0 "$NET" \
  ${NS:+--nameserver "$NS"} \
  --onboot 1 --unprivileged 1
pct start "$CTID"

# --- Wait for network inside the container --------------------------------------
msg "Waiting for network in CT $CTID..."
UP=0
i=0
while [ "$i" -lt 45 ]; do
  if pct exec "$CTID" -- sh -c 'hostname -I 2>/dev/null | grep -q "[0-9]"' 2>/dev/null; then UP=1; break; fi
  i=$((i + 1)); sleep 2
done
[ "$UP" -eq 1 ] || fail "CT $CTID never got an address — check bridge/DHCP"

if [ -n "$STATIC_IP" ]; then
  HELPER_IP="${STATIC_IP%%/*}"
else
  HELPER_IP=$(pct exec "$CTID" -- hostname -I | awk '{print $1}')
fi
msg "Helper IP: $HELPER_IP"

# --- Configure inside (setup script fetched on the host, pushed into the CT) -----
msg "Installing ffmpeg/nginx/go-chromecast + services inside the CT..."
curl -fsSL "$RAW/helper/setup-helper.sh" -o /tmp/tv-cast-setup-helper.sh
pct push "$CTID" /tmp/tv-cast-setup-helper.sh /root/setup-helper.sh
pct exec "$CTID" -- env HELPER_IP="$HELPER_IP" CAST_DEVICE="$CAST_DEVICE" CAST_ADDR="$CAST_ADDR" CAST_MODE="$CAST_MODE" TV_NAME="$TV_NAME" bash /root/setup-helper.sh

cat <<DONE

${GN}✔ Done.${CL}
  Web UI:     http://$HELPER_IP:8081          (Cast / Stop / volume / TV-mute)
  Stream URL: http://$HELPER_IP:8080/tv.m3u8
  Control:    pct exec $CTID -- castctl start | stop | volume 0.4 | status
  Segments:   pct exec $CTID -- ls -la /srv/tv-cast/hls
  Logs:       pct exec $CTID -- journalctl -u tv-cast-hls -n 20

TV side (separate step — see README "Install the TV daemon"):
  set HOST=$HELPER_IP in tv/70-tv-audio-cast, then:
  scp tv/70-tv-audio-cast root@<TV_IP>:/var/lib/webosbrew/init.d/70-tv-audio-cast
DONE
