#!/usr/bin/env bash
# webos-tv-audio-cast — one-command installer (Proxmox host)
# Creates the helper LXC and configures everything inside it.
#
# On a terminal it asks: "Use default settings?" (community-scripts style).
#   Yes  -> everything uses defaults / your env vars, no more questions.
#   No   -> it asks for each setting (pre-filled with defaults).
# Without a TTY it never prompts — env vars customize, defaults fill the rest.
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
BRIDGE="${BRIDGE:-}"
MEMORY="${MEMORY:-512}"
CORES="${CORES:-1}"
STATIC_IP="${STATIC_IP:-}"
GATEWAY="${GATEWAY:-}"
CAST_DEVICE="${CAST_DEVICE:-}"
CAST_ADDR="${CAST_ADDR:-}"
CAST_MODE="${CAST_MODE:-}"
TV_NAME="${TV_NAME:-}"
CAST_TARGETS="${CAST_TARGETS:-}"
ROOT_PASSWORD="${ROOT_PASSWORD:-}"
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

# --- Interactive helpers (whiptail; skipped when not on a TTY) -------------------
INTERACTIVE=0
[ -t 0 ] && [ -t 1 ] && command -v whiptail >/dev/null 2>&1 && INTERACTIVE=1
BT="webOS TV -> Chromecast Audio installer"

