// mcsim_glfw.c - GLFW the way Minecraft 1.13-26.2 uses it (com.mojang.blaze3d.platform.Window and friends), on
// GLFW's SDL3 platform.
#include "mcsim.h"
#include "mcsim_gl.h"

#include <GLFW/glfw3.h>
#include <stdio.h>
#include <string.h>

extern void *glXGetProcAddress(const unsigned char *name);
extern unsigned int SDL_Emscripten_GetFrameCount(void);

static int boot_errors;
static int booting = 1;
static int fullscreen;
static int saved_w = 854, saved_h = 480;

static void on_error(int code, const char *description)
{
    // Minecraft installs a callback that throws while the window is being created (Window.bootCrash)
    printf("[mcsim] GLFW error 0x%x: %s%s\n", code, description, booting ? " (during boot: Minecraft would crash)" : "");
    if (booting) {
        ++boot_errors;
    }
}

static void *get_proc(const char *name)
{
    return (void *)glfwGetProcAddress(name);
}

static void set_grab(GLFWwindow *window, int grab)
{
    if (grab) {
        glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        if (glfwRawMouseMotionSupported()) {
            glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        }
        mcsim_note("grabbed the mouse");
    } else {
        glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        // Minecraft puts the cursor back in the middle when it lets it go
        glfwSetCursorPos(window, g_stats.win_width / 2.0, g_stats.win_height / 2.0);
        mcsim_note("released the mouse");
    }
}

static void toggle_fullscreen(GLFWwindow *window)
{
    if (!fullscreen) {
        GLFWmonitor *monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : NULL;
        glfwGetWindowSize(window, &saved_w, &saved_h);
        if (mode) {
            glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
        }
    } else {
        glfwSetWindowMonitor(window, NULL, 0, 0, saved_w, saved_h, GLFW_DONT_CARE);
    }
    fullscreen = glfwGetWindowMonitor(window) != NULL;
    g_stats.fullscreen = fullscreen;
    mcsim_note("fullscreen %s", fullscreen ? "on" : "off");
}

static void on_key(GLFWwindow *window, int key, int scancode, int action, int mods)
{
    if (action == GLFW_RELEASE) {
        ++g_stats.keys_up;
    } else {
        ++g_stats.keys_down;
    }
    const char *name = glfwGetKeyName(key, scancode);
    snprintf(g_stats.last_key, sizeof(g_stats.last_key), "%d:%s%s", key, name ? name : "-", action == GLFW_REPEAT ? "(r)" : "");
    printf("[mcsim] key %d scancode %d %s mods 0x%x name %s\n", key, scancode,
           action == GLFW_PRESS ? "press" : action == GLFW_RELEASE ? "release" : "repeat", mods, name ? name : "(none)");
    if (action != GLFW_PRESS) {
        return;
    }
    const int ctrl = (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) != 0;
    if (key == GLFW_KEY_ESCAPE) {
        set_grab(window, 0);
    } else if (key == GLFW_KEY_F11) {
        toggle_fullscreen(window);
    } else if (ctrl && key == GLFW_KEY_V) {
        const char *clip = glfwGetClipboardString(window);
        snprintf(g_stats.clipboard, sizeof(g_stats.clipboard), "%s", clip ? clip : "");
        mcsim_note("Ctrl+V: clipboard has %d bytes", clip ? (int)strlen(clip) : -1);
    } else if (ctrl && key == GLFW_KEY_C) {
        char text[64];
        snprintf(text, sizeof(text), "mcsim glfw frame %u", g_stats.frames);
        glfwSetClipboardString(window, text);
        mcsim_note("Ctrl+C: copied '%s'", text);
    } else if (key == GLFW_KEY_F8) {
        g_stats.probe = mcsim_gl_probe(g_stats.width, g_stats.height);
        mcsim_note("probe %08x", g_stats.probe);
    }
}

static void on_char_mods(GLFWwindow *window, unsigned int codepoint, int mods)
{
    ++g_stats.texts;
    char utf8[5] = { 0 };
    if (codepoint < 0x80) {
        utf8[0] = (char)codepoint;
    } else if (codepoint < 0x800) {
        utf8[0] = (char)(0xc0 | (codepoint >> 6));
        utf8[1] = (char)(0x80 | (codepoint & 0x3f));
    } else if (codepoint < 0x10000) {
        utf8[0] = (char)(0xe0 | (codepoint >> 12));
        utf8[1] = (char)(0x80 | ((codepoint >> 6) & 0x3f));
        utf8[2] = (char)(0x80 | (codepoint & 0x3f));
    } else {
        utf8[0] = (char)(0xf0 | (codepoint >> 18));
        utf8[1] = (char)(0x80 | ((codepoint >> 12) & 0x3f));
        utf8[2] = (char)(0x80 | ((codepoint >> 6) & 0x3f));
        utf8[3] = (char)(0x80 | (codepoint & 0x3f));
    }
    mcsim_append_text(utf8);
    printf("[mcsim] char U+%04X mods 0x%x\n", codepoint, mods);
}

