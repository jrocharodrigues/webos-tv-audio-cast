/* tvcast-overlay — native transparent interactive overlay (v2, WIP).
 *
 * Milestone 1: a floating SDL window that proves (a) alpha compositing and
 * (b) key delivery on this firmware. The cast logic already lives in the
 * helper HTTP API (http://127.0.0.1:8081/api/...); this process only needs
 * to render the dialog and translate keys into API calls once M1 passes.
 */
#include <SDL2/SDL.h>
#include <stdio.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    /* 1920x1080, borderless, requesting an alpha-composited surface */
    SDL_Window *win = SDL_CreateWindow(
        "tvcast-overlay", 0, 0, 1920, 1080,
        SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_OPENGL);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    /* milestone-1 proof: clear transparent, draw one solid card */
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    SDL_Rect card = { 660, 400, 600, 280 };
    SDL_SetRenderDrawColor(ren, 21, 28, 38, 255);
    SDL_RenderFillRect(ren, &card);
    SDL_RenderPresent(ren);

    int running = 1;
    SDL_Event ev;
    while (running) {
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = 0;
            if (ev.type == SDL_KEYDOWN) {
                fprintf(stderr, "key: scancode=%d sym=%d\n",
                        ev.key.keysym.scancode, ev.key.keysym.sym);
                if (ev.key.keysym.sym == SDLK_ESCAPE) running = 0;
            }
        }
        SDL_Delay(16);
    }
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
