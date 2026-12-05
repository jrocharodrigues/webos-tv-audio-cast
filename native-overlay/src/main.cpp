/* tvcast-overlay — native transparent overlay (v2, WIP)
 * Milestone 1: wl_webos_shell (official protocol, self-generated bindings)
 * + SAM handshake. No liblsm-connector.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <string>
#include <wayland-client.h>
#include <glib.h>
#include <luna-service2/lunaservice.h>
#include "webos-shell-client-protocol.h"

#define APPID "com.github.jrocharodrigues.webostvcastoverlay"
#define LOGF "/tmp/tvcast-overlay.log"

static void logmsg(const char *fmt, ...) {
    FILE *f = fopen(LOGF, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_webos_shell *webos_shell;
static struct wl_webos_shell_surface *shell_surface;
static struct wl_shell *wl_shell_legacy;
static struct wl_shell_surface *legacy_shell_surface;
static struct wl_buffer *buffer;
static uint32_t *pixels;
static int running = 1;
static LSHandle *ls = NULL;

static void keyboard_key(void *d, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)kb; (void)serial; (void)time;
    logmsg("tvcast: key code=%u state=%u\n", key, state);
    if (state && (key == 158 || key == 1)) running = 0; /* back / esc */
}
static const struct wl_keyboard_listener keyboard_listener = { NULL, NULL, NULL, keyboard_key, NULL, NULL };

static void seat_capabilities(void *d, struct wl_seat *s, uint32_t caps) {
    (void)d;
    if (caps & WL_SEAT_CAPABILITY_KEYBOARD) {
        struct wl_keyboard *kb = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(kb, &keyboard_listener, NULL);
        logmsg("tvcast: keyboard attached\n");
    }
}
static const struct wl_seat_listener seat_listener = { seat_capabilities, NULL };

static void registry_global(void *d, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t version) {
    (void)d;
    logmsg("tvcast: global iface=%s version=%u\n", iface, version);
    if (!strcmp(iface, wl_compositor_interface.name))
        compositor = (wl_compositor *)wl_registry_bind(r, name, &wl_compositor_interface, 1);
    else if (!strcmp(iface, wl_shm_interface.name))
        shm = (wl_shm *)wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name))
        seat = (wl_seat *)wl_registry_bind(r, name, &wl_seat_interface, 1);
    else if (!strcmp(iface, wl_webos_shell_interface.name))
        webos_shell = (wl_webos_shell *)wl_registry_bind(r, name, &wl_webos_shell_interface, 1);
    else if (!strcmp(iface, wl_shell_interface.name))
        wl_shell_legacy = (wl_shell *)wl_registry_bind(r, name, &wl_shell_interface, 1);
}
static const struct wl_registry_listener registry_listener = { registry_global, NULL };

static int create_shm_buffer(int w, int h) {
    int stride = w * 4, size = stride * h;
    int fd = shm_open("/tvcast-overlay", O_CREAT | O_RDWR, 0600);
    if (fd < 0) return -1;
    ftruncate(fd, size);
    pixels = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    shm_unlink("/tvcast-overlay");
    close(fd);
    return pixels ? 0 : -1;
}

static bool register_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    logmsg("tvcast: registerNativeApp reply: %s\n", LSMessageGetPayload(msg));
    LSError err;
    LSErrorInit(&err);
    if (!LSMessageRespond(msg, "{\"returnValue\":true}", &err))
        logmsg("tvcast: register respond failed: %s\n", err.message);
    return true;
}

static bool main_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    logmsg("tvcast: incoming method=%s payload=%s\n",
           LSMessageGetMethod(msg) ? LSMessageGetMethod(msg) : "(none)",
           LSMessageGetPayload(msg) ? LSMessageGetPayload(msg) : "(none)");
    LSError err;
    LSErrorInit(&err);
    if (!LSMessageRespond(msg, "{\"returnValue\":true}", &err))
        logmsg("tvcast: respond failed: %s\n", err.message);
    return true;
}

