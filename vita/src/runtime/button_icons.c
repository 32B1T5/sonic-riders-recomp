/* The PS Vita's own buttons in place of the GameCube's: painted over the game's sheets once, when one is decoded, so
 * drawing costs nothing more. A sheet is known by the hash of its bytes; a changed one keeps its own pictures.
 * A = Cross, B = Circle, Y = Triangle (vita/src/input_vita.c). On the PC only with SR_VITAICONS=1; 0 turns them off. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "button_icons.h"

uint64_t texpack_xxh64(const uint8_t* p, size_t len);

static const struct { uint64_t hash; uint16_t w, h, x, y, iw, ih; const unsigned char* rgba; } k_icons[] = {
    {0x585837ce16d8abc6ull, 512, 128, 1, 1, 22, 20, k_menu_cross},        /* the menus' top bar: A Select */
    {0x585837ce16d8abc6ull, 512, 128, 1, 23, 22, 20, k_menu_circle},      /* B Back */
    {0xaf289750027e9b53ull, 256, 128, 2, 92, 18, 17, k_entry_cross},      /* Player Entry: Press A */
    {0xaf289750027e9b53ull, 256, 128, 2, 110, 18, 17, k_entry_triangle},  /* Y Information */
    {0x6e2a2924575e9af0ull, 512, 512, 426, 0, 25, 25, k_hud_circle},      /* the race: B under BOOST */
};

void button_icons(uint8_t* rgba, uint32_t w, uint32_t h, const uint8_t* src, uint32_t size) {
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("SR_VITAICONS");
#if defined(__vita__)
        on = !(e && atoi(e) == 0);
#else
        on = e && atoi(e);
#endif
    }
    uint64_t hash = 0;
    for (unsigned i = 0; on && i < sizeof k_icons / sizeof *k_icons; i++) {
        if (k_icons[i].w != w || k_icons[i].h != h) continue;
        if (!hash) hash = texpack_xxh64(src, size);
        if (hash != k_icons[i].hash) continue;
        for (uint32_t y = 0; y < k_icons[i].ih; y++)
            memcpy(rgba + 4 * ((k_icons[i].y + y) * w + k_icons[i].x), k_icons[i].rgba + 4u * k_icons[i].iw * y, 4u * k_icons[i].iw);
    }
}
