// mcsim_gl.c - mcsim's rendering, the same for every windowing API.
#include "mcsim_gl.h"

#include <stdio.h>
#include <string.h>

#define MCSIM_GL_DEFINE(ret, name, args) ret (*p_##name) args;
MCSIM_GL_FUNCS(MCSIM_GL_DEFINE)

int mcsim_gl_load(void *(*get)(const char *name))
{
    int missing = 0;
#define MCSIM_GL_LOAD(ret, name, args)                                \
    p_##name = (ret(*) args)get(#name);                               \
    if (!p_##name) {                                                  \
        printf("[mcsim] GL entry point missing: %s\n", #name);        \
        ++missing;                                                    \
    }
    MCSIM_GL_FUNCS(MCSIM_GL_LOAD)
    return missing;
}

static GLuint program, vao, vbo;
static GLint u_mouse, u_time, u_tint;

static const char *vs_src =
    "#version 330 core\n"
    "in vec2 a_pos;\n"
    "in vec3 a_col;\n"
    "out vec3 v_col;\n"
    "uniform vec2 u_mouse;\n"
    "uniform float u_time;\n"
    "void main() {\n"
    "  float c = cos(u_time), s = sin(u_time);\n"
    "  vec2 p = mat2(c, -s, s, c) * a_pos * 0.5 + u_mouse;\n"
    "  v_col = a_col;\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n";

static const char *fs_src =
    "#version 330 core\n"
    "in vec3 v_col;\n"
    "out vec4 o_col;\n"
    "uniform float u_tint;\n"
    "void main() { o_col = vec4(mix(v_col, vec3(1.0, 1.0, 1.0), u_tint), 1.0); }\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint shader = p_glCreateShader(type);
    p_glShaderSource(shader, 1, &src, NULL);
    p_glCompileShader(shader);
    GLint ok = 0;
    p_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        p_glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        printf("[mcsim] shader compile failed: %s\n", log);
    }
    return shader;
}

int mcsim_gl_init(void)
{
    printf("[mcsim] GL_VERSION  %s\n", (const char *)p_glGetString(GL_VERSION));
    printf("[mcsim] GL_RENDERER %s\n", (const char *)p_glGetString(GL_RENDERER));
    printf("[mcsim] GLSL        %s\n", (const char *)p_glGetString(GL_SHADING_LANGUAGE_VERSION));

    program = p_glCreateProgram();
    p_glAttachShader(program, compile(GL_VERTEX_SHADER, vs_src));
    p_glAttachShader(program, compile(GL_FRAGMENT_SHADER, fs_src));
    p_glBindAttribLocation(program, 0, "a_pos");
    p_glBindAttribLocation(program, 1, "a_col");
    p_glLinkProgram(program);
    GLint ok = 0;
    p_glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        printf("[mcsim] program link failed\n");
        return 0;
    }
    u_mouse = p_glGetUniformLocation(program, "u_mouse");
    u_time = p_glGetUniformLocation(program, "u_time");
    u_tint = p_glGetUniformLocation(program, "u_tint");

    static const float verts[] = {
        0.0f, 1.0f, 1.0f, 0.2f, 0.2f,
        -0.87f, -0.5f, 0.2f, 1.0f, 0.2f,
        0.87f, -0.5f, 0.2f, 0.2f, 1.0f,
    };
    p_glGenVertexArrays(1, &vao);
    p_glBindVertexArray(vao);
    p_glGenBuffers(1, &vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    p_glEnableVertexAttribArray(0);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 5 * sizeof(float), (const void *)0);
    p_glEnableVertexAttribArray(1);
    p_glVertexAttribPointer(1, 3, GL_FLOAT, 0, 5 * sizeof(float), (const void *)(2 * sizeof(float)));
    p_glDisable(GL_DEPTH_TEST);
    GLenum err = p_glGetError();
    if (err) {
        printf("[mcsim] GL error after init: 0x%x\n", err);
    }
    return 1;
}

void mcsim_gl_frame(int width, int height, float t, float mouse_x, float mouse_y, float tint)
{
    p_glViewport(0, 0, width, height);
    p_glClearColor(0.10f + 0.05f * (float)(t - (int)t), 0.12f, 0.18f, 1.0f);
    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    p_glUseProgram(program);
    p_glUniform2f(u_mouse, mouse_x, mouse_y);
    p_glUniform1f(u_time, t);
    p_glUniform1f(u_tint, tint);
    p_glBindVertexArray(vao);
    p_glDrawArrays(GL_TRIANGLES, 0, 3);
}

uint32_t mcsim_gl_probe(int width, int height)
{
    unsigned char px[4] = { 0, 0, 0, 0 };
    p_glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return ((uint32_t)px[0] << 24) | ((uint32_t)px[1] << 16) | ((uint32_t)px[2] << 8) | px[3];
}
