// A stand-in game for the end-to-end tests: logs the input it receives.
// usage: testclient LOG [lock] [fullscreen WxH] [copy TEXT | paste] [stubborn]
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
  FILE* f = fopen(argv[1], "w");
  if (!f || !SDL_Init(SDL_INIT_VIDEO)) return 1;
  setvbuf(f, NULL, _IOLBF, 0);
  SDL_Window* w = SDL_CreateWindow("testclient", 640, 480, SDL_WINDOW_RESIZABLE);
  SDL_Renderer* r = SDL_CreateRenderer(w, NULL);
  if (!w || !r) return 1;
  SDL_StartTextInput(w);
  fprintf(f, "driver %s\n", SDL_GetCurrentVideoDriver());
  const char *copy = NULL;
  int paste = 0, stubborn = 0, frames = 0;
  for (int i = 2; i < argc; ++i) {
    if (!strcmp(argv[i], "lock")) SDL_SetWindowRelativeMouseMode(w, true);
    else if (!strcmp(argv[i], "paste")) paste = 1;
    else if (!strcmp(argv[i], "stubborn")) stubborn = 1;  // like an app asking about unsaved work
    else if (!strcmp(argv[i], "copy") && i + 1 < argc) copy = argv[++i];
    else if (!strcmp(argv[i], "fullscreen") && i + 1 < argc) {
      int mw = 0, mh = 0;
      SDL_DisplayMode m;
      sscanf(argv[++i], "%dx%d", &mw, &mh);
      if (SDL_GetClosestFullscreenDisplayMode(SDL_GetPrimaryDisplay(), mw, mh, 0, false, &m)) SDL_SetWindowFullscreenMode(w, &m);
      SDL_SetWindowFullscreen(w, true);
    }
  }
  for (SDL_Event e;;) {
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT && !stubborn) { fprintf(f, "quit\n"); return 0; }
      if (e.type == SDL_EVENT_TEXT_INPUT) fprintf(f, "text %s\n", e.text.text);
      if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) fprintf(f, "focus 1\n");
      if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) fprintf(f, "focus 0\n");
      if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) fprintf(f, "size %dx%d\n", e.window.data1, e.window.data2);
      if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) fprintf(f, "button %d %.0f %.0f\n", e.button.button, e.button.x, e.button.y);
      if (e.type == SDL_EVENT_MOUSE_MOTION && SDL_GetWindowRelativeMouseMode(w)) fprintf(f, "rel %.0f %.0f\n", e.motion.xrel, e.motion.yrel);
      if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
        fprintf(f, "key %s\n", SDL_GetKeyName(e.key.key));
        if (copy && e.key.key == SDLK_C) SDL_SetClipboardText(copy), SDL_SetPrimarySelectionText(copy);
        if (paste && e.key.key == SDLK_V) { char* t = SDL_GetClipboardText(); fprintf(f, "paste %s\n", t); SDL_free(t); t = SDL_GetPrimarySelectionText(); fprintf(f, "primary %s\n", t); SDL_free(t); }
      }
    }
    SDL_SetRenderDrawColor(r, (Uint8)(frames++ & 255), 90, 160, 255);
    SDL_RenderClear(r);
    SDL_RenderPresent(r);
    SDL_Delay(8);
  }
}
