/* Minimal Desktop OpenGL 2.0 + FBO loader for Windows (no ANGLE/GLES DLLs required).
 * Loaded via SDL_GL_GetProcAddress() once the OpenGL context is current.
 */
#ifndef NGA_GL_WIN32_LOADER_H
#define NGA_GL_WIN32_LOADER_H

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <stddef.h>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16 0x81A5
#endif
#ifndef GL_DEPTH_COMPONENT24_OES
#define GL_DEPTH_COMPONENT24_OES 0x81A6
#endif
#ifndef GL_CONSTANT_COLOR
#define GL_CONSTANT_COLOR 0x8001
#endif
#ifndef GL_ONE_MINUS_CONSTANT_COLOR
#define GL_ONE_MINUS_CONSTANT_COLOR 0x8002
#endif
#ifndef GL_CONSTANT_ALPHA
#define GL_CONSTANT_ALPHA 0x8003
#endif
#ifndef GL_ONE_MINUS_CONSTANT_ALPHA
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#endif

/* GLsizeiptr, GLintptr, GLchar are provided by SDL_opengl.h -> SDL_opengl_glext.h */

#define NGA_GL_FN_LIST \
    X(void, glActiveTexture, (GLenum texture)) \
    X(void, glAttachShader, (GLuint program, GLuint shader)) \
    X(void, glBindAttribLocation, (GLuint program, GLuint index, const GLchar *name)) \
    X(void, glBindBuffer, (GLenum target, GLuint buffer)) \
    X(void, glBindFramebuffer, (GLenum target, GLuint framebuffer)) \
    X(void, glBindRenderbuffer, (GLenum target, GLuint renderbuffer)) \
    X(void, glBlendColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, glBufferData, (GLenum target, GLsizeiptr size, const void *data, GLenum usage)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum target)) \
    X(void, glCompileShader, (GLuint shader)) \
    X(GLuint, glCreateProgram, (void)) \
    X(GLuint, glCreateShader, (GLenum type)) \
    X(void, glDeleteProgram, (GLuint program)) \
    X(void, glDeleteRenderbuffers, (GLsizei n, const GLuint *renderbuffers)) \
    X(void, glDeleteShader, (GLuint shader)) \
    X(void, glDisableVertexAttribArray, (GLuint index)) \
    X(void, glEnableVertexAttribArray, (GLuint index)) \
    X(void, glFramebufferRenderbuffer, (GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer)) \
    X(void, glFramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)) \
    X(void, glGenBuffers, (GLsizei n, GLuint *buffers)) \
    X(void, glGenFramebuffers, (GLsizei n, GLuint *framebuffers)) \
    X(void, glGenRenderbuffers, (GLsizei n, GLuint *renderbuffers)) \
    X(void, glGetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog)) \
    X(void, glGetProgramiv, (GLuint program, GLenum pname, GLint *params)) \
    X(void, glGetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog)) \
    X(void, glGetShaderiv, (GLuint shader, GLenum pname, GLint *params)) \
    X(GLint, glGetUniformLocation, (GLuint program, const GLchar *name)) \
    X(void, glLinkProgram, (GLuint program)) \
    X(void, glRenderbufferStorage, (GLenum target, GLenum internalformat, GLsizei width, GLsizei height)) \
    X(void, glShaderSource, (GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length)) \
    X(void, glUniform1f, (GLint location, GLfloat v0)) \
    X(void, glUniform1i, (GLint location, GLint v0)) \
    X(void, glUniform2f, (GLint location, GLfloat v0, GLfloat v1)) \
    X(void, glUniform3f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2)) \
    X(void, glUseProgram, (GLuint program)) \
    X(void, glVertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer))

#define X(ret, name, args) \
    typedef ret (APIENTRY *PFN_##name) args; \
    static PFN_##name nga_pfn_##name;
NGA_GL_FN_LIST
#undef X

#define glActiveTexture nga_pfn_glActiveTexture
#define glAttachShader nga_pfn_glAttachShader
#define glBindAttribLocation nga_pfn_glBindAttribLocation
#define glBindBuffer nga_pfn_glBindBuffer
#define glBindFramebuffer nga_pfn_glBindFramebuffer
#define glBindRenderbuffer nga_pfn_glBindRenderbuffer
#define glBlendColor nga_pfn_glBlendColor
#define glBufferData nga_pfn_glBufferData
#define glCheckFramebufferStatus nga_pfn_glCheckFramebufferStatus
#define glCompileShader nga_pfn_glCompileShader
#define glCreateProgram nga_pfn_glCreateProgram
#define glCreateShader nga_pfn_glCreateShader
#define glDeleteProgram nga_pfn_glDeleteProgram
#define glDeleteRenderbuffers nga_pfn_glDeleteRenderbuffers
#define glDeleteShader nga_pfn_glDeleteShader
#define glDisableVertexAttribArray nga_pfn_glDisableVertexAttribArray
#define glEnableVertexAttribArray nga_pfn_glEnableVertexAttribArray
#define glFramebufferRenderbuffer nga_pfn_glFramebufferRenderbuffer
#define glFramebufferTexture2D nga_pfn_glFramebufferTexture2D
#define glGenBuffers nga_pfn_glGenBuffers
#define glGenFramebuffers nga_pfn_glGenFramebuffers
#define glGenRenderbuffers nga_pfn_glGenRenderbuffers
#define glGetProgramInfoLog nga_pfn_glGetProgramInfoLog
#define glGetProgramiv nga_pfn_glGetProgramiv
#define glGetShaderInfoLog nga_pfn_glGetShaderInfoLog
#define glGetShaderiv nga_pfn_glGetShaderiv
#define glGetUniformLocation nga_pfn_glGetUniformLocation
#define glLinkProgram nga_pfn_glLinkProgram
#define glRenderbufferStorage nga_pfn_glRenderbufferStorage
#define glShaderSource nga_pfn_glShaderSource
#define glUniform1f nga_pfn_glUniform1f
#define glUniform1i nga_pfn_glUniform1i
#define glUniform2f nga_pfn_glUniform2f
#define glUniform3f nga_pfn_glUniform3f
#define glUseProgram nga_pfn_glUseProgram
#define glVertexAttribPointer nga_pfn_glVertexAttribPointer

static inline void nga_win32_glClearDepthf(GLfloat d) {
    glClearDepth((GLclampd)d);
}
#define glClearDepthf nga_win32_glClearDepthf

static int nga_load_win32_gl(void) {
#define X(ret, name, args) \
    nga_pfn_##name = (PFN_##name)SDL_GL_GetProcAddress(#name); \
    if (!nga_pfn_##name) { \
        fprintf(stderr, "gl: missing function %s\n", #name); \
        return 0; \
    }
    NGA_GL_FN_LIST
#undef X
    return 1;
}

#endif
