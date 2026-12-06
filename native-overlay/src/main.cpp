/* webos-tvcast-overlay — native transparent cast picker overlay for LG webOS */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <string>
#include <algorithm>
#include <wayland-client.h>
#include <glib.h>
#include <luna-service2/lunaservice.h>
#include "webos-shell-client-protocol.h"
#include "http_api.h"
#include "ui_render.h"

#define APPID "com.impecabel.webostvcast"
#define LOGF "/tmp/webos-tvcast-overlay.log"
#define WIDTH 1920
#define HEIGHT 1080
#define IDLE_TIMEOUT_MS 20000LL

static void logmsg(const char *fmt, ...) {
    FILE *f = fopen(LOGF, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static long long now_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_surface *surface;
static struct wl_webos_shell *webos_shell;
static struct wl_webos_shell_surface *shell_surface;
static struct wl_shell *wl_shell_legacy;
static struct wl_shell_surface *legacy_shell_surface;
static struct wl_buffer *buffer;
static uint32_t *pixels;
static int running = 1;
static bool dirty = true;
static LSHandle *ls = NULL;

static UiState g_ui;
static long long g_optimistic_until = 0;
static long long g_last_activity_ms = 0;
static double g_ptr_x = 0, g_ptr_y = 0;
static bool g_helper_start_tried = false;

static void touch_activity() {
    g_last_activity_ms = now_ms();
}

static void set_toast(const std::string &msg, long long ttl_ms = 4000) {
    g_ui.toast = msg;
    g_ui.toast_until = msg.empty() ? 0 : (now_ms() + ttl_ms);
}

static void focus_current_target_in_list() {
    if (g_ui.targets.empty()) { g_ui.focus_index = 0; return; }
    int t_idx = 0;
    if (!g_ui.current_target.empty()) {
        for (int i = 0; i < (int)g_ui.targets.size(); i++) {
            if (g_ui.targets[i].name == g_ui.current_target) { t_idx = i; break; }
        }
    }
    const int max_vis = 5;
    if (t_idx >= max_vis) {
        g_ui.scroll_offset = std::min(t_idx - max_vis + 1, std::max(0, (int)g_ui.targets.size() - max_vis));
    } else {
        g_ui.scroll_offset = 0;
    }
    /* items[0] is ACT_SCAN, items[1 + (t_idx - scroll_offset)] is the target row */
    g_ui.focus_index = 1 + (t_idx - g_ui.scroll_offset);
}

static void activate_focused_item() {
    if (g_ui.focus_index < 0 || g_ui.focus_index >= (int)g_ui.items.size()) return;
    const FocusItem &it = g_ui.items[g_ui.focus_index];
    switch (it.action) {
        case ACT_SCAN:
            g_ui.scanning = true;
            set_toast("Rescanning Cast devices...", 10000);
            api_fetch_targets(true);
            dirty = true;
            break;
        case ACT_TARGET:
            if (it.target_idx >= 0 && it.target_idx < (int)g_ui.targets.size()) {
                const std::string &name = g_ui.targets[it.target_idx].name;
                set_toast("Casting to " + name + "...", 15000);
                g_ui.current_target = name;
                api_cast_to(name, g_ui.playing);
                dirty = true;
            }
            break;
        case ACT_TOGGLE:
            if (g_ui.current_target.empty()) {
                set_toast("Pick a cast target above");
            } else {
                set_toast(g_ui.playing ? "Stopping..." : ("Starting on " + g_ui.current_target + "..."), 15000);
                api_toggle_play(g_ui.playing);
            }
            dirty = true;
            break;
        case ACT_VOL_DOWN:
        case ACT_VOL_UP: {
            double cur = g_ui.status.has_volume ? g_ui.status.volume : 0.4;
            double v = cur + (it.action == ACT_VOL_UP ? 0.1 : -0.1);
            v = std::min(1.0, std::max(0.0, round(v * 10.0) / 10.0));
            g_ui.status.volume = v;
            g_ui.status.has_volume = true;
            api_set_volume(v);
            dirty = true;
            break;
        }
        case ACT_MUTE: {
            bool target_mute = !g_ui.status.muted;
            g_ui.status.muted = target_mute;
            api_set_mute(target_mute);
            dirty = true;
            break;
        }
    }
}

static void move_focus(int delta) {
    int n_items = (int)g_ui.items.size();
    if (n_items == 0) return;

    /* Handle scrolling inside the target list seamlessly */
    if (g_ui.focus_index >= 0 && g_ui.focus_index < n_items &&
        g_ui.items[g_ui.focus_index].action == ACT_TARGET) {
        int cur_t = g_ui.items[g_ui.focus_index].target_idx;
        int n_t = (int)g_ui.targets.size();
        const int max_vis = 5;
        if (delta > 0 && cur_t < n_t - 1 &&
            g_ui.focus_index + 1 < n_items &&
            g_ui.items[g_ui.focus_index + 1].action != ACT_TARGET) {
            /* At bottom of visible window, more targets below */
            g_ui.scroll_offset++;
            dirty = true;
            return;
        }
        if (delta < 0 && cur_t > 0 &&
            g_ui.focus_index - 1 >= 0 &&
            g_ui.items[g_ui.focus_index - 1].action != ACT_TARGET) {
            /* At top of visible window, more targets above */
            g_ui.scroll_offset = std::max(0, g_ui.scroll_offset - 1);
            dirty = true;
            return;
        }
        if (delta > 0 && cur_t == n_t - 1 && n_t > max_vis && g_ui.scroll_offset > 0) {
            /* Move off last target onto controls */
            g_ui.focus_index = (g_ui.focus_index + 1) % n_items;
            dirty = true;
            return;
        }
    }

    g_ui.focus_index = (g_ui.focus_index + delta + n_items) % n_items;
    dirty = true;
}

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
    if (!state) return; /* key press only */
    touch_activity();
    logmsg("tvcast: key code=%u\n", key);
    switch (key) {
        case 103: /* KEY_UP */
        case 105: /* KEY_LEFT */
            move_focus(-1);
            break;
        case 108: /* KEY_DOWN */
        case 106: /* KEY_RIGHT */
            move_focus(1);
            break;
        case 28:  /* KEY_ENTER */
        case 96:  /* KEY_KPENTER */
        case 352: /* KEY_OK */
        case 353: /* KEY_SELECT */
            activate_focused_item();
            break;
        case 158: /* KEY_BACK */
        case 1:   /* KEY_ESC */
        case 174: /* KEY_EXIT */
            running = 0;
            break;
    }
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

static void pointer_enter(void *d, struct wl_pointer *p, uint32_t serial,
                          struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy) {
    (void)d; (void)p; (void)serial; (void)s;
    g_ptr_x = wl_fixed_to_double(sx);
    g_ptr_y = wl_fixed_to_double(sy);
}
static void pointer_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)p; (void)serial; (void)s;
}
static void pointer_motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)d; (void)p; (void)time;
    touch_activity();
    g_ptr_x = wl_fixed_to_double(sx);
    g_ptr_y = wl_fixed_to_double(sy);
    int hit = ui_hit_test(g_ui, g_ptr_x, g_ptr_y);
    if (hit >= 0 && hit != g_ui.focus_index) {
        g_ui.focus_index = hit;
        dirty = true;
    }
}
static void pointer_button(void *d, struct wl_pointer *p, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state) {
    (void)d; (void)p; (void)serial; (void)time;
    if (state && button == 272 /* BTN_LEFT */) {
        touch_activity();
        int hit = ui_hit_test(g_ui, g_ptr_x, g_ptr_y);
        if (hit >= 0) {
            g_ui.focus_index = hit;
            activate_focused_item();
        }
    }
}
static void pointer_axis(void *d, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t val) {
    (void)d; (void)p; (void)time; (void)axis;
    double v = wl_fixed_to_double(val);
    if (v != 0) touch_activity();
    if (v > 0 && g_ui.scroll_offset + 5 < (int)g_ui.targets.size()) {
        g_ui.scroll_offset++;
        dirty = true;
    } else if (v < 0 && g_ui.scroll_offset > 0) {
        g_ui.scroll_offset--;
        dirty = true;
    }
}
static const struct wl_pointer_listener pointer_listener = {
    pointer_enter, pointer_leave, pointer_motion, pointer_button, pointer_axis
};

