# tvcast-overlay (v2, WIP) — native transparent cast dialog

Status: **milestone 1 in progress.** The toolchain, cross-build, and on-TV
run loop all work; the remaining wall is LSM window registration.

## Proven so far (on the TV)

- webosbrew native SDK (buildroot-nc4) cross-compiles cleanly:
  `arm-webos-linux-gnueabi_sdk-buildroot` → ELF 32-bit ARM runs on the TV.
- The compositor is **Weston** (`/usr/bin/surface-manager -c weston.ini`,
  socket `/tmp/xdg/wayland-0`), root can connect with
  `XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0`.
- A raw `wl_shell` toplevel surface renders (a rectangle shows on screen).

## The wall (observed behavior)

1. **Alpha is not honored for unregistered clients** — transparent pixels
   render black (fullscreen surfaces even hit a scanout plane).
2. **LSM sizes toplevel windows to near-fullscreen** regardless of buffer size.
3. **LSM kills unregistered clients** after a few seconds (connection closed,
   TV drops back to the home screen).
4. No keyboard events reach the client (no focus assignment).

Conclusion: WAM's overlays (the eARC volume popup) get transparency + focus
through LG's window management; a raw client gets none of it. The service
`com.webos.service.surfacemanager` **does not exist** on this firmware.
`com.webos.service.sam` **does not exist** either.

## The open door (narrowed)

`luna://com.webos.surfacemanager` is the REAL window service on this firmware
(api file: `/usr/share/luna-service2/api-permissions.d/com.webos.surfacemanager-weston.api.json`).
Working queries confirmed from the helper:

- `getForegroundWindowInfo` → `{"windows":[{"appId": ..., "windowType": "_WEBOS_WINDOW_TYPE_CARD"}]}`
- `getFocusedWindowInfo`, `getForegroundAppInfo` (includes `viewType`, `pip`), `getForegroundAppState`
- vocabulary seen: `_WEBOS_WINDOW_TYPE_CARD`, `_WEBOS_WINDOW_TYPE_SYSTEMUI_TOAST`

LSM identifies windows **by appId** — a raw root client has no appId, which is
why it gets opaque/killed. Next milestone: package the overlay as a **native
service under our app id** (hbchannel-style) so its surface carries the appId,
then determine how the window type becomes floating (WAM's private channel or
an appinfo windowType field).

## The open door

`luna://com.webos.service.activitymanager` **exists and responds** (returns
"Unknown method" for wrong names — the service is alive). The next step is
enumerating its real methods and finding how windows get registered/focused.
Probe it through the helper (root process with working bus access):

```
curl 'http://TV:8081/api/luna?service=com.webos.service.activitymanager&method=<METHOD>&payload=%7B%7D'
```

Candidate method names to enumerate (from LG activity-manager history):
`getActivityList`, `getActivityInfo`, `getForegroundActivityInfo`,
`getActivityId`, `create`, `attach`, `getWindowList`, `setWindowProperty`,
`addActivity`, `start`, `finish`, and the `/createActivity` category-style
calls. Also worth probing: `com.webos.service.windowmanager`,
`com.webos.service.luna-send`-style categories, and the WAM devtools
(WebAppMgr runs with `--remote-debugging-port=9998`).

## Build

```sh
export PATH="/opt/homebrew/bin:$PATH"     # cmake via homebrew
cd native-overlay
cmake -B build -DCMAKE_TOOLCHAIN_FILE=/path/to/webos-sdk/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake
cmake --build build -j4
scp build/tvcast-overlay root@TV:/tmp/tvcast-overlay
ssh root@TV "XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 /tmp/tvcast-overlay"
```
