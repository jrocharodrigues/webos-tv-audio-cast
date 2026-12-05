# tvcast-overlay (v2, WIP)

Native transparent interactive cast dialog — the v2 of the remote-key
shortcut. The web-app dialog is the shipping version; this replaces it with
a true see-through overlay once the two milestones pass on-device.

## Milestones

1. **Floating window proof** — build and run `tvcast-overlay`; confirm the
   window composites transparently (TV picture visible around the card) and
   delivers keys (scancode lines on stderr).
2. **Dialog** — replace the card with the real dialog UI; keys drive the
   helper API (`http://127.0.0.1:8081/api/status|targets|start|stop|...`).

## Build (webosbrew native-toolchain, Docker)

```sh
git clone https://github.com/webosbrew/native-toolchain
cd native-toolchain
./build.sh ../webos-tv-audio-cast/native-overlay   # outputs ipk + service files
```

Install the produced IPK on a rooted TV (dev/install), then run the binary
once via hbchannel exec to see the milestone-1 window.