static void legacy_ping(void *d, struct wl_shell_surface *s, uint32_t serial) {
    (void)d;
    wl_shell_surface_pong(s, serial);
}
static void legacy_configure(void *d, struct wl_shell_surface *s, uint32_t edges, int32_t w, int32_t h) {
    (void)d; (void)s; (void)edges; (void)w; (void)h;
}
static void legacy_popup_done(void *d, struct wl_shell_surface *s) {
    (void)d; (void)s;
}
static const struct wl_shell_surface_listener legacy_shell_listener = {
    legacy_ping, legacy_configure, legacy_popup_done
};

static void shell_state_changed(void *d, struct wl_webos_shell_surface *s, uint32_t state) {
    (void)d; (void)s;
    logmsg("tvcast: shell state_changed=%u\n", state);
}
static void shell_position_changed(void *d, struct wl_webos_shell_surface *s, int32_t x, int32_t y) {
    (void)d; (void)s; (void)x; (void)y;
}
static void shell_close(void *d, struct wl_webos_shell_surface *s) {
    (void)d; (void)s;
    logmsg("tvcast: shell close requested\n");
    running = 0;
}
static void shell_exposed(void *d, struct wl_webos_shell_surface *s, struct wl_array *rectangles) {
    (void)d; (void)s; (void)rectangles;
    dirty = true;
}
static void shell_state_about_to_change(void *d, struct wl_webos_shell_surface *s, uint32_t state) {
    (void)d; (void)s; (void)state;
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
    if (caps & WL_SEAT_CAPABILITY_POINTER) {
        struct wl_pointer *pt = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pt, &pointer_listener, NULL);
        logmsg("tvcast: pointer attached\n");
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *name) {
    (void)d; (void)s; (void)name;
}
static const struct wl_seat_listener seat_listener = { seat_capabilities, seat_name };

