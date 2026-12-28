/* The little of SDL2 that shared code asks for outside platform/host (menu.cpp). The Vita has no SDL and no keyboard. */
#pragma once
typedef struct SDL_Rect { int x, y, w, h; } SDL_Rect;
static inline void SDL_StartTextInput(void) {}
static inline void SDL_StopTextInput(void) {}
static inline void SDL_SetTextInputRect(const SDL_Rect* r) { (void)r; }
static inline int SDL_OpenURL(const char* url) { (void)url; return -1; }
