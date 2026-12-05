/* tvcast-overlay — SDL/webOS native overlay (v2, WIP)
 * Milestone 1: SAM registration + SDL window + keys + transparent exported
 * window creation. Prints progress to stderr (captured in /var/log/messages).
 */
#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>
#include <stdio.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    SDL_SetHint(SDL_HINT_WEBOS_REGISTER_APP, "true");
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_BACK, "true");
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_EXIT, "true");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("tvcast-overlay", 0, 0, 1920, 1080,
                                       SDL_WINDOW_OPENGL);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    fprintf(stderr, "tvcast: window ok, renderer=%s\n", ren ? "yes" : SDL_GetError());

    /* transparent exported window — the WAM-overlay mechanism */
    const char *exp = SDL_webOSCreateExportedWindow(SDL_WEBOS_EXPORED_WINDOW_TYPE_TRANSPARENT);
    fprintf(stderr, "tvcast: exported=%s\n", exp ? exp : "NULL");
    if (exp) {
        SDL_webOSExportedSetProperty(exp, "_WEBOS_WINDOW_TYPE", "_WEBOS_WINDOW_TYPE_FLOATING");
        SDL_Rect src = {0, 0, 1920, 1080}, dst = {0, 0, 1920, 1080};
        fprintf(stderr, "tvcast: setExported=%d\n",
                SDL_webOSSetExportedWindow(exp, &src, &dst));
    }

    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_Rect card = {660, 400, 600, 280};
    SDL_SetRenderDrawColor(ren, 21, 28, 38, 255);
    SDL_RenderFillRect(ren, &card);
    SDL_RenderPresent(ren);

    int running = 1;
    SDL_Event ev;
    while (running) {
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = 0;
            if (ev.type == SDL_KEYDOWN) {
                fprintf(stderr, "tvcast: key scancode=%d sym=%d\n",
                        ev.key.keysym.scancode, ev.key.keysym.sym);
                if (ev.key.keysym.scancode == SDL_WEBOS_SCANCODE_BACK ||
                    ev.key.keysym.sym == SDLK_ESCAPE) running = 0;
            }
        }
        SDL_Delay(16);
    }
    fprintf(stderr, "tvcast: exiting\n");
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
