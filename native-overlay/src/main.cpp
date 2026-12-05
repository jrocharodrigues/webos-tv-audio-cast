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
#include <poll.h>
#include <errno.h>
#include <sys/mman.h>
#include <string>
#include <wayland-client.h>
#include <glib.h>
#include <luna-service2/lunaservice.h>
#include "webos-shell-client-protocol.h"
#include "webos-foreign-client-protocol.h"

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
static struct wl_webos_foreign *webos_foreign;
static struct wl_webos_shell_surface *shell_surface;
static struct wl_shell *wl_shell_legacy;
static struct wl_shell_surface *legacy_shell_surface;
static struct wl_buffer *buffer;
static uint32_t *pixels;
static int running = 1;
static LSHandle *ls = NULL;

static void keyboard_keymap(void *d, struct wl_keyboard *kb, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)d; (void)kb; (void)fmt; (void)size;
    if (fd >= 0) close(fd);
}
static void keyboard_enter(void *d, struct wl_keyboard *kb, uint32_t serial,
                           struct wl_surface *s, struct wl_array *keys) {
    (void)d; (void)kb; (void)serial; (void)s; (void)keys;
    logmsg("tvcast: keyboard enter\n");
}
static void keyboard_leave(void *d, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)kb; (void)serial; (void)s;
    logmsg("tvcast: keyboard leave\n");
}
static void keyboard_key(void *d, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)kb; (void)serial; (void)time;
    logmsg("tvcast: key code=%u state=%u\n", key, state);
    if (state && (key == 158 || key == 1)) running = 0; /* back / esc */
}
static void keyboard_modifiers(void *d, struct wl_keyboard *kb, uint32_t serial,
                               uint32_t mods_depressed, uint32_t mods_latched,
                               uint32_t mods_locked, uint32_t group) {
    (void)d; (void)kb; (void)serial; (void)mods_depressed; (void)mods_latched; (void)mods_locked; (void)group;
}
static void keyboard_repeat_info(void *d, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
    (void)d; (void)kb; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener keyboard_listener = {
    keyboard_keymap, keyboard_enter, keyboard_leave, keyboard_key, keyboard_modifiers, keyboard_repeat_info
};

static void legacy_ping(void *d, struct wl_shell_surface *s, uint32_t serial) {
    (void)d;
    wl_shell_surface_pong(s, serial);
}
static void legacy_configure(void *d, struct wl_shell_surface *s, uint32_t edges, int32_t w, int32_t h) {
    (void)d; (void)s;
    logmsg("tvcast: legacy_shell configure edges=%u %dx%d\n", edges, w, h);
}
static void legacy_popup_done(void *d, struct wl_shell_surface *s) {
    (void)d; (void)s;
}
static const struct wl_shell_surface_listener legacy_shell_listener = {
    legacy_ping, legacy_configure, legacy_popup_done
};

static void exported_window_id(void *d, struct wl_webos_exported *e,
                                const char *window_id, uint32_t exported_type) {
    (void)d; (void)e;
    logmsg("tvcast: EXPORTED window_id=%s type=%u\n", window_id, exported_type);
}
static const struct wl_webos_exported_listener exported_listener = { exported_window_id };

static void shell_state_changed(void *d, struct wl_webos_shell_surface *s, uint32_t state) {
    (void)d; (void)s;
    logmsg("tvcast: shell state_changed=%u\n", state);
}
static void shell_position_changed(void *d, struct wl_webos_shell_surface *s, int32_t x, int32_t y) {
    (void)d; (void)s;
    logmsg("tvcast: shell position_changed=%d,%d\n", x, y);
}
static void shell_close(void *d, struct wl_webos_shell_surface *s) {
    (void)d; (void)s;
    logmsg("tvcast: shell close requested\n");
    running = 0;
}
static void shell_exposed(void *d, struct wl_webos_shell_surface *s, struct wl_array *rectangles) {
    (void)d; (void)s;
    logmsg("tvcast: shell exposed rects=%p\n", (void *)rectangles);
}
static void shell_state_about_to_change(void *d, struct wl_webos_shell_surface *s, uint32_t state) {
    (void)d; (void)s;
    logmsg("tvcast: shell state_about_to_change=%u\n", state);
}
static const struct wl_webos_shell_surface_listener shell_surface_listener = {
    shell_state_changed, shell_position_changed, shell_close, shell_exposed, shell_state_about_to_change
};

static void seat_capabilities(void *d, struct wl_seat *s, uint32_t caps) {
    (void)d;
    if (caps & WL_SEAT_CAPABILITY_KEYBOARD) {
        struct wl_keyboard *kb = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(kb, &keyboard_listener, NULL);
        logmsg("tvcast: keyboard attached\n");
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *name) {
    (void)d; (void)s; (void)name;
}
static const struct wl_seat_listener seat_listener = { seat_capabilities, seat_name };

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
    else if (!strcmp(iface, wl_webos_foreign_interface.name))
        webos_foreign = (wl_webos_foreign *)wl_registry_bind(r, name, &wl_webos_foreign_interface, 1);
    else if (!strcmp(iface, wl_shell_interface.name))
        wl_shell_legacy = (wl_shell *)wl_registry_bind(r, name, &wl_shell_interface, 1);
}
static void registry_global_remove(void *d, struct wl_registry *r, uint32_t name) {
    (void)d; (void)r; (void)name;
}
static const struct wl_registry_listener registry_listener = { registry_global, registry_global_remove };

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
    logmsg("tvcast: registerApp event: %s\n", LSMessageGetPayload(msg));
    return true;
}