static double last_x, last_y;
static int have_last;

static void on_cursor_pos(GLFWwindow *window, double x, double y)
{
    ++g_stats.motions;
    if (glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED) {
        // Minecraft's MouseHandler: deltas between virtual cursor positions
        if (have_last) {
            g_stats.rel_x += x - last_x;
            g_stats.rel_y += y - last_y;
            g_stats.mouse_x = g_stats.mouse_x + (float)(x - last_x) / 400.0f;
            g_stats.mouse_y = g_stats.mouse_y - (float)(y - last_y) / 400.0f;
            g_stats.mouse_x = g_stats.mouse_x < -1 ? -1 : g_stats.mouse_x > 1 ? 1 : g_stats.mouse_x;
            g_stats.mouse_y = g_stats.mouse_y < -1 ? -1 : g_stats.mouse_y > 1 ? 1 : g_stats.mouse_y;
        }
    } else if (g_stats.win_width > 0 && g_stats.win_height > 0) {
        g_stats.mouse_x = (float)(x / g_stats.win_width * 2.0 - 1.0);
        g_stats.mouse_y = (float)(1.0 - y / g_stats.win_height * 2.0);
    }
    last_x = x;
    last_y = y;
    have_last = 1;
}

static void on_mouse_button(GLFWwindow *window, int button, int action, int mods)
{
    ++g_stats.buttons;
    printf("[mcsim] mouse button %d %s\n", button, action == GLFW_PRESS ? "press" : "release");
    if (action == GLFW_PRESS && button == GLFW_MOUSE_BUTTON_LEFT && glfwGetInputMode(window, GLFW_CURSOR) != GLFW_CURSOR_DISABLED) {
        set_grab(window, 1);
    }
}

static void on_scroll(GLFWwindow *window, double dx, double dy)
{
    ++g_stats.wheels;
    g_stats.wheel_y += dy;
}

static void on_framebuffer_size(GLFWwindow *window, int w, int h)
{
    ++g_stats.resizes;
    g_stats.width = w;
    g_stats.height = h;
    printf("[mcsim] framebuffer %dx%d\n", w, h);
}

static void on_window_size(GLFWwindow *window, int w, int h)
{
    g_stats.win_width = w;
    g_stats.win_height = h;
    printf("[mcsim] window %dx%d\n", w, h);
}

static void on_focus(GLFWwindow *window, int focused)
{
    ++g_stats.focus_changes;
    g_stats.focused = focused;
    printf("[mcsim] focus %s\n", focused ? "gained" : "lost");
}

static void on_drop(GLFWwindow *window, int count, const char **paths)
{
    for (int i = 0; i < count; i++) {
        printf("[mcsim] dropped %s\n", paths[i]);
    }
}

static void on_preedit(GLFWwindow *window, int n, unsigned int *s, int blocks, int *sizes, int focused, int caret) {}
static void on_ime_status(GLFWwindow *window) {}

