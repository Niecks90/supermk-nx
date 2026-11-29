#include "gl_switch_fallback.h"
#include <GLES3/gl3.h>
#include <string.h>

typedef struct {
    const char *name;
    void       *fn;
} GlStaticEntry;

#define ENTRY(sym) { #sym, (void *)&sym }

static const GlStaticEntry kStaticGl[] = {
    ENTRY(glGetError),
    ENTRY(glGetString),
    ENTRY(glGetIntegerv),
    ENTRY(glViewport),
    ENTRY(glScissor),
    ENTRY(glClearColor),
    ENTRY(glClear),
    ENTRY(glEnable),
    ENTRY(glDisable),
    ENTRY(glBlendEquation),
    ENTRY(glBlendFuncSeparate),
    ENTRY(glDepthFunc),
    ENTRY(glDepthMask),
    ENTRY(glCullFace),
    ENTRY(glFrontFace),
    ENTRY(glPixelStorei),
    ENTRY(glGenTextures),
    ENTRY(glDeleteTextures),
    ENTRY(glBindTexture),
    ENTRY(glActiveTexture),
    ENTRY(glTexParameteri),
    ENTRY(glTexImage2D),
    ENTRY(glTexSubImage2D),
    ENTRY(glGenFramebuffers),
    ENTRY(glDeleteFramebuffers),
    ENTRY(glBindFramebuffer),
    ENTRY(glFramebufferTexture2D),
    ENTRY(glFramebufferRenderbuffer),
    ENTRY(glCheckFramebufferStatus),
    ENTRY(glGenRenderbuffers),
    ENTRY(glDeleteRenderbuffers),
    ENTRY(glBindRenderbuffer),
    ENTRY(glRenderbufferStorage),
    ENTRY(glCreateShader),
    ENTRY(glShaderSource),
    ENTRY(glCompileShader),
    ENTRY(glGetShaderiv),
    ENTRY(glGetShaderInfoLog),
    ENTRY(glDeleteShader),
    ENTRY(glCreateProgram),
    ENTRY(glAttachShader),
    ENTRY(glBindAttribLocation),
    ENTRY(glLinkProgram),
    ENTRY(glGetProgramiv),
    ENTRY(glGetProgramInfoLog),
    ENTRY(glDeleteProgram),
    ENTRY(glUseProgram),
    ENTRY(glGetUniformLocation),
    ENTRY(glUniform1i),
    ENTRY(glUniform1f),
    ENTRY(glUniform2f),
    ENTRY(glUniform3f),
    ENTRY(glUniform4f),
    ENTRY(glUniform4fv),
    ENTRY(glUniformMatrix4fv),
    ENTRY(glGenVertexArrays),
    ENTRY(glDeleteVertexArrays),
    ENTRY(glBindVertexArray),
    ENTRY(glGenBuffers),
    ENTRY(glDeleteBuffers),
    ENTRY(glBindBuffer),
    ENTRY(glBufferData),
    ENTRY(glEnableVertexAttribArray),
    ENTRY(glVertexAttribPointer),
    ENTRY(glDrawArrays),
    ENTRY(glDrawElements),
    ENTRY(glReadPixels),
};

void *gl_switch_static_lookup(const char *name) {
    if (!name) return NULL;
    size_t count = sizeof(kStaticGl) / sizeof(kStaticGl[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, kStaticGl[i].name) == 0) {
            return kStaticGl[i].fn;
        }
    }
    return NULL;
}
