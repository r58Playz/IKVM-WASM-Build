// mcsim.c - a stand-in for Minecraft's client thread, for testing the SDL3 / GLFW-on-SDL3 / wink stack.
//
// Like the game, the render thread is a pthread that loops forever and never returns to the JavaScript event loop:
// input has to reach it through SDL's task queue, and frames through wink's remote mode. Modes (argv[1]):
//   sdl     SDL3 directly, OpenGL 3.3 core (Minecraft 26.3+ through org.lwjgl.sdl)
//   glfw    GLFW on SDL3 (Minecraft 1.13-26.2 through org.lwjgl.glfw)
//   vulkan  SDL3 + Vulkan on wink's wvk (Minecraft 26.3+ --graphicsBackend vulkan)
#include "mcsim.h"

#include <emscripten/emscripten.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

mcsim_stats g_stats;

void mcsim_note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_stats.note, sizeof(g_stats.note), fmt, ap);
    va_end(ap);
    printf("[mcsim] %s\n", g_stats.note);
}

void mcsim_append_text(const char *utf8)
{
    size_t len = strlen(g_stats.text), add = strlen(utf8);
    if (len + add >= sizeof(g_stats.text)) {
        memmove(g_stats.text, g_stats.text + add, len - add + 1 > 0 ? len - add + 1 : 0);
        len = strlen(g_stats.text);
    }
    if (len + add < sizeof(g_stats.text)) {
        memcpy(g_stats.text + len, utf8, add + 1);
    }
}

double mcsim_now(void)
{
    return emscripten_get_now() / 1000.0;
}

// The page polls this from the main thread (racy reads of plain counters are fine for a status line).
EMSCRIPTEN_KEEPALIVE const char *mcsim_status(void)
{
    static char buf[2304];
    snprintf(buf, sizeof(buf),
             "{\"mode\":\"%s\",\"frames\":%u,\"fps\":%d,\"keysDown\":%u,\"keysUp\":%u,\"texts\":%u,\"motions\":%u,"
             "\"buttons\":%u,\"wheels\":%u,\"resizes\":%u,\"focusChanges\":%u,\"timerTicks\":%u,\"clipboardEvents\":%u,"
             "\"width\":%d,\"height\":%d,\"winWidth\":%d,\"winHeight\":%d,\"relative\":%d,\"fullscreen\":%d,\"focused\":%d,"
             "\"mouse\":[%.3f,%.3f],\"rel\":[%.1f,%.1f],\"wheelY\":%.2f,\"probe\":\"%08x\",\"lastKey\":\"%s\",\"glVersion\":\"%s\","
             "\"note\":\"%s\",\"perf\":\"%s\"}",
             g_stats.mode ? g_stats.mode : "", g_stats.frames, g_stats.fps, g_stats.keys_down, g_stats.keys_up, g_stats.texts,
             g_stats.motions, g_stats.buttons, g_stats.wheels, g_stats.resizes, g_stats.focus_changes, g_stats.timer_ticks,
             g_stats.clipboard_events, g_stats.width, g_stats.height, g_stats.win_width, g_stats.win_height, g_stats.relative,
             g_stats.fullscreen, g_stats.focused, g_stats.mouse_x, g_stats.mouse_y, g_stats.rel_x, g_stats.rel_y, g_stats.wheel_y,
             g_stats.probe, g_stats.last_key, g_stats.gl_version, g_stats.note, g_stats.perf);
    return buf;
}

// Text and clipboard may hold anything: the page reads them separately, unescaped.
EMSCRIPTEN_KEEPALIVE const char *mcsim_text(void) { return g_stats.text; }
EMSCRIPTEN_KEEPALIVE const char *mcsim_clipboard(void) { return g_stats.clipboard; }

#ifndef MCSIM_HAVE_GLFW
void *mcsim_game_glfw(void *arg)
{
    mcsim_note("built without GLFW");
    return NULL;
}
#endif
#ifndef MCSIM_HAVE_VULKAN
void *mcsim_game_vulkan(void *arg)
{
    mcsim_note("built without Vulkan");
    return NULL;
}
#endif

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "sdl";
    void *(*entry)(void *) = mcsim_game_sdl;
    if (strcmp(mode, "glfw") == 0) {
        entry = mcsim_game_glfw;
    } else if (strcmp(mode, "vulkan") == 0) {
        entry = mcsim_game_vulkan;
    } else {
        mode = "sdl";
    }
    g_stats.mode = mode;
    static int extra[2] = { 0, 0 };
    if (argc > 2) {
        extra[0] = atoi(argv[2]);
    }
    if (argc > 3) {
        extra[1] = atoi(argv[3]);
    }
    printf("[mcsim] starting the game thread (%s)\n", mode);

    // The game thread: a big stack, like the .NET deputy thread IKVM runs Minecraft on.
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8 * 1024 * 1024);
    pthread_t thread;
    if (pthread_create(&thread, &attr, entry, extra) != 0) {
        printf("[mcsim] pthread_create failed\n");
        return 1;
    }
    pthread_detach(thread);
    // The main thread returns to its event loop: wink's runner and every DOM event need it there.
    return 0;
}