void *mcsim_game_glfw(void *arg)
{
    glfwSetErrorCallback(on_error);

    // GLX.java: prefer X11 when both X11 and Wayland exist
    if (glfwPlatformSupported(GLFW_PLATFORM_WAYLAND) && glfwPlatformSupported(GLFW_PLATFORM_X11)) {
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
    }
    glfwInitHint(GLFW_MANAGE_PREEDIT_CANDIDATE, GLFW_TRUE);
    glfwInitHint(GLFW_X11_ONTHESPOT, GLFW_TRUE);
    if (!glfwInit()) {
        mcsim_note("glfwInit failed");
        return NULL;
    }
    printf("[mcsim] GLFW %s, platform 0x%x\n", glfwGetVersionString(), glfwGetPlatform());

    // Window.java (1.17+): OpenGL 3.2 core, forward compatible, native context
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_API);
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_NATIVE_CONTEXT_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SOFT_FULLSCREEN, GLFW_TRUE); // 26.2
    GLFWwindow *window = glfwCreateWindow(854, 480, "mcsim (GLFW on SDL3)", NULL, NULL);
    if (!window) {
        mcsim_note("glfwCreateWindow failed");
        return NULL;
    }
    glfwMakeContextCurrent(window);
    if (mcsim_gl_load(get_proc) != 0 || !mcsim_gl_init()) {
        mcsim_note("GL setup failed");
        return NULL;
    }
    snprintf(g_stats.gl_version, sizeof(g_stats.gl_version), "%s", (const char *)p_glGetString(GL_VERSION));
    if (glfwGetProcAddress("glClear") != (GLFWglproc)glXGetProcAddress((const unsigned char *)"glClear")) {
        mcsim_note("glfwGetProcAddress and glXGetProcAddress disagree");
    }
    glfwSwapInterval(1);

    glfwSetKeyCallback(window, on_key);
    glfwSetCharModsCallback(window, on_char_mods);
    glfwSetCursorPosCallback(window, on_cursor_pos);
    glfwSetMouseButtonCallback(window, on_mouse_button);
    glfwSetScrollCallback(window, on_scroll);
    glfwSetFramebufferSizeCallback(window, on_framebuffer_size);
    glfwSetWindowSizeCallback(window, on_window_size);
    glfwSetWindowFocusCallback(window, on_focus);
    glfwSetDropCallback(window, on_drop);
    // 26.2's TextInputManager
    glfwSetPreeditCallback(window, on_preedit);
    glfwSetIMEStatusCallback(window, on_ime_status);
    glfwSetInputMode(window, GLFW_IME, GLFW_FALSE);
    glfwSetPreeditCursorRectangle(window, 10, 10, 1, 12);
    const int ime = glfwGetInputMode(window, GLFW_IME);

    // 26.2 asks whether it could render with Vulkan
    const int vulkan = glfwVulkanSupported();
    uint32_t ext_count = 0;
    const char **exts = vulkan ? glfwGetRequiredInstanceExtensions(&ext_count) : NULL;
    printf("[mcsim] glfwVulkanSupported %d, %u required instance extension(s)%s%s, IME mode %d\n", vulkan, ext_count,
           ext_count ? ": " : "", ext_count ? exts[0] : "", ime);

    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : NULL;
    float xscale = 0, yscale = 0;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    printf("[mcsim] monitor %s %dx%d@%d, content scale %.3f\n", monitor ? glfwGetMonitorName(monitor) : "(none)",
           mode ? mode->width : 0, mode ? mode->height : 0, mode ? mode->refreshRate : 0, xscale);

    glfwGetFramebufferSize(window, &g_stats.width, &g_stats.height);
    glfwGetWindowSize(window, &g_stats.win_width, &g_stats.win_height);
    printf("[mcsim] window %dx%d, framebuffer %dx%d, %d boot error(s)\n", g_stats.win_width, g_stats.win_height,
           g_stats.width, g_stats.height, boot_errors);
    if (boot_errors) {
        mcsim_note("%d GLFW error(s) while booting", boot_errors);
    }
    booting = 0;
    g_stats.focused = glfwGetWindowAttrib(window, GLFW_FOCUSED);

    const double start = glfwGetTime();
    double last_second = start;
    uint32_t frames_at_second = 0;
    const double frame_time = 1.0 / 120.0;
    while (!glfwWindowShouldClose(window)) {
        const double frame_start = glfwGetTime();
        glfwPollEvents();
        g_stats.relative = glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED;

        const float tint = g_stats.texts ? 0.15f * (float)(g_stats.texts % 4) : 0.0f;
        mcsim_gl_frame(g_stats.width, g_stats.height, (float)(frame_start - start), g_stats.mouse_x, g_stats.mouse_y, tint);
        glfwSwapBuffers(window);
        ++g_stats.frames;

        const double now = glfwGetTime();
        if (now - last_second >= 1.0) {
            g_stats.fps = (int)(g_stats.frames - frames_at_second);
            frames_at_second = g_stats.frames;
            last_second = now;
            g_stats.probe = mcsim_gl_probe(g_stats.width, g_stats.height);
            printf("[mcsim] fps %d frames %u (presented %u) probe %08x\n", g_stats.fps, g_stats.frames, SDL_Emscripten_GetFrameCount(), g_stats.probe);
        }
        // RenderSystem.limitDisplayFPS: wait out the rest of the frame in glfwWaitEventsTimeout
        for (;;) {
            const double left = frame_time - (glfwGetTime() - frame_start);
            if (left <= 0) {
                break;
            }
            glfwWaitEventsTimeout(left);
        }
    }
    return NULL;
}