static bool lifecycle_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    logmsg("tvcast: LIFECYCLE event: %s\n",
           LSMessageGetPayload(msg) ? LSMessageGetPayload(msg) : "(none)");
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

    /* 2) surface via wl_shell + webos_shell */
    struct wl_surface *surface = wl_compositor_create_surface(compositor);
    if (wl_shell_legacy) {
        legacy_shell_surface = wl_shell_get_shell_surface(wl_shell_legacy, surface);
        wl_shell_surface_add_listener(legacy_shell_surface, &legacy_shell_listener, NULL);
        wl_shell_surface_set_toplevel(legacy_shell_surface);
        wl_shell_surface_set_fullscreen(legacy_shell_surface,
            WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT, 0, NULL);
        logmsg("tvcast: legacy shell_surface=%p\n", (void *)legacy_shell_surface);
    }
    shell_surface = wl_webos_shell_get_shell_surface(webos_shell, surface);
    logmsg("tvcast: shell_surface=%p\n", (void *)shell_surface);
    wl_webos_shell_surface_add_listener(shell_surface, &shell_surface_listener, NULL);
    wl_webos_shell_surface_set_property(shell_surface, "appId", g_nid.c_str());
    wl_webos_shell_surface_set_property(shell_surface, "displayAffinity", "0");
    wl_webos_shell_surface_set_property(shell_surface, "_WEBOS_APPID", g_nid.c_str());
    wl_webos_shell_surface_set_property(shell_surface, "_WEBOS_WINDOW_TYPE", "_WEBOS_WINDOW_TYPE_OVERLAY");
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
    int flushed = wl_display_flush(dpy);
    logmsg("tvcast: surface committed + flushed (%d)\n", flushed);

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
    if (!LSCall(ls, "luna://com.webos.service.applicationManager/registerApp",
                "{}", register_cb, NULL, NULL, &lserr))
        logmsg("tvcast: LSCall registerApp: %s\n", lserr.message);
    logmsg("tvcast: registerApp sent (payload {})\n");

    /* 4) pump both event loops (Wayland + GLib/LS2) without starving either */
    int wl_fd = wl_display_get_fd(dpy);
    while (running) {
        while (wl_display_prepare_read(dpy) != 0) {
            if (wl_display_dispatch_pending(dpy) < 0) {
                logmsg("tvcast: dispatch_pending err=%d\n", wl_display_get_error(dpy));
                running = 0;
                break;
            }
        }
        if (!running) break;
        if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
            logmsg("tvcast: flush err=%d errno=%d\n", wl_display_get_error(dpy), errno);
            wl_display_cancel_read(dpy);
            break;
        }
        struct pollfd pfd = { wl_fd, POLLIN, 0 };
        int ret = poll(&pfd, 1, 16);
        if (ret > 0) {
            if (wl_display_read_events(dpy) < 0) {
                logmsg("tvcast: read_events err=%d errno=%d\n", wl_display_get_error(dpy), errno);
                break;
            }
        } else {
            wl_display_cancel_read(dpy);
            if (ret < 0 && errno != EINTR) {
                logmsg("tvcast: poll err errno=%d\n", errno);
                break;
            }
        }
        if (wl_display_dispatch_pending(dpy) < 0) {
            logmsg("tvcast: dispatch_pending2 err=%d\n", wl_display_get_error(dpy));
            break;
        }

        while (g_main_context_iteration(NULL, FALSE)) {}
    }
    logmsg("tvcast: exiting (wl_err=%d)\n", wl_display_get_error(dpy));
    return 0;
}
