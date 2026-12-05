/* Minimal binding for LG's liblsm-connector (symbols recovered from the TV's
 * /usr/lib/liblsm-connector.so.1.0.0 via readelf). C++ ABI: namespace LSM. */
#pragma once
#include <wayland-client.h>

namespace Wayland {
namespace Foreign {
bool initialize();
wl_display *getDisplay();
wl_compositor *getCompositor();
wl_event_queue *getEventQueue();
void setCompositor(wl_compositor *);
void setWebosShell(void *);
void *getWebosShell();
void *getWebosForeign();
void setWebosForeign(void *);
void *getDisplayWrapper();
void flush();
void finalize();
bool hasError();
void createRegion(int, int, int, int);
void destroyRegion(wl_region *);
} // namespace Foreign
} // namespace Wayland

namespace LSM {
enum SurfaceAlignmentType { /* values unknown; not used yet */ };

class Connector {
public:
    Connector();
    ~Connector();

    bool registerID(const char *app_id, const char *pid);
    bool unregisterID();
    bool attachSurface();
    bool detachSurface();
    bool setPunchThrough();
    bool attachPunchThrough();
    bool detachPunchThrough();
    void setRenderingType(const char *type);
    bool setSurfaceAlignment(SurfaceAlignmentType type);

    void registerDstRectChanged(void (*cb)(void *, unsigned, unsigned), void *ctx);
    void registerSurfaceAttached(void (*cb)(void *, wl_surface *), void *ctx);
    void registerSurfaceDetached(void (*cb)(void *, wl_surface *), void *ctx);
    void registerPunchthroughAttached(void (*cb)(void *, const char *), void *ctx);
    void registerPunchthroughDetached(void (*cb)(void *, const char *), void *ctx);

    wl_display *getDisplay();
    wl_surface *getSurface();
};
} // namespace LSM
