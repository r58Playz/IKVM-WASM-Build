// mcsim.h - shared state between mcsim's windowing front ends and the page.
#ifndef MCSIM_H
#define MCSIM_H

#include <stdint.h>

typedef struct mcsim_stats {
    const char *mode;
    uint32_t frames;
    uint32_t keys_down, keys_up, texts, motions, buttons, wheels, resizes, focus_changes, timer_ticks, clipboard_events;
    int width, height;          // framebuffer, pixels
    int win_width, win_height;  // window, logical
    int relative;
    int fullscreen;
    int focused;
    float mouse_x, mouse_y;     // -1..1, what the triangle follows
    double rel_x, rel_y;        // accumulated relative motion
    double wheel_y;
    uint32_t probe;             // centre pixel, 0xRRGGBBAA
    int fps;
    char last_key[32];
    char text[128];
    char clipboard[128];
    char gl_version[128];
    char note[160];
    char perf[160];             // the Vulkan mode's timing line
} mcsim_stats;

extern mcsim_stats g_stats;

void mcsim_note(const char *fmt, ...);
void mcsim_append_text(const char *utf8);
double mcsim_now(void);

void *mcsim_game_sdl(void *arg);
void *mcsim_game_glfw(void *arg);
void *mcsim_game_vulkan(void *arg);

#endif
