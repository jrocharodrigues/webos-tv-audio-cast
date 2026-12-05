/* tvcast-overlay — native transparent overlay (v2, WIP)
 * Milestone 1: LSM::Connector (LG's official client library) + SAM handshake.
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
#include "lsm-connector.h"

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

static struct wl_shm *shm;
static struct wl_buffer *buffer;
static uint32_t *pixels;
static int running = 1;
static LSHandle *ls = NULL;

static void registry_global(void *d, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t version) {
    (void)d; (void)version;
    if (!strcmp(iface, wl_shm_interface.name))
        shm = (wl_shm *)wl_registry_bind(r, name, &wl_shm_interface, 1);
}
static const struct wl_registry_listener registry_listener = { registry_global, NULL };

static bool register_cb(LSHandle *h, LSMessage *msg, void *ctx) {
    (void)h; (void)ctx;
    logmsg("tvcast: registerNativeApp reply: %s\n", LSMessageGetPayload(msg));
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

static int create_shm_buffer(wl_display *dpy, int w, int h) {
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
    (void)dpy;
    return pixels ? 0 : -1;
}

int main(void) {
    logmsg("tvcast: start\n");
    if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/tmp/xdg", 1);
    if (!getenv("WAYLAND_DISPLAY")) setenv("WAYLAND_DISPLAY", "wayland-0", 1);

    /* 2) LSM Connector — the official window registration */
    logmsg("tvcast: before Connector ctor\n");
    LSM::Connector c;
    logmsg("tvcast: after Connector ctor\n");
    logmsg("tvcast: getDisplay=%p\n", (void *)c.getDisplay());
    logmsg("tvcast: getSurface=%p\n", (void *)c.getSurface());
    logmsg("tvcast: before attachSurface\n");
    logmsg("tvcast: LSM attachSurface=%d\n", (int)c.attachSurface());
    std::string pid = std::to_string((long)getpid());
    logmsg("tvcast: before registerID\n");
    bool reg = c.registerID(APPID, pid.c_str());
    logmsg("tvcast: LSM registerID(%s,%s)=%d\n", APPID, pid.c_str(), (int)reg);
    wl_display *dpy = c.getDisplay();
    wl_surface *surf = c.getSurface();
    logmsg("tvcast: LSM display=%p surface=%p\n", (void *)dpy, (void *)surf);
    if (!dpy) dpy = wl_display_connect(NULL);
    if (!dpy) { logmsg("tvcast: no wayland display\n"); return 1; }

    if (surf) {
        struct wl_registry *registry = wl_display_get_registry(dpy);
        wl_registry_add_listener(registry, &registry_listener, NULL);
        wl_display_roundtrip(dpy);
        if (!shm) logmsg("tvcast: no wl_shm\n");
        else if (create_shm_buffer(dpy, 1920, 1080) == 0) {
            for (int i = 0; i < 1920 * 1080; i++) pixels[i] = 0x00000000;
            for (int y = 400; y < 680; y++)
                for (int x = 660; x < 1260; x++)
                    pixels[y * 1920 + x] = 0xFF151C26;
            wl_surface_attach(surf, buffer, 0, 0);
            wl_surface_damage(surf, 0, 0, 1920, 1080);
            wl_surface_commit(surf);
            logmsg("tvcast: surface committed\n");
        }
    }

    /* 1) SAM handshake */
    LSError lserr;
    LSErrorInit(&lserr);
    if (!LSRegister(APPID, &ls, &lserr)) {
        logmsg("tvcast: LSRegister: %s\n", lserr.message);
        return 1;
    }
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    if (!LSGmainAttach(ls, loop, &lserr))
        logmsg("tvcast: LSGmainAttach: %s\n", lserr.message);
    LSMethod methods[] = { { "", main_cb, static_cast<LSMethodFlags>(0) }, { "launch", main_cb, static_cast<LSMethodFlags>(0) },
                           { "relaunch", main_cb, static_cast<LSMethodFlags>(0) }, { NULL, NULL, static_cast<LSMethodFlags>(0) } };
    if (!LSRegisterCategory(ls, "/", methods, NULL, NULL, &lserr))
        logmsg("tvcast: LSRegisterCategory: %s\n", lserr.message);
    if (!LSCall(ls, "luna://com.webos.service.applicationManager/registerNativeApp",
                "{}", register_cb, NULL, NULL, &lserr))
        logmsg("tvcast: LSCall registerNativeApp: %s\n", lserr.message);
    logmsg("tvcast: registered with SAM\n");

    /* 3) pump both event loops */
    while (running) {
        if (wl_display_dispatch_pending(dpy) < 0) break;
        g_main_context_iteration(NULL, FALSE);
        usleep(16000);
    }
    logmsg("tvcast: exiting\n");
    return 0;
}
