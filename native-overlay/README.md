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

## The complete recipe (final findings)

- The SDK's static SDL has **no video driver** (`SDL_nullvideo.o` only) —
  `SDL_Init` fails; `SDL_webOS.o` is just the exported-window helpers.
  → raw Wayland (which works on the TV) is the correct render path.
- The missing piece is the SAM handshake, and its API is confirmed in
  `/usr/share/luna-service2/api-permissions.d/com.webos.sam.api.json`:

      com.webos.service.applicationManager/registerNativeApp

  That is exactly what `SDL_HINT_WEBOS_REGISTER_APP` does inside LG's
  patched SDL. Reference implementation: ihtisham1211/native-tv
  (custom SDL with the webOS driver).

Next increment:
1. link luna-service2 into the raw-Wayland client
2. on startup, call `registerNativeApp` (payload: appId — enumerate by
   probing the method with the helper)
3. verify: splash completes, window appears in
   `com.webos.surfacemanager/getForegroundWindowInfo` with our appId
4. then probe the window-type property channel (SDL_webOSExportedSetProperty
   equivalents: `_WEBOS_WINDOW_TYPE`, alpha) for the floating transparent card

## Milestone-1 status (live findings)

Working now:
- Helper `/api/luna` endpoint: install/remove were silently failing because the
  helper's luna-send used `-w 10` — appinstalld needs up to ~30s. Fixed (30s).
- The overlay app (own id `com.github.jrocharodrigues.webostvcastoverlay`,
  type native) installs cleanly: dev/remove → scrub opkg status → dev/install
  with a FRESH ipk filename (appinstalld caches by URL). Verify by file size.
- LS2 handshake works under SAM: LSRegister + registerNativeApp →
  reply `{"returnValue":true,"message":"registered"}` (non-blocking pump
  required — a blocking wl_display_dispatch starves the LS2 mainloop).
- `liblsm-connector.so.1` is LG's official client lib (pulled from the TV into
  the SDK sysroot; SONAME liblsm-connector.so.1; symbols versioned `@@Base`;
  needs `-Wl,--allow-shlib-undefined` to link against the older sysroot libs).
  Namespace is `Wayland::Foreign` (NOT Wayland7) — misread cost a cycle.

Blocker (current): `Wayland::Foreign::initialize()` segfaults (root AND under
SAM); `LSM::Connector::registerID(appId,pid)` segfaults if called without it;
`getDisplay()/getSurface()` return NULL before init; `attachSurface()` returns
false gracefully. Likely the caller must connect + bind globals first and hand
them in (`Foreign::setCompositor(wl_compositor*)` exists) before initialize,
or an init step is missing. No gdb in the SDK; no core on the TV to debug with.

Next probes (in order):
1. wl_display_connect + registry roundtrip → Foreign::setCompositor(comp)
   → Foreign::initialize() → registerID.
2. Find the real header: grep GitHub for `liblsm-connector` / `wl_webos_shell`
   (other homebrew native projects may vendor it).
3. Recover the private protocol from libwayland-webos-client interface tables
   and skip the connector entirely.

## Build

```sh
export PATH="/opt/homebrew/bin:$PATH"     # cmake via homebrew
cd native-overlay
cmake -B build -DCMAKE_TOOLCHAIN_FILE=/path/to/webos-sdk/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake
cmake --build build -j4
scp build/tvcast-overlay root@TV:/tmp/tvcast-overlay
ssh root@TV "XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 /tmp/tvcast-overlay"
```