static std::string g_nid = APPID;

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        logmsg("tvcast: argv[%d]=%s\n", i, argv[i]);
        if (argv[i][0] == '{') {
            /* SAM launch payload: {"@system_native_app":true,"nid":"<appid>"} */
            size_t pos;
            std::string a = argv[i];
            if ((pos = a.find("\"nid\":")) != std::string::npos) {
                size_t s = a.find('"', pos + 6) ;
                size_t e = a.find('"', s + 1);
                if (s != std::string::npos && e != std::string::npos)
                    g_nid = a.substr(s + 1, e - s - 1);
            }
        }
    }
    logmsg("tvcast: nid=%s\n", g_nid.c_str());
    logmsg("tvcast: start\n");
    logmsg("tvcast: raw env XDG=%s WAYLAND=%s\n",
           getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "(unset)",
           getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "(unset)");
    if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/tmp/xdg", 1);
    if (!getenv("WAYLAND_DISPLAY")) setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    logmsg("tvcast: env XDG=%s WAYLAND=%s\n",
           getenv("XDG_RUNTIME_DIR"), getenv("WAYLAND_DISPLAY"));

    /* 1) wayland: registry + bind webos_shell */
    dpy = wl_display_connect(NULL);
    logmsg("tvcast: wl_display_connect=%p\n", (void *)dpy);
    if (!dpy) { logmsg("tvcast: no wayland display\n"); return 1; }
    struct wl_registry *registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    logmsg("tvcast: bound compositor=%p shm=%p seat=%p webos_shell=%p\n",
           (void *)compositor, (void *)shm, (void *)seat, (void *)webos_shell);
    if (!compositor || !shm || !webos_shell) {
        logmsg("tvcast: missing globals\n");
        return 1;
    }

    /* 2) surface via the webos shell protocol */
    struct wl_surface *surface = wl_compositor_create_surface(compositor);
    shell_surface = wl_webos_shell_get_shell_surface(webos_shell, surface);
    logmsg("tvcast: shell_surface=%p\n", (void *)shell_surface);
    if (wl_shell_legacy) {
        legacy_shell_surface = wl_shell_get_shell_surface(wl_shell_legacy, surface);
        wl_shell_surface_set_toplevel(legacy_shell_surface);
        wl_shell_surface_set_fullscreen(legacy_shell_surface,
            WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT, 0, NULL);
        logmsg("tvcast: legacy shell surface=%p (mapping helper)\n",
               (void *)legacy_shell_surface);
    }
    wl_webos_shell_surface_set_property(shell_surface, "_WEBOS_APPID", APPID);
    wl_webos_shell_surface_set_state(shell_surface, 3 /* fullscreen */);
    wl_webos_shell_surface_set_key_mask(shell_surface, 0xFFFFFFF8u);
    if (seat) wl_seat_add_listener(seat, &seat_listener, NULL);
    wl_display_roundtrip(dpy);

    if (create_shm_buffer(1920, 1080) != 0) { logmsg("tvcast: shm failed\n"); return 1; }
    for (int i = 0; i < 1920 * 1080; i++) pixels[i] = 0x00000000;
    for (int y = 400; y < 680; y++)
        for (int x = 660; x < 1260; x++)
            pixels[y * 1920 + x] = 0xFF151C26;
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 1920, 1080);
    wl_surface_commit(surface);
    logmsg("tvcast: surface committed\n");

    /* 3) SAM handshake */
    LSError lserr;
    LSErrorInit(&lserr);
    if (!LSRegister(g_nid.c_str(), &ls, &lserr)) {
        logmsg("tvcast: LSRegister: %s\n", lserr.message);
        return 1;
    }
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    if (!LSGmainAttach(ls, loop, &lserr))
        logmsg("tvcast: LSGmainAttach: %s\n", lserr.message);
    LSMethod methods[] = { { "", main_cb, static_cast<LSMethodFlags>(0) }, { "launch", main_cb, static_cast<LSMethodFlags>(0) },
                           { "relaunch", main_cb, static_cast<LSMethodFlags>(0) }, { "onLaunch", main_cb, static_cast<LSMethodFlags>(0) },
                           { NULL, NULL, static_cast<LSMethodFlags>(0) } };
    if (!LSRegisterCategory(ls, "/", methods, NULL, NULL, &lserr))
        logmsg("tvcast: LSRegisterCategory: %s\n", lserr.message);
    std::string reg_payload = "{\"appId\":\"" + g_nid + "\"}";
    if (!LSCall(ls, "luna://com.webos.service.applicationManager/registerNativeApp",
                reg_payload.c_str(), register_cb, NULL, NULL, &lserr))
        logmsg("tvcast: LSCall registerNativeApp: %s\n", lserr.message);
    logmsg("tvcast: registered with SAM\n");
    std::string onlaunch_payload = "{\"appId\":\"" + g_nid + "\",\"state\":\"loaded\"}";
    if (!LSCall(ls, "luna://com.webos.service.applicationManager/onLaunch",
                onlaunch_payload.c_str(), register_cb, NULL, NULL, &lserr))
        logmsg("tvcast: LSCall onLaunch: %s\n", lserr.message);
    logmsg("tvcast: onLaunch sent\n");

    /* 4) pump both event loops */
    while (running) {
        if (wl_display_dispatch_pending(dpy) < 0) break;
        g_main_context_iteration(NULL, FALSE);
        usleep(16000);
    }
    logmsg("tvcast: exiting\n");
    return 0;
}
