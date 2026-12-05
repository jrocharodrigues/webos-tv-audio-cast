# webos-tv-audio-cast — LG webOS TV audio → Chromecast Audio

Stream whatever the TV is playing to a Chromecast Audio (or any Cast/Nest
speaker), using the ALSA capture tap documented in Glasshouse's research
([TV-RESEARCH.md](https://github.com/rorygallagher2024/glasshouse/blob/main/docs/development/TV-RESEARCH.md))
and the capture technique proven by
[nickvsnetworking/webos-audiostream-remote](https://github.com/nickvsnetworking/webos-audiostream-remote).

Verified working on an LG OLED (firmware 43.x, webOS 25 era) with the
`lg115x` sound card — capture device `hw:0,10` carries the full mix
(apps + HDMI), matching Glasshouse's own findings for this card.

```
┌───────────── TV (rooted webOS) ─────────────┐        ┌───────────── Helper (Proxmox LXC) ─────────────────────┐        ┌───────────────┐
│  arecord -D hw:0,10 ──►  busybox nc        │        │  ffmpeg (tcp://:48000, s16le→mp3, growing file)          │        │ Chromecast    │
│  (taps live mix)       raw PCM over TCP ───┼───────►│  webos-tv-cast-stream.py (chunked endless HTTP :8082)              │        │ Audio         │
│                                             │        │  webos-tv-cast-send.py (pychromecast: name discovery, metadata) ────┼───────►│ (pulls stream)│
└─────────────────────────────────────────────┘        └──────────────────────────────────────────────────────────┘        └───────────────┘
```

**Why the encoding lives on the helper, not the TV:** the TV's CPU is weak
(Glasshouse measured load ~38 with just Spotify + screensaver on an A1) and the
TV ships no ffmpeg. On the TV this is just `arecord | nc` — nearly free.

**Audio-only Cast devices** (Chromecast Audio, Nest speakers) don't decode
HLS — they play endless progressive streams, so the default path is a single
conversion (`s16le → mp3`) served as a chunked stream, and the Cast device
fetches it directly (same architecture as
[youtube-audio-caster](https://github.com/michaelgtodd/youtube-audio-caster):
the speaker pulls from a URL and keeps its own buffer). Video Cast targets can
switch to the HLS segmenter with `CAST_MODE=hls`.

**Latency reality:** a few seconds behind live. Great for music, radio,
podcasts. **Not lip-sync for movies/TV** (audio arrives late; LG's AV sync can
only delay audio further). A phase-2 custom Cast receiver (Web Audio +
WebSocket) can get this to ~1–3 s.



## Remote-key shortcut (dialog mode)

Use [InputHook](https://repo.webosbrew.org/apps/org.webosbrew.inputhook/) to open the cast dialog with any remote button:

1. Install InputHook from the default Homebrew repo and launch it once.
2. Add keybind: pick a button ID, action `Execute`, command:

```
luna-send -n 1 -f luna://com.webos.service.applicationManager/launch '{"id":"com.github.jrocharodrigues.webostvcast","params":{"mode":"dialog"}}'
```

3. Save. Pressing that button now opens a compact cast dialog (target list + Cast/Stop) over whatever you're watching; Back closes it.
## Files

| File | Where it runs | Role |
|---|---|---|
| [install.sh](install.sh) | Proxmox host | **One-command installer** (community-scripts style): LXC + full config |
| [webos-tv/webos-tv-discover.sh](webos-tv/webos-tv-discover.sh) | TV (SSH) | Finds which ALSA capture device taps the live mix |
| [tv/70-webos-tv-audio-cast](tv/70-webos-tv-audio-cast) | TV (root, boot daemon) | `arecord → nc` (raw PCM) |
| [helper/webos-tv-cast-setup.sh](helper/webos-tv-cast-setup.sh) | inside the LXC | Installs ffmpeg, pychromecast, stream server, web UI |
| [helper/webos-tv-cast-mp3.service](helper/webos-tv-cast-mp3.service) | LXC (systemd) | `ffmpeg tcp://:48000 → mp3` growing file (one conversion) |
| [helper/webos-tv-cast-stream.py](helper/webos-tv-cast-stream.py) + [webos-tv-cast-stream.service](helper/webos-tv-cast-stream.service) | LXC (systemd) | Chunked endless stream on :8082 |
| [helper/webos-tv-cast-send.py](helper/webos-tv-cast-send.py) | LXC | go-chromecast sender: load, stop, volume, mute, status |
| [helper/webos-tv-castctl](helper/webos-tv-castctl) | LXC | `start / stop / status / volume / mute` CLI wrapper |
| [helper/webos-tv-cast-ui.py](helper/webos-tv-cast-ui.py) + [webos-tv-cast-ui.service](helper/webos-tv-cast-ui.service) | LXC (systemd) | Web UI on :8081 (state, volume, mute, feedback) |
| [helper/webos-tv-cast-hls.service](helper/webos-tv-cast-hls.service) + [webos-tv-cast-nginx.conf](helper/webos-tv-cast-nginx.conf) | LXC | Optional HLS path for video Cast targets |

## Prerequisites

- Rooted TV with SSH + Homebrew Channel
- A Proxmox server (or any always-on Debian-ish Linux box — the "helper")
- Chromecast Audio on the same LAN as the helper
- IPs you control: the helper's (static or DHCP reservation) and the TV's

## Setup — one command

Run this **on the Proxmox host, as root**:

```sh
bash -c "$(curl -fsSL https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/install.sh)"
```

On a terminal it first asks, community-scripts style: **"Use default
settings?"** — `Yes` proceeds straight through (DHCP, auto CTID, mp3 mode);
`No` opens a menu for each setting (pre-filled with the defaults): CTID,
storage, bridge, DHCP vs static IP (+ gateway), Cast device name, mode,
TV name, optional fallback IP. Without a TTY it never prompts. It then
downloads the Debian LXC template if needed, creates the helper container,
and installs and configures everything inside it. The TV daemon is a
separate step — see [Install the TV daemon](#4-install-the-tv-daemon) below.

For automation (or no-TTY runs), every prompt can be pre-answered with
environment variables — a value that is already set skips its prompt:

| Variable | Default | Meaning |
|---|---|---|
| `CTID` | *(prompt)* | Container ID — pre-filled with `pvesh get /cluster/nextid` |
| `STORAGE` | *(prompt)* | Proxmox storage for the CT disk (listed from `pvesm`) |
| `BRIDGE` | `vmbr0` | Network bridge |
| `STATIC_IP` | *(prompt)* | Static IP/CIDR for the LXC — recommended (`192.168.1.50/24`) |
| `GATEWAY` | *(prompt)* | Required with `STATIC_IP` |
| `CAST_DEVICE` | `Chromecast Audio` | Your device's cast name (see `go-chromecast ls`) |
| `MEMORY` / `CORES` | `512` / `1` | Container resources |
| `TEMPLATE` | *(auto)* | LXC template — auto-picks the newest `debian-12-standard` your mirror offers; set it to pin a specific one |

Example — fully non-interactive, static IP and a real cast name:

```sh
STATIC_IP=192.168.1.50/24 GATEWAY=192.168.1.1 \
CAST_DEVICE="Living Room Speaker" \
bash -c "$(curl -fsSL https://raw.githubusercontent.com/jrocharodrigues/webos-tv-audio-cast/main/install.sh)"
```

Then play something on the TV and hit **Cast** in the web UI at
`http://<helper-ip>:8081`, or run `pct exec 8100 -- webos-tv-castctl start`.

The container has **no login** (root locked, no SSH server), like a container
created from the Proxmox UI — get a shell from the host with
`pct enter <CTID>` or run commands with `pct exec <CTID> -- <cmd>`.

Everything below is the manual, step-by-step equivalent of that script (plus
the optional discovery step).

### 1. Get the repo onto your Proxmox host

```sh
ssh root@<proxmox>
git clone https://github.com/jrocharodrigues/webos-tv-audio-cast.git /root/webos-tv-audio-cast
cd /root/webos-tv-audio-cast
```

(No git on the host? `curl -fsSL https://github.com/jrocharodrigues/webos-tv-audio-cast/archive/refs/heads/main.tar.gz | tar xz -C /root` — the folder will be `webos-tv-audio-cast-main`.)

### 2. Discover your TV's capture device (optional, ~10 min)

Already confirmed on the `lg115x` card: **`hw:0,10` is the mix** (apps + HDMI,
verified by Glasshouse and on this TV). The discovery step is still worth 5
minutes to confirm *your* model and to check whether `hw:0,11` is the
hardware AAC tap:

```sh
scp /root/webos-tv-audio-cast/webos-tv/webos-tv-discover.sh root@<TV_IP>:/tmp/
# 1) start something playing (Spotify / TV channel / HDMI source)
ssh root@<TV_IP> 'sh /tmp/webos-tv-discover.sh 5'
# 2) pull the recordings and listen to each:
scp 'root@<TV_IP>:/tmp/tvcap-*.wav' .
```

Known taps so far (varies by model/SoC):

| TV / webOS | device | notes |
|---|---|---|
| A1, webOS 6.5.3 | `hw:0,10`, `hw:0,12` | "Pcm8/Pcm9 capture App" — the live mix (Glasshouse) |
| webOS 7.4.0 | `hw:0,13` | "MARS CAPTURE_TEST" — all audio, any output |
| **`lg115x` card (2025+)** | **`hw:0,10`** | **first capture device = full mix (apps + HDMI). Card 1 (`hw:1,x`) is mic/speaker-feedback — never use.** |

If the AAC tap works (`arecord -D hw:0,11 -t raw` emits ADTS `FF F1`/`FF F9`),
we can remux the hardware AAC and skip CPU encoding — nice-to-have, not needed.

### 3. Build the helper LXC (on the Proxmox host)

```sh
cd /root/webos-tv-audio-cast
# edit CTID / storage / template name in helper/webos-tv-cast-pve.sh if needed
sh helper/webos-tv-cast-pve.sh
```

Then push the helper files into the container and run the installer:

```sh
for f in helper/webos-tv-cast-setup.sh helper/webos-tv-cast-hls.service helper/webos-tv-cast-nginx.conf \
         helper/webos-tv-castctl helper/webos-tv-cast-ui.py helper/webos-tv-cast-ui.service; do
  pct push <CTID> "$f" "/root/$(basename "$f")"
done
pct exec <CTID> -- sh /root/webos-tv-cast-setup.sh
```

Give the LXC a **static IP / DHCP reservation** — the Chromecast fetches the
HLS URL from it, and the TV pushes PCM to it.

### 4. Install the TV daemon

Edit `tv/70-webos-tv-audio-cast`: set `HOST` (helper IP). `DEV` already points at
`hw:0,10` — change it only if your discovery said otherwise.

```sh
scp /root/webos-tv-audio-cast/tv/70-webos-tv-audio-cast root@<TV_IP>:/var/lib/webosbrew/init.d/70-webos-tv-audio-cast
ssh root@<TV_IP> 'chmod +x /var/lib/webosbrew/init.d/70-webos-tv-audio-cast'
# start now (also auto-starts at boot):
ssh root@<TV_IP> '/var/lib/webosbrew/init.d/70-webos-tv-audio-cast &'
```

Sanity-check the pipe from the helper (should show HLS segments growing):

```sh
pct exec <CTID> -- ls -la /srv/webos-tv-cast/hls
pct exec <CTID> -- journalctl -u webos-tv-cast-hls -n 20
```

### 5. Cast

Edit `helper/webos-tv-castctl` (in the LXC: `/usr/local/bin/webos-tv-castctl`) — set `HELPER_IP`
and `DEVICE` (the Chromecast's name as shown by `go-chromecast ls`), then:

```sh
webos-tv-castctl start     # ffmpeg up + Chromecast loads the HLS stream
webos-tv-castctl volume 0.4
webos-tv-castctl status
webos-tv-castctl stop
```

**Or use the web UI** — the installer already runs it: open
`http://<helper-ip>:8081` on any device in your LAN. It has Cast/Stop buttons,
a volume slider, the TV-speaker mute toggle, and a live status pane with an
estimated end-to-end latency. It's LAN-only with no auth — only expose it on a
trusted network.

Default behaviour is **multiroom**: TV speakers keep playing while the
Chromecast plays too (the capture tap doesn't interrupt playback). For
cast-only mode, mute the TV:

```sh
ssh root@<TV_IP> "luna-send -f -n 1 luna://com.webos.service.apiadapter/audio/setMute '{\"mute\":true}'"
# unmute: {"mute":false}
```

(Glasshouse found `com.webos.audio/setMuted` does *not* mute; this apiadapter
call is the one that really does.)
`webos-tv-castctl` has a `tv-mute on|off` shortcut if you set `TV_HOST`.

## Chromecast Audio / audio-only Cast devices (default)

Audio-only Cast devices (Chromecast Audio, Nest/Google Home speakers) don't
decode HLS — they play endless progressive streams, and a plain static file
stops after a few seconds (fixed Content-Length). The default `CAST_MODE=mp3`
uses one conversion (`s16le → mp3`) + a tiny chunked stream server
(`webos-tv-cast-stream.py`), no Icecast involved. Re-run the setup to switch modes:

```sh
pct exec <CTID> -- env CAST_MODE=mp3 HELPER_IP=<helper-ip> CAST_DEVICE="Boom Box" bash /root/webos-tv-cast-setup.sh
pct exec <CTID> -- webos-tv-castctl start
```

`CAST_ADDR=<ip>` pins the device host (required — mDNS discovery doesn't
cross into the LXC). The Cast device shows the stream URL as its media title;
the TV name (`TV_NAME`, default `LG TV`) is shown in the web UI and CLI
status.

## Tuning & troubleshooting

- **Latency down**: in the LXC, edit `/etc/systemd/system/webos-tv-cast-hls.service`:
  `-hls_time 1 -hls_list_size 3` (~4–6 s), then
  `systemctl daemon-reload && systemctl restart webos-tv-cast-hls`. Chromecast needs
  a couple of segments before it starts; too few = stalls. 2 s / 4 segments is
  the safe starting point if it stutters.
- **eARC check**: with sound routed to your soundbar, record 3 s
  (`arecord -D hw:0,10 -f S16_LE -c 2 -r 48000 -t wav -d 3 /tmp/eartest.wav`)
  and listen — should carry the mix regardless of output routing.
- **Wrong tap / silence**: re-run `webos-tv/webos-tv-discover.sh`; device numbers differ per SoC.
- **Chromecast not found**: `go-chromecast ls` on the helper. mDNS must cross
  your VLANs — if not, use `go-chromecast -a <ip> -p 8009` and give the
  Chromecast a static IP.
- **TV reconnects**: the TV loop and the ffmpeg unit both auto-restart; the
  HLS playlist is a sliding window, so the Chromecast keeps playing through
  brief dropouts.

## Phase 2 (later, optional) — low-latency path

Register a custom Cast receiver (Web Audio API consuming PCM chunks over a
WebSocket served by the helper; ~$5 one-time Cast SDK Console fee) to get to
~1–3 s — usable for casual video. Same TV capture, same helper, different
receiver.

## License

MIT — see [LICENSE](LICENSE).

Not affiliated with or endorsed by LG Electronics; "webOS" is a trademark of
LG Electronics Inc. This project targets the open webOS ecosystem
(webOS OSE / webOS TV homebrew tooling).
