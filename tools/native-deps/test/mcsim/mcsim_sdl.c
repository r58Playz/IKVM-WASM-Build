// mcsim_sdl.c - SDL3 used directly, the way Minecraft 26.3+ does through org.lwjgl.sdl.
#include "mcsim.h"
#include "mcsim_gl.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

// What LWJGL's GL.create() finds in "libGL.so.1": Minecraft checks it against SDL_GL_GetProcAddress.
extern SDL_FunctionPointer glXGetProcAddress(const unsigned char *name);
extern Uint32 SDL_Emscripten_GetFrameCount(void);

Uint32 timer_event;

static Uint32 SDLCALL on_timer(void *userdata, SDL_TimerID id, Uint32 interval)
{
    // From SDL's timer thread: wakes the game thread out of SDL_WaitEventTimeout.
    SDL_Event e;
    SDL_zero(e);
    e.type = timer_event;
    SDL_PushEvent(&e);
    return interval;
}

static void *get_proc(const char *name)
{
    return (void *)SDL_GL_GetProcAddress(name);
}

void mcsim_sdl_handle_event(SDL_Window *window, const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        const bool down = e->type == SDL_EVENT_KEY_DOWN;
        if (down) {
            ++g_stats.keys_down;
        } else {
            ++g_stats.keys_up;
        }
        snprintf(g_stats.last_key, sizeof(g_stats.last_key), "%s%s", SDL_GetScancodeName(e->key.scancode), e->key.repeat ? "(r)" : "");
        printf("[mcsim] key %s %s mod=0x%x%s\n", down ? "down" : "up", SDL_GetScancodeName(e->key.scancode), e->key.mod, e->key.repeat ? " repeat" : "");
        if (!down || e->key.repeat) {
            break;
        }
        const bool ctrl = (e->key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
        if (e->key.scancode == SDL_SCANCODE_ESCAPE) {
            SDL_SetWindowRelativeMouseMode(window, false);
            mcsim_note("released the mouse");
        } else if (e->key.scancode == SDL_SCANCODE_F11) {
            const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
            if (!SDL_SetWindowFullscreen(window, !fs)) {
                mcsim_note("SDL_SetWindowFullscreen: %s", SDL_GetError());
            }
        } else if (ctrl && e->key.scancode == SDL_SCANCODE_V) {
            char *clip = SDL_GetClipboardText();
            snprintf(g_stats.clipboard, sizeof(g_stats.clipboard), "%s", clip ? clip : "");
            mcsim_note("Ctrl+V: clipboard has %d bytes", clip ? (int)strlen(clip) : -1);
            SDL_free(clip);
        } else if (ctrl && e->key.scancode == SDL_SCANCODE_C) {
            char text[64];
            snprintf(text, sizeof(text), "mcsim frame %u", g_stats.frames);
            SDL_SetClipboardText(text);
            mcsim_note("Ctrl+C: copied '%s'", text);
        } else if (e->key.scancode == SDL_SCANCODE_F7) {
            const SDL_MessageBoxButtonData buttons[] = {
                { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Yes" },
                { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "No" },
            };
            const SDL_MessageBoxData data = { SDL_MESSAGEBOX_INFORMATION, window, "mcsim", "The game thread is blocked on this dialog.", 2, buttons, NULL };
            int id = -1;
            SDL_ShowMessageBox(&data, &id);
            mcsim_note("message box answered %d", id);
        } else if (e->key.scancode == SDL_SCANCODE_F8 && p_glReadPixels) {
            g_stats.probe = mcsim_gl_probe(g_stats.width, g_stats.height);
            mcsim_note("probe %08x", g_stats.probe);
        }
        break;
    }
    case SDL_EVENT_TEXT_INPUT:
        ++g_stats.texts;
        mcsim_append_text(e->text.text);
        printf("[mcsim] text '%s'\n", e->text.text);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        ++g_stats.motions;
        if (SDL_GetWindowRelativeMouseMode(window)) {
            g_stats.rel_x += e->motion.xrel;
            g_stats.rel_y += e->motion.yrel;
            g_stats.mouse_x = SDL_clamp(g_stats.mouse_x + e->motion.xrel / 400.0f, -1.0f, 1.0f);
            g_stats.mouse_y = SDL_clamp(g_stats.mouse_y - e->motion.yrel / 400.0f, -1.0f, 1.0f);
        } else if (g_stats.win_width > 0 && g_stats.win_height > 0) {
            g_stats.mouse_x = e->motion.x / g_stats.win_width * 2.0f - 1.0f;
            g_stats.mouse_y = 1.0f - e->motion.y / g_stats.win_height * 2.0f;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        ++g_stats.buttons;
        printf("[mcsim] button %d %s at %.1f,%.1f\n", e->button.button, e->button.down ? "down" : "up", e->button.x, e->button.y);
        if (e->button.down && e->button.button == SDL_BUTTON_LEFT && !SDL_GetWindowRelativeMouseMode(window)) {
            // Minecraft grabs the mouse when you click into the world.
            if (!SDL_SetWindowRelativeMouseMode(window, true)) {
                mcsim_note("SDL_SetWindowRelativeMouseMode: %s", SDL_GetError());
            } else {
                mcsim_note("grabbed the mouse");
            }
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        ++g_stats.wheels;
        g_stats.wheel_y += e->wheel.y;
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_RESIZED:
        ++g_stats.resizes;
        SDL_GetWindowSizeInPixels(window, &g_stats.width, &g_stats.height);
        SDL_GetWindowSize(window, &g_stats.win_width, &g_stats.win_height);
        printf("[mcsim] resized: window %dx%d, pixels %dx%d\n", g_stats.win_width, g_stats.win_height, g_stats.width, g_stats.height);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        ++g_stats.focus_changes;
        g_stats.focused = e->type == SDL_EVENT_WINDOW_FOCUS_GAINED;
        printf("[mcsim] focus %s\n", g_stats.focused ? "gained" : "lost");
        break;
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        g_stats.fullscreen = e->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
        mcsim_note("fullscreen %s", g_stats.fullscreen ? "on" : "off");
        break;
    case SDL_EVENT_CLIPBOARD_UPDATE:
        ++g_stats.clipboard_events;
        break;
    default:
        if (e->type == timer_event) {
            ++g_stats.timer_ticks;
        }
        break;
    }
}

void *mcsim_game_sdl(void *arg)
{
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#document");
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_CANVAS_SELECTOR, "#canvas");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        mcsim_note("SDL_Init: %s", SDL_GetError());
        return NULL;
    }
    printf("[mcsim] SDL %d.%d.%d, video driver %s\n", SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
           SDL_VERSIONNUM_MICRO(SDL_GetVersion()), SDL_GetCurrentVideoDriver());
    timer_event = SDL_RegisterEvents(1);

    // Minecraft 26.x asks for OpenGL 3.3 core, forward compatible.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window *window = SDL_CreateWindow("mcsim (SDL3)", 854, 480, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        mcsim_note("SDL_CreateWindow: %s", SDL_GetError());
        return NULL;
    }
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) {
        mcsim_note("SDL_GL_CreateContext: %s", SDL_GetError());
        return NULL;
    }
    if (!SDL_GL_MakeCurrent(window, context)) {
        mcsim_note("SDL_GL_MakeCurrent: %s", SDL_GetError());
        return NULL;
    }
    if (mcsim_gl_load(get_proc) != 0 || !mcsim_gl_init()) {
        mcsim_note("GL setup failed");
        return NULL;
    }
    snprintf(g_stats.gl_version, sizeof(g_stats.gl_version), "%s", (const char *)p_glGetString(GL_VERSION));
    if ((void *)SDL_GL_GetProcAddress("glClear") != (void *)glXGetProcAddress((const unsigned char *)"glClear")) {
        mcsim_note("SDL_GL_GetProcAddress and glXGetProcAddress disagree");
    }
    SDL_GL_SetSwapInterval(1);
    SDL_StartTextInput(window);
    SDL_AddTimer(1000, on_timer, NULL);

    SDL_GetWindowSizeInPixels(window, &g_stats.width, &g_stats.height);
    SDL_GetWindowSize(window, &g_stats.win_width, &g_stats.win_height);
    printf("[mcsim] window %dx%d, pixels %dx%d\n", g_stats.win_width, g_stats.win_height, g_stats.width, g_stats.height);

    const double start = mcsim_now();
    double last_second = start;
    uint32_t frames_at_second = 0;
    const double frame_time = 1.0 / 120.0; // a frame limiter, like Minecraft's, that sleeps in the event wait
    for (;;) {
        const double frame_start = mcsim_now();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            mcsim_sdl_handle_event(window, &e);
        }
        g_stats.relative = SDL_GetWindowRelativeMouseMode(window);

        const float tint = g_stats.texts ? 0.15f * (float)(g_stats.texts % 4) : 0.0f;
        mcsim_gl_frame(g_stats.width, g_stats.height, (float)(frame_start - start), g_stats.mouse_x, g_stats.mouse_y, tint);
        SDL_GL_SwapWindow(window);
        ++g_stats.frames;

        const double now = mcsim_now();
        if (now - last_second >= 1.0) {
            g_stats.fps = (int)(g_stats.frames - frames_at_second);
            frames_at_second = g_stats.frames;
            last_second = now;
            g_stats.probe = mcsim_gl_probe(g_stats.width, g_stats.height);
            printf("[mcsim] fps %d frames %u (presented %u) probe %08x\n", g_stats.fps, g_stats.frames, SDL_Emscripten_GetFrameCount(), g_stats.probe);
        }
        const double left = frame_time - (mcsim_now() - frame_start);
        if (left >= 0.001) {
            // the public API, in milliseconds: what LWJGL's org.lwjgl.sdl exposes
            SDL_WaitEventTimeout(NULL, (Sint32)(left * 1000.0));
        }
    }
    return NULL;
}