static void registry_global(void *d, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t version) {
    (void)d; (void)version;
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
static void registry_global_remove(void *d, struct wl_registry *r, uint32_t name) {
    (void)d; (void)r; (void)name;
}
static const struct wl_registry_listener registry_listener = { registry_global, registry_global_remove };

static int create_shm_buffer(int w, int h) {
    int stride = w * 4, size = stride * h;
    int fd = shm_open("/webos-tvcast-overlay", O_CREAT | O_RDWR, 0600);
    if (fd < 0) return -1;
    ftruncate(fd, size);
    pixels = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    shm_unlink("/webos-tvcast-overlay");
    close(fd);
    return pixels ? 0 : -1;
}

static void render_and_commit() {
    if (!pixels || !surface || !buffer) return;
    ui_render(pixels, WIDTH, HEIGHT, g_ui);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, WIDTH, HEIGHT);
    wl_surface_commit(surface);
    wl_display_flush(dpy);
    dirty = false;
}

static bool helper_exec_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    const char *p = LSMessageGetPayload(msg);
    logmsg("tvcast: hbchannel exec reply: %s\n", p ? p : "(null)");
    return true;
}

static void try_start_helper() {
    if (g_helper_start_tried || !ls) return;
    g_helper_start_tried = true;
    set_toast("Starting helper...", 10000);
    dirty = true;
    LSError err;
    LSErrorInit(&err);
    const char *payload =
        "{\"command\":\"sh /media/developer/apps/usr/palm/applications/"
        "com.impecabel.webostvcast/runtime/70-webos-tv-native-cast restart\"}";
    if (!LSCallOneReply(ls, "luna://org.webosbrew.hbchannel.service/exec",
                        payload, helper_exec_cb, NULL, NULL, &err)) {
        logmsg("tvcast: hbchannel exec call failed: %s\n", err.message);
        LSErrorFree(&err);
    }
}

