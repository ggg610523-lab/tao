// Small diagnostic: create/show an SDL3 window on X11 and exit after 2 seconds.
#include <SDL3/SDL.h>
#include <stdio.h>

int main(void) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_Window* w = SDL_CreateWindow("probe", 320, 240,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS |
                                         SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_RESIZABLE);
    if (!w) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(w);
    if (!ctx) {
        fprintf(stderr, "GL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_MakeCurrent(w, ctx);
    SDL_GL_SetSwapInterval(1);
    fprintf(stderr, "created\n");
    SDL_ShowWindow(w);
    fprintf(stderr, "shown\n");
    for (int i = 0; i < 200; ++i) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
        }
        SDL_Delay(10);
    }
    SDL_DestroyWindow(w);
    SDL_Quit();
    return 0;
}
