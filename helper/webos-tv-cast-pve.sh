#!/bin/sh
# Create the TV->Chromecast helper LXC on Proxmox.
# Run ON THE PROXMOX HOST:  sh webos-tv-cast-pve.sh
set -e

CTID=8100                      # pick an unused CTID
NAME=webos-tv-cast
STORAGE=local-lvm              # <-- EDIT if you use another storage
TEMPLATE=debian-12-standard_12.7-1_amd64.tar.zst   # <-- EDIT to match `pveam available` if needed

echo "==> creating CT $CTID ($NAME)"
pct create $CTID "local:vztmpl/$TEMPLATE" \
  --hostname $NAME \
  --memory 512 --cores 1 --swap 512 \
  --rootfs $STORAGE:4 \
  --net0 name=eth0,bridge=vmbr0,ip=dhcp \
  --onboot 1 \
  --unprivileged 1

pct start $CTID
echo "==> waiting for network..."
sleep 8
pct exec $CTID -- bash -c 'apt-get update -qq && echo ready'
echo "==> CT $CTID up. NOTE: give it a static IP / DHCP reservation (DHCP right now)."
echo "    Its current IP:"
pct exec $CTID -- hostname -I