static void handle_api_events() {
    std::vector<ApiEvent> evs;
    if (!api_poll_events(evs)) return;
    for (size_t i = 0; i < evs.size(); i++) {
        const ApiEvent &ev = evs[i];
        if (ev.kind == ApiEvent::STATUS_OK) {
            bool was_offline = !g_ui.status.valid;
            g_ui.status = ev.status;
            if (!ev.status.valid) {
                try_start_helper();
            } else {
                if (was_offline && g_ui.targets.empty()) {
                    g_ui.scanning = true;
                    api_fetch_targets(false);
                }
                if (g_ui.toast == "Starting helper..." || g_ui.toast == "Helper offline on :8081") {
                    set_toast("");
                }
            }
            if (now_ms() > g_optimistic_until) {
                g_ui.playing = (ev.status.state != "idle" &&
                                ev.status.state != "offline" &&
                                !ev.status.state.empty());
            }
        } else if (ev.kind == ApiEvent::TARGETS_OK) {
            bool first_load = g_ui.targets.empty();
            g_ui.scanning = false;
            g_ui.targets = ev.targets;
            if (!ev.current_target.empty()) g_ui.current_target = ev.current_target;
            if (!ev.message.empty()) set_toast(ev.message);
            else if (g_ui.toast == "Rescanning Cast devices...") set_toast("");
            if (first_load && !g_ui.targets.empty()) {
                focus_current_target_in_list();
            }
            touch_activity();
        } else if (ev.kind == ApiEvent::ACTION_OK) {
            touch_activity();
            if (!ev.current_target.empty()) g_ui.current_target = ev.current_target;
            if (ev.has_playing_hint) {
                g_ui.playing = ev.playing_hint;
                g_optimistic_until = now_ms() + 10000;
            }
            if (!ev.message.empty()) set_toast(ev.message);
        } else if (ev.kind == ApiEvent::ACTION_ERR) {
            if (!ev.message.empty()) set_toast(ev.message, 6000);
        }
        dirty = true;
    }
}

static bool register_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    const char *p = LSMessageGetPayload(msg);
    logmsg("tvcast: registerApp event: %s\n", p ? p : "(null)");
    if (p) {
        if (strstr(p, "\"event\":\"close\"")) {
            running = 0;
        } else if (strstr(p, "\"event\":\"relaunch\"")) {
            touch_activity();
            api_fetch_targets(false);
            dirty = true;
        }
    }
    return true;
}

static bool main_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    LSError err;
    LSErrorInit(&err);
    LSMessageRespond(msg, "{\"returnValue\":true}", &err);
    return true;
}