wmenu() { # title text default tag item [tag item ...]
  local title="$1" text="$2" default="$3"; shift 3
  if [ "$INTERACTIVE" -eq 1 ]; then
    whiptail --backtitle "$BT" --title "$title" --menu "$text" 16 78 6 --default-item "$default" "$@" 3>&1 1>&2 2>&3 || exit 0
  else
    printf '%s\n' "$default"
  fi
}
wradio() { # title text default tag item [tag item ...]
  local title="$1" text="$2" default="$3"; shift 3
  if [ "$INTERACTIVE" -eq 1 ]; then
    local args=() tag item
    while [ $# -gt 0 ]; do
      tag="$1"; item="$2"; shift 2
      if [ "$tag" = "$default" ]; then args+=("$tag" "$item" "ON"); else args+=("$tag" "$item" "OFF"); fi
    done
    whiptail --backtitle "$BT" --title "$title" --radiolist "$text" 16 78 4 "${args[@]}" 3>&1 1>&2 2>&3 || exit 0
  else
    printf '%s\n' "$default"
  fi
}
winput() { # title text default
  local title="$1" text="$2" default="$3"
  if [ "$INTERACTIVE" -eq 1 ]; then
    whiptail --backtitle "$BT" --title "$title" --inputbox "$text" 10 78 "$default" 3>&1 1>&2 2>&3 || exit 0
  else
    printf '%s\n' "$default"
  fi
}

# --- Defaults ----------------------------------------------------------------------
if [ -z "$CTID" ]; then
  DEFAULT_CTID=$(pvesh get /cluster/nextid 2>/dev/null | tr -dc '0-9')
  if [ -z "$DEFAULT_CTID" ]; then
    HIGH=$(ls /etc/pve/lxc/*.conf 2>/dev/null | sed -n 's|.*/\([0-9][0-9]*\)\.conf|\1|p' | sort -n | tail -1)
    DEFAULT_CTID=$(( ${HIGH:-99} + 1 ))
    while [ -f "/etc/pve/lxc/$DEFAULT_CTID.conf" ]; do DEFAULT_CTID=$((DEFAULT_CTID + 1)); done
  fi
fi
STORAGES=$(pvesm status -content rootdir 2>/dev/null | awk 'NR>1 {print $1}' | tr '\n' ' ')
[ -n "$STORAGES" ] || STORAGES="local"
DEFAULT_STORAGE=local
echo " $STORAGES" | grep -qw "local-lvm" && DEFAULT_STORAGE=local-lvm
GUESS_IP="$(hostname -I 2>/dev/null | awk '{print $1}')/24"
GUESS_GW=$(ip route 2>/dev/null | awk '/^default/ {print $3; exit}')

# --- "Default settings?" like the community-scripts --------------------------------
ASK=0
if [ "$INTERACTIVE" -eq 1 ]; then
  whiptail --backtitle "$BT" --title "Default Settings" \
    --yesno "Use default settings? (recommended)\n\nDefaults:\n  CTID: $DEFAULT_CTID\n  Storage: $DEFAULT_STORAGE\n  Bridge: vmbr0\n  Network: DHCP\n  Cast device: Chromecast Audio\n  Mode: mp3 (audio-only devices)" \
    16 78 3>&1 1>&2 2>&3 || ASK=1
fi

if [ "$ASK" -eq 1 ]; then
  CTID=$(winput "Container ID" "Container ID for webos-tv-cast:" "${CTID:-$DEFAULT_CTID}")
  if [ -z "$STORAGE" ]; then
    STORAGE=$(wmenu "Storage" "Storage for the container disk:" "$DEFAULT_STORAGE" \
      $(for s in $STORAGES; do echo "$s" "$s"; done))
  fi
  BRIDGE=$(winput "Bridge" "Network bridge:" "${BRIDGE:-vmbr0}")
  if [ -z "$STATIC_IP" ]; then
    NETMODE=$(wradio "Network" "How should webos-tv-cast get its IP?" "dhcp" \
      "dhcp"   "DHCP" \
      "static" "Static IP")
    if [ "$NETMODE" = "static" ]; then
      STATIC_IP=$(winput "Static IP" "IP address with prefix, e.g. 192.168.1.113/24:" "$GUESS_IP")
      GATEWAY=$(winput "Gateway" "Default gateway:" "$GUESS_GW")
    fi
  fi
  CAST_DEVICE=$(winput "Chromecast" "Device name as shown in the Google Home app:" "${CAST_DEVICE:-Chromecast Audio}")
  CAST_MODE=$(wradio "Cast device type" "Which kind of Cast device?" "${CAST_MODE:-wav}" \
    "wav" "Audio-only, lossless WAV (zero CPU encoding — default)" \
    "mp3" "Audio-only (Chromecast Audio / Nest speaker)" \
    "hls" "Video (Chromecast with Google TV)")
  TV_NAME=$(winput "TV name" "Metadata shown on the Cast device:" "${TV_NAME:-LG TV}")
  if [ -z "$CAST_ADDR" ]; then
    CAST_ADDR=$(winput "Device IP (optional)" "Fallback IP if mDNS discovery can't see it (blank = skip):" "")
  fi
fi

# --- Apply defaults for anything still unset ---------------------------------------
CTID="${CTID:-$DEFAULT_CTID}"
STORAGE="${STORAGE:-$DEFAULT_STORAGE}"
BRIDGE="${BRIDGE:-vmbr0}"
CAST_DEVICE="${CAST_DEVICE:-Chromecast Audio}"
CAST_MODE="${CAST_MODE:-wav}"
TV_NAME="${TV_NAME:-LG TV}"

[ -f "/etc/pve/lxc/$CTID.conf" ] && fail "CT $CTID already exists — remove it or set CTID="
if [ -n "$STATIC_IP" ] && [ -z "$GATEWAY" ]; then
  fail "STATIC_IP set but GATEWAY missing (needed for the container's network config)"
fi

# --- Template: newest debian-12-standard unless TEMPLATE is pinned -----------------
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

# --- Create + start the container -------------------------------------------------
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

# --- Wait for network inside the container ----------------------------------------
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

# --- Configure inside (setup script fetched on the host, pushed into the CT) ------
msg "Installing ffmpeg/pychromecast/stream-server + services inside the CT..."
curl -fsSL "$RAW/helper/webos-tv-cast-setup.sh" -o /tmp/webos-tv-cast-setup.sh
pct push "$CTID" /tmp/webos-tv-cast-setup.sh /root/webos-tv-cast-setup.sh
pct exec "$CTID" -- env HELPER_IP="$HELPER_IP" CAST_DEVICE="$CAST_DEVICE" CAST_ADDR="$CAST_ADDR" CAST_MODE="$CAST_MODE" TV_NAME="$TV_NAME" CAST_TARGETS="$CAST_TARGETS" ROOT_PASSWORD="$ROOT_PASSWORD" bash /root/webos-tv-cast-setup.sh

cat <<DONE

${GN}✔ Done.${CL}
  Web UI:     http://$HELPER_IP:8081          (Cast / Stop / volume / mute)
  Stream URL: http://$HELPER_IP:8082/live.mp3
  Control:    pct exec $CTID -- webos-tv-castctl start | stop | status | volume 0.4 | mute on|off
  Logs:       pct exec $CTID -- journalctl -u webos-tv-cast-mp3 -n 20

TV side (separate step — see README "Install the TV daemon"):
  set HOST=$HELPER_IP in tv/70-webos-tv-audio-cast, then:
  scp tv/70-webos-tv-audio-cast root@<TV_IP>:/var/lib/webosbrew/init.d/70-webos-tv-audio-cast
DONE
