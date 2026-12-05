/* tvcast-overlay — native transparent interactive overlay (v2, WIP)
 * Milestone 1: raw Wayland client — transparent fullscreen surface with one
 * opaque card, raw keyboard codes on stderr. Proves LSM composites our
 * surface (alpha) and delivers keys.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <wayland-client.h>

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shell *shell;
static struct wl_shm *shm;
static struct wl_surface *surface;
static struct wl_shell_surface *shell_surface;
static struct wl_buffer *buffer;
static uint32_t *pixels;
static int running = 1;

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(iface, wl_compositor_interface.name))
        compositor = wl_registry_bind(r, name, &wl_compositor_interface, 1);
    else if (!strcmp(iface, wl_shell_interface.name))
        shell = wl_registry_bind(r, name, &wl_shell_interface, 1);
    else if (!strcmp(iface, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
}
static const struct wl_registry_listener registry_listener = { registry_global, NULL };

static void keyboard_key(void *data, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state) {
    (void)data; (void)kb; (void)serial; (void)time;
    fprintf(stderr, "key: code=%u state=%u\n", key, state);
    /* evdev: 103 up 108 down 105 left 106 right 28 enter 158 back 1 esc */
    if (state && (key == 158 || key == 1)) running = 0;
}
static const struct wl_keyboard_listener keyboard_listener = { keyboard_key, NULL, NULL, NULL, NULL, NULL };

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    (void)data;
    if (caps & WL_SEAT_CAPABILITY_KEYBOARD) {
        struct wl_keyboard *kb = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(kb, &keyboard_listener, NULL);
    }
}
static const struct wl_seat_listener seat_listener = { seat_capabilities, NULL };

static int create_shm_buffer(int w, int h) {
    int stride = w * 4, size = stride * h;
    int fd = shm_open("/tvcast-overlay", O_CREAT | O_RDWR, 0600);
    if (fd < 0) return -1;
    ftruncate(fd, size);
    pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    shm_unlink("/tvcast-overlay");
    close(fd);
    return pixels ? 0 : -1;
}

int main(void) {
    display = wl_display_connect(NULL);
    if (!display) { fprintf(stderr, "no wayland display\n"); return 1; }
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    if (!compositor || !shell || !shm) { fprintf(stderr, "missing globals\n"); return 1; }

    surface = wl_compositor_create_surface(compositor);
    shell_surface = wl_shell_get_shell_surface(shell, surface);
    wl_shell_surface_set_toplevel(shell_surface);
    wl_shell_surface_set_fullscreen(shell_surface,
        WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT, 0, NULL);

    struct wl_seat *seat = NULL;
    /* seat comes from registry too; grab it in a second pass below */
    wl_display_roundtrip(display);

    if (create_shm_buffer(1920, 1080) != 0) { fprintf(stderr, "shm failed\n"); return 1; }
    /* fully transparent, one opaque card in the middle */
    for (int i = 0; i < 1920 * 1080; i++) pixels[i] = 0x00000000;
    for (int y = 400; y < 680; y++)
        for (int x = 660; x < 1260; x++)
            pixels[y * 1920 + x] = 0xFF151C26;  /* ARGB: opaque #151C26 */
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 1920, 1080);
    wl_surface_commit(surface);

    while (running && wl_display_dispatch(display) != -1) { }
    fprintf(stderr, "exiting\n");
    return 0;
}