static std::string g_nid = APPID;

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '{') {
            std::string a = argv[i];
            size_t pos;
            if ((pos = a.find("\"nid\":")) != std::string::npos ||
                (pos = a.find("\"appId\":")) != std::string::npos) {
                size_t colon = a.find(':', pos);
                size_t s = a.find('"', colon + 1);
                size_t e = a.find('"', s + 1);
                if (s != std::string::npos && e != std::string::npos)
                    g_nid = a.substr(s + 1, e - s - 1);
            }
        }
    }
    logmsg("tvcast: start nid=%s\n", g_nid.c_str());
    if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/tmp/xdg", 1);
    if (!getenv("WAYLAND_DISPLAY")) setenv("WAYLAND_DISPLAY", "wayland-0", 1);

    /* 1) Wayland connect + globals */
    dpy = wl_display_connect(NULL);
    if (!dpy) { logmsg("tvcast: no wayland display\n"); return 1; }
    struct wl_registry *registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!compositor || !shm || !webos_shell) {
        logmsg("tvcast: missing globals\n");
        return 1;
    }

    /* 2) Surface via wl_shell + wl_webos_shell */
    surface = wl_compositor_create_surface(compositor);
    if (wl_shell_legacy) {
        legacy_shell_surface = wl_shell_get_shell_surface(wl_shell_legacy, surface);
        wl_shell_surface_add_listener(legacy_shell_surface, &legacy_shell_listener, NULL);
        wl_shell_surface_set_toplevel(legacy_shell_surface);
        wl_shell_surface_set_fullscreen(legacy_shell_surface,
            WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT, 0, NULL);
    }
    shell_surface = wl_webos_shell_get_shell_surface(webos_shell, surface);
    wl_webos_shell_surface_add_listener(shell_surface, &shell_surface_listener, NULL);
    wl_webos_shell_surface_set_property(shell_surface, "appId", g_nid.c_str());
    wl_webos_shell_surface_set_property(shell_surface, "displayAffinity", "0");
    wl_webos_shell_surface_set_property(shell_surface, "_WEBOS_APPID", g_nid.c_str());
    wl_webos_shell_surface_set_property(shell_surface, "_WEBOS_WINDOW_TYPE", "_WEBOS_WINDOW_TYPE_OVERLAY");
    wl_webos_shell_surface_set_state(shell_surface, 3 /* fullscreen */);
    wl_webos_shell_surface_set_key_mask(shell_surface, 0xFFFFFFFEu /* include BACK + EXIT */);
    if (seat) wl_seat_add_listener(seat, &seat_listener, NULL);
    wl_display_roundtrip(dpy);

    if (create_shm_buffer(WIDTH, HEIGHT) != 0) { logmsg("tvcast: shm failed\n"); return 1; }

    ui_init();
    api_init();
    touch_activity();
    render_and_commit();

    /* 3) SAM handshake */
    LSError lserr;
    LSErrorInit(&lserr);
    if (!LSRegister(g_nid.c_str(), &ls, &lserr)) {
        logmsg("tvcast: LSRegister: %s\n", lserr.message);
        return 1;
    }
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    LSGmainAttach(ls, loop, &lserr);
    LSMethod methods[] = {
        { "", main_cb, static_cast<LSMethodFlags>(0) },
        { "launch", main_cb, static_cast<LSMethodFlags>(0) },
        { "relaunch", main_cb, static_cast<LSMethodFlags>(0) },
        { NULL, NULL, static_cast<LSMethodFlags>(0) }
    };
    LSRegisterCategory(ls, "/", methods, NULL, NULL, &lserr);
    LSCall(ls, "luna://com.webos.service.applicationManager/registerApp",
           "{}", register_cb, NULL, NULL, &lserr);

    /* 4) Event loop: Wayland + GLib + API push events */
    int wl_fd = wl_display_get_fd(dpy);
    while (running) {
        while (wl_display_prepare_read(dpy) != 0) {
            if (wl_display_dispatch_pending(dpy) < 0) { running = 0; break; }
        }
        if (!running) break;
        if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(dpy);
            break;
        }
        struct pollfd pfd = { wl_fd, POLLIN, 0 };
        int ret = poll(&pfd, 1, 16);
        if (ret > 0) {
            if (wl_display_read_events(dpy) < 0) break;
        } else {
            wl_display_cancel_read(dpy);
            if (ret < 0 && errno != EINTR) break;
        }
        if (wl_display_dispatch_pending(dpy) < 0) break;

        while (g_main_context_iteration(NULL, FALSE)) {}
        handle_api_events();
        if (g_ui.toast_until > 0 && now_ms() > g_ui.toast_until) {
            set_toast("");
            dirty = true;
        }
        if (!g_ui.scanning && (now_ms() - g_last_activity_ms > IDLE_TIMEOUT_MS)) {
            logmsg("tvcast: idle timeout (%lldms)\n", IDLE_TIMEOUT_MS);
            running = 0;
        }
        if (dirty) render_and_commit();
    }

    logmsg("tvcast: exiting\n");
    api_shutdown();
    ui_shutdown();
    return 0;
}
