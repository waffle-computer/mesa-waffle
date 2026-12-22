/* SPDX-License-Identifier: MIT */
/*
 * End-to-end check of a packaged wink, linked the way a consumer links it:
 * plain emcc 3.1.56, the three archives and the --js-library files from
 * manifest.json. For each API (GL ES, core, compatibility) at the highest
 * version there is, it clears the default framebuffer and reads it back --
 * the read is a JSPI suspend, so this also proves the promising/Suspending
 * pairing -- draws a triangle with that API's shading language, swaps,
 * resizes and reads again.
 *
 * Run by wink/test/run-browser.mjs; the result lands in
 * globalThis.__winkResult.
 */
#include <GL/gl.h>
#include <GL/glext.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/stack.h>
#include <emscripten/threading.h>
#endif
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __wasi__
#include <unistd.h>
#endif

#include "wink.h"
#ifdef __wasi__
#include <webgpu/webgpu.h>
#endif

#define W 64
#define H 48

static int failures;
/* wink_init's flags for this run: 0, or WINK_INIT_GL_ON_MAIN_THREAD. */
static uint32_t init_flags;

static void
note(const char *fmt, ...)
{
   char line[512];
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   printf("%s\n", line);
}

#define CHECK(cond, ...) do {                                          \
      if (!(cond)) { ++failures; note("FAIL " __VA_ARGS__); }          \
   } while (0)

/* GL through wink_get_proc_address only: wink exports no gl* symbol. The
 * pointers are p_gl* because GL/gl.h already declares the gl* prototypes. */
#define GL_FUNCS(X)                                                              \
   X(const GLubyte *, GetString, (GLenum))                                       \
   X(const GLubyte *, GetStringi, (GLenum, GLuint))                               \
   X(GLenum, GetError, (void))                                                   \
   X(void, GetIntegerv, (GLenum, GLint *))                                       \
   X(GLsync, FenceSync, (GLenum, GLbitfield))                                    \
   X(GLenum, ClientWaitSync, (GLsync, GLbitfield, GLuint64))                     \
   X(void, WaitSync, (GLsync, GLbitfield, GLuint64))                             \
   X(void, DeleteSync, (GLsync))                                                 \
   X(GLboolean, IsSync, (GLsync))                                                \
   X(void, GetSynciv, (GLsync, GLenum, GLsizei, GLsizei *, GLint *))             \
   X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))              \
   X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                           \
   X(void, ViewportArrayv, (GLuint, GLsizei, const GLfloat *))                   \
   X(GLuint, CreateShaderProgramv, (GLenum, GLsizei, const GLchar *const *))     \
   X(void, GenProgramPipelines, (GLsizei, GLuint *))                             \
   X(void, DeleteProgramPipelines, (GLsizei, const GLuint *))                    \
   X(void, BindProgramPipeline, (GLuint))                                        \
   X(void, UseProgramStages, (GLuint, GLbitfield, GLuint))                       \
   X(void, ViewportIndexedf, (GLuint, GLfloat, GLfloat, GLfloat, GLfloat))       \
   X(void, ScissorArrayv, (GLuint, GLsizei, const GLint *))                      \
   X(void, DepthRange, (GLdouble, GLdouble))                                     \
   X(void, DepthRangeArrayv, (GLuint, GLsizei, const GLdouble *))                \
   X(void, DepthRangeIndexed, (GLuint, GLdouble, GLdouble))                      \
   X(void, ClipControl, (GLenum, GLenum))                                        \
   X(void, ProvokingVertex, (GLenum))                                            \
   X(void, PolygonMode, (GLenum, GLenum))                                        \
   X(void, CullFace, (GLenum))                                                   \
   X(void, LogicOp, (GLenum))                                                    \
   X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                     \
   X(void, ClearDepth, (GLdouble))                                               \
   X(void, ClearStencil, (GLint))                                                \
   X(void, Clear, (GLbitfield))                                                  \
   X(void, DepthFunc, (GLenum))                                                  \
   X(void, DepthMask, (GLboolean))                                               \
   X(void, FrontFace, (GLenum))                                                  \
   X(void, StencilFunc, (GLenum, GLint, GLuint))                                 \
   X(void, StencilFuncSeparate, (GLenum, GLenum, GLint, GLuint))                 \
   X(void, StencilOp, (GLenum, GLenum, GLenum))                                  \
   X(void, StencilOpSeparate, (GLenum, GLenum, GLenum, GLenum))                  \
   X(void, StencilMask, (GLuint))                                                \
   X(void, Uniform1f, (GLint, GLfloat))                                          \
   X(void, ClampColor, (GLenum, GLenum))                                         \
   X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
   X(GLuint, CreateShader, (GLenum))                                             \
   X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
   X(void, CompileShader, (GLuint))                                              \
   X(void, GetShaderiv, (GLuint, GLenum, GLint *))                               \
   X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))             \
   X(GLuint, CreateProgram, (void))                                              \
   X(void, AttachShader, (GLuint, GLuint))                                       \
   X(void, LinkProgram, (GLuint))                                                \
   X(void, GetProgramiv, (GLuint, GLenum, GLint *))                              \
   X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))            \
   X(void, UseProgram, (GLuint))                                                 \
   X(void, DeleteProgram, (GLuint))                                              \
   X(void, DeleteShader, (GLuint))                                               \
   X(void, GenVertexArrays, (GLsizei, GLuint *))                                 \
   X(void, BindVertexArray, (GLuint))                                            \
   X(void, DeleteVertexArrays, (GLsizei, const GLuint *))                        \
   X(void, GenBuffers, (GLsizei, GLuint *))                                     \
   X(void, BindBuffer, (GLenum, GLuint))                                        \
   X(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum))               \
   X(void, BufferStorage, (GLenum, GLsizeiptr, const void *, GLbitfield))        \
   X(void *, MapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield))        \
   X(GLboolean, UnmapBuffer, (GLenum))                                         \
   X(void, Finish, (void))                                                     \
   X(void, Flush, (void))                                                      \
   X(void, FlushMappedBufferRange, (GLenum, GLintptr, GLsizeiptr))             \
   X(void, DeleteBuffers, (GLsizei, const GLuint *))                            \
   X(void, GetBufferSubData, (GLenum, GLintptr, GLsizeiptr, void *))             \
   X(void, CopyBufferSubData, (GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr))  \
   X(void, BindBufferBase, (GLenum, GLuint, GLuint))                            \
   X(void, DispatchCompute, (GLuint, GLuint, GLuint))                          \
   X(void, BindImageTexture, (GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum)) \
   X(void, MemoryBarrier, (GLbitfield))                                        \
   X(void, BindImageTexture, (GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum)) \
   X(void, EnableVertexAttribArray, (GLuint))                                   \
   X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
   X(void, VertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void *)) \
   X(void, DrawArrays, (GLenum, GLint, GLsizei))                                 \
   X(void, DrawArraysInstancedBaseInstance, (GLenum, GLint, GLsizei, GLsizei, GLuint)) \
   X(void, DrawElementsInstancedBaseVertex, (GLenum, GLsizei, GLenum, const void *, GLsizei, GLint)) \
   X(void, DrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei))               \
   X(void, DrawElementsInstanced, (GLenum, GLsizei, GLenum, const void *, GLsizei)) \
   X(void, DrawElements, (GLenum, GLsizei, GLenum, const void *))               \
   X(void, DrawElementsBaseVertex, (GLenum, GLsizei, GLenum, const void *, GLint)) \
   X(void, PrimitiveRestartIndex, (GLuint))                                  \
   X(void, BindVertexBuffer, (GLuint, GLuint, GLintptr, GLsizei))                \
   X(void, VertexAttribFormat, (GLuint, GLint, GLenum, GLboolean, GLuint))       \
   X(void, VertexAttribBinding, (GLuint, GLuint))                                \
   X(void, Enable, (GLenum))                                                   \
   X(void, Disable, (GLenum))                                                  \
   X(void, ClearDepth, (GLclampd))                                               \
   X(void, CopyImageSubData, (GLuint, GLenum, GLint, GLint, GLint, GLint,        \
                              GLuint, GLenum, GLint, GLint, GLint, GLint,        \
                              GLsizei, GLsizei, GLsizei))                        \
   X(void, GenSamplers, (GLsizei, GLuint *))                                     \
   X(void, DeleteSamplers, (GLsizei, const GLuint *))                            \
   X(void, GenTextures, (GLsizei, GLuint *))                                     \
   X(void, TexBuffer, (GLenum, GLenum, GLuint))                                  \
   X(void, BindTexture, (GLenum, GLuint))                                        \
   X(void, ActiveTexture, (GLenum))                                             \
   X(void, TexParameteri, (GLenum, GLenum, GLint))                               \
   X(void, GenerateMipmap, (GLenum))                                             \
   X(void, TexParameterf, (GLenum, GLenum, GLfloat))                            \
   X(void, TexParameterIiv, (GLenum, GLenum, const GLint *))                    \
   X(void, TexParameterIuiv, (GLenum, GLenum, const GLuint *))                  \
   X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
   X(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
   X(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
   X(void, GenFramebuffers, (GLsizei, GLuint *))                                \
   X(void, BindFramebuffer, (GLenum, GLuint))                                   \
   X(void, FramebufferTexture, (GLenum, GLenum, GLuint, GLint))                \
   X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))       \
   X(void, FramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint))    \
   X(GLenum, CheckFramebufferStatus, (GLenum))                                 \
   X(void, DeleteFramebuffers, (GLsizei, const GLuint *))                       \
   X(void, DrawBuffers, (GLsizei, const GLenum *))                              \
   X(void, ReadBuffer, (GLenum))                                                \
   X(void, TexStorage2DMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean)) \
   X(void, PatchParameteri, (GLenum, GLint))                                     \
   X(void, ClearBufferfv, (GLenum, GLint, const GLfloat *))                      \
   X(void, CopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
   X(void, CopyImageSubData, (GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei)) \
   X(void, TexImage1D, (GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void *)) \
   X(void, TexStorage3DMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean)) \
   X(void, TexParameterfv, (GLenum, GLenum, const GLfloat *)) \
   X(void, TexStorage2D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))          \
   X(void, TexStorage3D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei))   \
   X(void, GetTexImage, (GLenum, GLint, GLenum, GLenum, void *))                 \
   X(void, TextureView, (GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint)) \
   X(void, Scissor, (GLint, GLint, GLsizei, GLsizei))                         \
   X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
   X(void, CompressedTexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
   X(void, DeleteTextures, (GLsizei, const GLuint *))                             \
   X(void, BufferSubData, (GLenum, GLintptr, GLsizeiptr, const void *))          \
   X(void, Fogi, (GLenum, GLint))                                                \
   X(void, Fogf, (GLenum, GLfloat))                                              \
   X(void, Fogfv, (GLenum, const GLfloat *))                                     \
   X(void, GetFloatv, (GLenum, GLfloat *))                                       \
   X(void, GetBooleanv, (GLenum, GLboolean *))                                   \
   X(GLboolean, IsEnabled, (GLenum))                                             \
   X(void, PixelStorei, (GLenum, GLint))                                         \
   X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
   X(void, PushAttrib, (GLbitfield))                                             \
   X(void, PopAttrib, (void))                                                    \
   X(void, VertexAttribDivisor, (GLuint, GLuint))                                \
   X(void, VertexAttrib2f, (GLuint, GLfloat, GLfloat))                           \
   X(void, UniformMatrix3fv, (GLint, GLsizei, GLboolean, const GLfloat *))       \
   X(void, MultiDrawArrays, (GLenum, const GLint *, const GLsizei *, GLsizei))   \
   X(void, MultiDrawArraysIndirect, (GLenum, const void *, GLsizei, GLsizei))  \
   X(void, MultiDrawElementsIndirect, (GLenum, GLenum, const void *, GLsizei, GLsizei)) \
   X(void, EnableClientState, (GLenum))                                          \
   X(void, DisableClientState, (GLenum))                                         \
   X(void, VertexPointer, (GLint, GLenum, GLsizei, const void *))                \
   X(void, ColorPointer, (GLint, GLenum, GLsizei, const void *))                 \
   X(void, BlendFunc, (GLenum, GLenum))                                          \
   X(void, BlendColor, (GLfloat, GLfloat, GLfloat, GLfloat))                     \
   X(GLint, GetUniformLocation, (GLuint, const GLchar *))                        \
   X(void, GenQueries, (GLsizei, GLuint *))                                  \
   X(void, DeleteQueries, (GLsizei, const GLuint *))                         \
   X(void, BeginQuery, (GLenum, GLuint))                                     \
   X(void, EndQuery, (GLenum))                                               \
   X(void, GetQueryObjectuiv, (GLuint, GLenum, GLuint *))                    \
   X(void, Uniform4i, (GLint, GLint, GLint, GLint, GLint))                       \
   X(GLint, GetAttribLocation, (GLuint, const GLchar *))                         \
   X(void, Uniform1i, (GLint, GLint))                                           \
   X(void, TextureBarrier, (void))                                               \
   X(void, Uniform3i, (GLint, GLint, GLint, GLint))                             \
   X(void, Uniform1ui, (GLint, GLuint))                                        \
   X(void, Uniform4ui, (GLint, GLuint, GLuint, GLuint, GLuint))                 \
   X(void, ClearBufferSubData, (GLenum, GLenum, GLintptr, GLsizeiptr, GLenum, GLenum, const void *)) \
   X(void, Uniform4fv, (GLint, GLsizei, const GLfloat *))                       \
   X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))               \
   X(void, BindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr))      \
   X(void, InvalidateBufferData, (GLuint))                                       \
   X(void, BeginTransformFeedback, (GLenum))                                     \
   X(void, EndTransformFeedback, (void))                                         \
   X(void, TransformFeedbackVaryings, (GLuint, GLsizei, const GLchar *const *, GLenum)) \
   X(void, ClearBufferuiv, (GLenum, GLint, const GLuint *))                      \
   X(void, ClearBufferiv, (GLenum, GLint, const GLint *))                        \
   X(void, GetInternalformativ, (GLenum, GLenum, GLenum, GLsizei, GLint *))      \
   X(void, ClearBufferfv, (GLenum, GLint, const GLfloat *))                      \
   X(void, DisableVertexAttribArray, (GLuint))                                   \
   X(void, ClearTexImage, (GLuint, GLint, GLenum, GLenum, const void *))         \
   X(void, ClearTexSubImage, (GLuint, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
   X(void, GenSamplers, (GLsizei, GLuint *))                                     \
   X(void, DeleteSamplers, (GLsizei, const GLuint *))                            \
   X(void, BindSampler, (GLuint, GLuint))                                        \
   X(void, SamplerParameteri, (GLuint, GLenum, GLint))                           \
   X(void, SamplerParameterf, (GLuint, GLenum, GLfloat))                         \
   X(void, BindProgramARB, (GLenum, GLuint))                                     \
   X(void, DeleteProgramsARB, (GLsizei, const GLuint *))                         \
   X(void, GenProgramsARB, (GLsizei, GLuint *))                                  \
   X(void, ProgramStringARB, (GLenum, GLenum, GLsizei, const void *))            \
   X(void, ProgramLocalParameter4fARB,                                           \
     (GLenum, GLuint, GLfloat, GLfloat, GLfloat, GLfloat))                       \
   X(void, SamplerParameterfv, (GLuint, GLenum, const GLfloat *))                \
   X(void, SamplerParameterIuiv, (GLuint, GLenum, const GLuint *))               \
   X(void, GenRenderbuffers, (GLsizei, GLuint *))                                \
   X(void, DeleteRenderbuffers, (GLsizei, const GLuint *))                       \
   X(void, BindRenderbuffer, (GLenum, GLuint))                                   \
   X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))              \
   X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))

#define DECLARE(ret, name, args) static ret (*p_gl##name) args;
GL_FUNCS(DECLARE)
#undef DECLARE

static int
load_gl(void)
{
   int missing = 0;
#define LOAD(ret, name, args)                                           \
   p_gl##name = (ret (*) args)wink_get_proc_address("gl" #name);         \
   if (!p_gl##name) { note("FAIL no gl" #name); ++missing; }
   GL_FUNCS(LOAD)
#undef LOAD
   return missing;
}

static GLuint
compile(GLenum type, const char *src)
{
   GLuint s = p_glCreateShader(type);
   p_glShaderSource(s, 1, &src, NULL);
   p_glCompileShader(s);
   GLint ok = 0;
   p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      char log[1024] = "";
      p_glGetShaderInfoLog(s, sizeof(log), NULL, log);
      note("FAIL shader: %s", log);
      ++failures;
   }
   return s;
}

static void
read_center(uint8_t px[4], int w, int h)
{
   memset(px, 0, 4);
   p_glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static int
near(const uint8_t px[4], int r, int g, int b)
{
   return abs(px[0] - r) <= 2 && abs(px[1] - g) <= 2 && abs(px[2] - b) <= 2;
}

static GLuint
link_program(const char *vs_src, const char *fs_src, const char *label)
{
   GLuint v = compile(GL_VERTEX_SHADER, vs_src), f = compile(GL_FRAGMENT_SHADER, fs_src);
   GLuint prog = p_glCreateProgram();
   p_glAttachShader(prog, v);
   p_glAttachShader(prog, f);
   p_glLinkProgram(prog);
   p_glDeleteShader(v);
   p_glDeleteShader(f);
   GLint linked = 0;
   p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   if (!linked) {
      char log[1024] = "";
      p_glGetProgramInfoLog(prog, sizeof(log), NULL, log);
      note("FAIL %s: link: %s", label, log);
      ++failures;
   }
   return prog;
}

/* One compressed block, uploaded and sampled by a full-screen draw. The
 * expected colour is what the block decodes to, so this checks the format
 * reached the GPU (or st/mesa's CPU decode) intact, not merely that the
 * upload was accepted. */
static void
sample_block(const char *label, GLenum internal_format, GLsizei width, GLsizei height,
             const void *data, GLsizei size, int r, int g, int b)
{
   static const char *vs =
      "#version 300 es\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 300 es\n"
      "precision highp float;\n"
      "uniform highp sampler2D tex;\n"
      "out vec4 color;\n"
      "void main() { color = texture(tex, vec2(0.5)); }\n";
   GLuint tex = 0;
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glCompressedTexImage2D(GL_TEXTURE_2D, 0, internal_format, width, height, 0, size, data);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s: upload error 0x%x", label, err);

   GLuint prog = link_program(vs, fs, label);
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, r, g, b), "%s: sampled %u,%u,%u,%u, want %d,%d,%d", label,
         px[0], px[1], px[2], px[3], r, g, b);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &tex);
}

static void
compressed(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_ES;
   ca.major = 3;
   ca.minor = 2;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: ES 3.2 context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);

   /* ASTC 4x4 void-extent block: one constant colour, as UNORM16 RGBA. */
   static const uint8_t astc[16] = {
      0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0xff, 0xff, 0x80, 0x80, 0x00, 0x00, 0xff, 0xff,
   };
   char name[64];
   snprintf(name, sizeof(name), "%s astc", label);
   sample_block(name, GL_COMPRESSED_RGBA_ASTC_4x4_KHR, 4, 4, astc, sizeof(astc), 255, 128, 0);

   /* A block size that is not a power of two, on a texture that is not a
    * multiple of it: 7x5 in 6x6 blocks is 2x1 blocks, stored as 12x6. A
    * void-extent block reads the same whatever the block size. */
   uint8_t astc6[32];
   memcpy(astc6, astc, 16);
   memcpy(astc6 + 16, astc, 16);
   snprintf(name, sizeof(name), "%s astc 6x6 on 7x5", label);
   sample_block(name, GL_COMPRESSED_RGBA_ASTC_6x6_KHR, 7, 5, astc6, sizeof(astc6), 255, 128, 0);

   /* ETC2 RGB8 in individual mode: both halves 4-bit (F,8,0), table 0, every
    * pixel index 0 -- which adds 2 to each channel. */
   static const uint8_t etc2[8] = { 0xff, 0x88, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
   snprintf(name, sizeof(name), "%s etc2", label);
   sample_block(name, GL_COMPRESSED_RGB8_ETC2, 4, 4, etc2, sizeof(etc2), 255, 138, 2);

   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* The pixel at the middle of each third of the screen, left to right. */
static void
check_thirds(const char *label, const int want[3][3])
{
   for (int t = 0; t < 3; ++t) {
      uint8_t px[4] = {0};
      p_glReadPixels(W * (2 * t + 1) / 6, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(near(px, want[t][0], want[t][1], want[t][2]),
            "%s: third %d read %u,%u,%u, want %d,%d,%d", label, t, px[0], px[1], px[2],
            want[t][0], want[t][1], want[t][2]);
   }
}

/* Sodium's terrain path: GL_QUADS through glMultiDrawArraysIndirect, each
 * command taking its tint from an instance-stepped attribute through its
 * baseInstance, with an empty command among them; then glMultiDrawArrays of
 * quads. gex_wgpu draws both against its quad index buffer and records every
 * command after the first as a repeat of it (GEX_WGPU_REPEAT), so a wrong base
 * vertex or base instance shows as a wrong colour in some third. */
static void
multidraw_quads(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: compat context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   int api, major, minor;
   wink_context_get_version(ctx, &api, &major, &minor);
   wink_make_current(ctx, surface, surface);
   char name[96];
   if (major * 10 + minor < 43) {
      note("%s: multidraw quads skipped (compat %d.%d)", label, major, minor);
      wink_make_current(NULL, NULL, NULL);
      wink_context_destroy(ctx);
      return;
   }
   static const char *vs =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "out vec3 v_tint;\n"
      "void main() { v_tint = tint; gl_Position = vec4(pos, 0.0, 1.0); }\n";
   static const char *fs =
      "#version 330 core\n"
      "in vec3 v_tint;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(v_tint, 1.0); }\n";
   snprintf(name, sizeof(name), "%s multidraw quads", label);
   GLuint prog = link_program(vs, fs, name);
   /* Quad q covers third q, as four vertices from 4q. */
   float pos[3 * 8];
   for (int q = 0; q < 3; ++q) {
      const float x0 = -1.0f + 2.0f * q / 3.0f, x1 = -1.0f + 2.0f * (q + 1) / 3.0f;
      const float v[8] = { x0, -1.0f, x1, -1.0f, x1, 1.0f, x0, 1.0f };
      memcpy(pos + q * 8, v, sizeof(v));
   }
   static const float tints[4 * 3] = { 1, 0, 0,  0, 1, 0,  0, 0, 1,  1, 1, 0 };
   /* count, instanceCount, first, baseInstance */
   static const GLuint cmds[4 * 4] = {
      4, 1, 0, 2,   /* left: blue */
      0, 1, 0, 3,   /* empty */
      4, 1, 4, 0,   /* middle: red */
      4, 1, 8, 1,   /* right: green */
   };
   GLuint vao = 0, bufs[3] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(3, bufs);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
   p_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(0);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[1]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(tints), tints, GL_STATIC_DRAW);
   p_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(1);
   p_glVertexAttribDivisor(1, 1);
   p_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, bufs[2]);
   p_glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(cmds), cmds, GL_STATIC_DRAW);
   p_glUseProgram(prog);
   p_glViewport(0, 0, W, H);

   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glMultiDrawArraysIndirect(GL_QUADS, NULL, 4, 0);
   static const int indirect_want[3][3] = { {0, 0, 255}, {255, 0, 0}, {0, 255, 0} };
   snprintf(name, sizeof(name), "%s quads indirect", label);
   check_thirds(name, indirect_want);

   /* Every sub-draw takes instance 0's tint; the right and left thirds are
    * drawn, in that order, and the middle one's sub-draw is empty. */
   p_glClear(GL_COLOR_BUFFER_BIT);
   static const GLint firsts[3] = { 8, 4, 0 };
   static const GLsizei counts[3] = { 4, 0, 4 };
   p_glMultiDrawArrays(GL_QUADS, firsts, counts, 3);
   static const int multi_want[3][3] = { {255, 0, 0}, {0, 0, 0}, {255, 0, 0} };
   snprintf(name, sizeof(name), "%s quads multidraw", label);
   check_thirds(name, multi_want);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s multidraw quads: GL error 0x%x", label, err);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(3, bufs);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* Minecraft 26.3's terrain: glMultiDrawElementsIndirect, a command per chunk
 * section, the section's position an instance-stepped attribute fetched
 * through its baseInstance. gex_wgpu draws the first command through the whole
 * path and the rest as its repeats (GEX_WGPU_REPEAT), with a later base passed
 * as firstInstance where the vertex shader does not read gl_InstanceID and the
 * instance-stepped buffer rebound at instance 0 when a base goes down. Bases
 * descending then ascending, an empty command among them; a wrong base shows
 * as a wrong colour in some third, and an instance index that did not count
 * from zero as white. */
static void
indexed_indirect(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: core context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   int api, major, minor;
   wink_context_get_version(ctx, &api, &major, &minor);
   wink_make_current(ctx, surface, surface);
   char name[96];
   if (major * 10 + minor < 43) {
      note("%s: indexed indirect skipped (core %d.%d)", label, major, minor);
      wink_make_current(NULL, NULL, NULL);
      wink_context_destroy(ctx);
      return;
   }
   static const char *vs_plain =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "out vec3 v_tint;\n"
      "void main() { v_tint = tint; gl_Position = vec4(pos, 0.0, 1.0); }\n";
   static const char *vs_id =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "out vec3 v_tint;\n"
      "void main() {\n"
      "   v_tint = gl_InstanceID == 0 ? tint : vec3(1.0);\n"
      "   gl_Position = vec4(pos, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "in vec3 v_tint;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(v_tint, 1.0); }\n";
   snprintf(name, sizeof(name), "%s indexed indirect", label);
   const GLuint progs[2] = { link_program(vs_plain, fs, name),
                             link_program(vs_id, fs, name) };
   /* Quad q covers third q, as four vertices from 4q. */
   float pos[3 * 8];
   for (int q = 0; q < 3; ++q) {
      const float x0 = -1.0f + 2.0f * q / 3.0f, x1 = -1.0f + 2.0f * (q + 1) / 3.0f;
      const float v[8] = { x0, -1.0f, x1, -1.0f, x1, 1.0f, x0, 1.0f };
      memcpy(pos + q * 8, v, sizeof(v));
   }
   static const float tints[4 * 3] = { 1, 0, 0,  0, 1, 0,  0, 0, 1,  1, 1, 0 };
   static const GLushort quad[6] = { 0, 1, 2, 0, 2, 3 };
   /* count, instanceCount, firstIndex, baseVertex, baseInstance */
   static const GLuint cmds[2][4 * 5] = {
      { 6, 1, 0, 8, 2,     /* right: blue */
        0, 1, 0, 0, 3,     /* empty */
        6, 1, 0, 4, 1,     /* middle: green */
        6, 1, 0, 0, 0 },   /* left: red */
      { 6, 1, 0, 0, 0,     /* left: red */
        6, 1, 0, 4, 1,     /* middle: green */
        0, 1, 0, 0, 2,     /* empty */
        6, 1, 0, 8, 3 },   /* right: yellow */
   };
   static const int want[2][3][3] = {
      { {255, 0, 0}, {0, 255, 0}, {0, 0, 255} },
      { {255, 0, 0}, {0, 255, 0}, {255, 255, 0} },
   };
   GLuint vao = 0, bufs[4] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(4, bufs);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
   p_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(0);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[1]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(tints), tints, GL_STATIC_DRAW);
   p_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(1);
   p_glVertexAttribDivisor(1, 1);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bufs[2]);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
   p_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, bufs[3]);
   p_glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(cmds), cmds, GL_STATIC_DRAW);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   for (int p = 0; p < 2; ++p) {
      for (int c = 0; c < 2; ++c) {
         p_glUseProgram(progs[p]);
         p_glClear(GL_COLOR_BUFFER_BIT);
         p_glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_SHORT,
                                       (const void *)(uintptr_t)(sizeof(cmds[0]) * c),
                                       4, 0);
         snprintf(name, sizeof(name), "%s indexed indirect %s%s", label,
                  c ? "ascending" : "descending", p ? " gl_InstanceID" : "");
         check_thirds(name, want[c]);
      }
   }
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s indexed indirect: GL error 0x%x", label, err);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(4, bufs);
   p_glUseProgram(0);
   p_glDeleteProgram(progs[0]);
   p_glDeleteProgram(progs[1]);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* Slices of one buffer, each bound with glBindVertexBuffer at its own offset
 * before its draw (renderpearl, Minecraft 26.x, binds a draw's vertex slice
 * so), indexed, not, and through a base vertex, with and without a vertex
 * shader that reads gl_VertexID. The buffer starts with 8 bytes of padding, so
 * no slice is at a whole number of vertices. A wrong fetch shows as a wrong
 * colour in some third, and a gl_VertexID that did not count from the base
 * vertex as white. */
static void client_quad(float *v, int t, float r, float g, float b);

static void
vertex_offsets(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: core context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   int api, major, minor;
   wink_context_get_version(ctx, &api, &major, &minor);
   wink_make_current(ctx, surface, surface);
   char name[96];
   if (major * 10 + minor < 43) {
      note("%s: vertex offsets skipped (core %d.%d)", label, major, minor);
      wink_make_current(NULL, NULL, NULL);
      wink_context_destroy(ctx);
      return;
   }
   static const char *vs_plain =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "out vec3 v_tint;\n"
      "void main() { v_tint = tint; gl_Position = vec4(pos, 0.0, 1.0); }\n";
   /* GL's gl_VertexID counts from the base vertex, which is 0 or 4 below. */
   static const char *vs_id =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "out vec3 v_tint;\n"
      "void main() {\n"
      "   v_tint = gl_VertexID < 4 ? tint : vec3(1.0);\n"
      "   gl_Position = vec4(pos, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "in vec3 v_tint;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(v_tint, 1.0); }\n";
   snprintf(name, sizeof(name), "%s vertex offsets", label);
   const GLuint progs[2] = { link_program(vs_plain, fs, name),
                             link_program(vs_id, fs, name) };
   /* 8 bytes of padding, 5 white vertices (enough for the base-vertex case
    * to bind 4 vertices before slice 0), then a quad per slice: slice k
    * covers third `third[k]` in colour k. */
   enum { STRIDE = 5 * sizeof(float), PAD = 8, LEAD = 5 };
   static const int third[3] = { 2, 0, 1 };
   static const float colour[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
   uint8_t data[PAD + (LEAD + 12) * STRIDE];
   memset(data, 0, sizeof(data));
   float *v = (float *)(data + PAD);
   for (int i = 0; i < LEAD * 5; ++i)
      v[i] = 1.0f;
   for (int k = 0; k < 3; ++k)
      client_quad(v + (LEAD + 4 * k) * 5, third[k], colour[k][0],
                  colour[k][1], colour[k][2]);
   static const GLushort quad[6] = { 0, 1, 2, 0, 2, 3 };
   GLuint vao = 0, bufs[2] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(2, bufs);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bufs[1]);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
   p_glVertexAttribFormat(0, 2, GL_FLOAT, GL_FALSE, 0);
   p_glVertexAttribFormat(1, 3, GL_FLOAT, GL_FALSE, 2 * sizeof(float));
   p_glVertexAttribBinding(0, 0);
   p_glVertexAttribBinding(1, 0);
   p_glEnableVertexAttribArray(0);
   p_glEnableVertexAttribArray(1);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   /* third t's colour: the slice that covers it */
   static const int want[3][3] = { {0, 255, 0}, {0, 0, 255}, {255, 0, 0} };
   static const char *const how[3] = { "drawElements", "drawArrays",
                                       "drawElementsBaseVertex" };
   for (int p = 0; p < 2; ++p) {
      for (int d = 0; d < 3; ++d) {
         p_glUseProgram(progs[p]);
         p_glClear(GL_COLOR_BUFFER_BIT);
         for (int k = 0; k < 3; ++k) {
            const GLintptr at = PAD + (GLintptr)(LEAD + 4 * k) * STRIDE;
            if (d == 2) {
               /* Four vertices earlier, and a base vertex of 4. */
               p_glBindVertexBuffer(0, bufs[0], at - 4 * STRIDE, STRIDE);
               p_glDrawElementsBaseVertex(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT,
                                          NULL, 4);
            } else {
               p_glBindVertexBuffer(0, bufs[0], at, STRIDE);
               if (d == 0)
                  p_glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
               else
                  p_glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
            }
         }
         /* gl_VertexID is 4..7 with a base vertex of 4: white by design. */
         if (p == 1 && d == 2)
            continue;
         snprintf(name, sizeof(name), "%s vertex offsets %s%s", label, how[d],
                  p ? " gl_VertexID" : "");
         check_thirds(name, want);
      }
   }
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s vertex offsets: GL error 0x%x", label, err);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(2, bufs);
   p_glUseProgram(0);
   p_glDeleteProgram(progs[0]);
   p_glDeleteProgram(progs[1]);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* One quad over third `t`, as four interleaved (x, y, r, g, b) vertices. */
static void
client_quad(float *v, int t, float r, float g, float b)
{
   const float x0 = -1.0f + 2.0f * t / 3.0f, x1 = -1.0f + 2.0f * (t + 1) / 3.0f;
   const float xy[8] = { x0, -1.0f, x1, -1.0f, x1, 1.0f, x0, 1.0f };
   for (int i = 0; i < 4; ++i) {
      v[i * 5 + 0] = xy[i * 2];
      v[i * 5 + 1] = xy[i * 2 + 1];
      v[i * 5 + 2] = r;
      v[i * 5 + 3] = g;
      v[i * 5 + 4] = b;
   }
}

/* Fixed-function draws from client arrays, the way Minecraft 1.16 draws its
 * entities, text and GUI. With GL on the main thread the driver reads these
 * arrays later, on another thread, so each draw either waits for it or takes
 * a copy of what it reads (glthread's draw_arrays_remote_copy) -- and the
 * application rewrites the array the moment the call returns, as here. A copy
 * taken late, or a wait that did not happen, draws the overwritten quad. */
static void
client_arrays(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: compat context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   char name[96];
   static float v[8 * 5];
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindBuffer(GL_ARRAY_BUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glEnableClientState(GL_VERTEX_ARRAY);
   p_glEnableClientState(GL_COLOR_ARRAY);
   p_glVertexPointer(2, GL_FLOAT, 5 * sizeof(float), v);
   p_glColorPointer(3, GL_FLOAT, 5 * sizeof(float), v + 2);

   client_quad(v, 0, 1, 0, 0);
   p_glDrawArrays(GL_QUADS, 0, 4);
   client_quad(v, 2, 0, 1, 0);
   p_glDrawArrays(GL_QUADS, 0, 4);
   client_quad(v, 1, 0, 0, 1);   /* never drawn */
   static const int want[3][3] = { {255, 0, 0}, {0, 0, 0}, {0, 255, 0} };
   snprintf(name, sizeof(name), "%s client arrays", label);
   check_thirds(name, want);

   /* A non-zero first: the draw reads vertices 4..7 only. */
   p_glClear(GL_COLOR_BUFFER_BIT);
   client_quad(v, 0, 1, 1, 0);
   client_quad(v + 4 * 5, 1, 0, 1, 1);
   p_glDrawArrays(GL_QUADS, 4, 4);
   client_quad(v + 4 * 5, 2, 1, 0, 1);   /* never drawn */
   static const int want_first[3][3] = { {0, 0, 0}, {0, 255, 255}, {0, 0, 0} };
   snprintf(name, sizeof(name), "%s client arrays from 4", label);
   check_thirds(name, want_first);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s client arrays: GL error 0x%x", label, err);
   p_glDisableClientState(GL_COLOR_ARRAY);
   p_glDisableClientState(GL_VERTEX_ARRAY);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

static void
vertex_input_types(void)
{
   static const char *vs =
      "#version 330 core\n"
      "layout(location=3) in vec2 value;\n"
      "out vec2 data;\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "  data = value;\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "in vec2 data; out vec4 color;\n"
      "void main() { color = vec4(data, 0.0, 1.0); }\n";
   GLuint prog = link_program(vs, fs, "vertex input types");
   GLuint vao, buffer;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
   p_glEnableVertexAttribArray(3);
   p_glUseProgram(prog);

   /* Iris uses glVertexAttribIPointer for a float input. GL leaves that
    * value undefined; this tests our raw-bit policy and, especially, that
    * the mismatch does not invalidate WebGPU or poison subsequent draws.
    * Switch the same shader back to ordinary floats to exercise its cache. */
   const GLenum types[] = {GL_FLOAT, GL_INT, GL_UNSIGNED_INT, GL_SHORT,
                          GL_UNSIGNED_SHORT, GL_FLOAT};
   const uint32_t float_bits[6] = {0x3f800000, 0x3f000000, 0x3f800000,
                                  0x3f000000, 0x3f800000, 0x3f000000};
   const uint16_t zeros[6] = {0};
   for (unsigned i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
      const bool short_type = types[i] == GL_SHORT || types[i] == GL_UNSIGNED_SHORT;
      p_glBufferData(GL_ARRAY_BUFFER, short_type ? sizeof(zeros) : sizeof(float_bits),
                     short_type ? (const void *)zeros : (const void *)float_bits,
                     GL_STATIC_DRAW);
      if (types[i] == GL_FLOAT)
         p_glVertexAttribPointer(3, 2, types[i], GL_FALSE, 8, NULL);
      else
         p_glVertexAttribIPointer(3, 2, types[i], short_type ? 4 : 8, NULL);
      p_glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, short_type ? 0 : 255, short_type ? 0 : 128, 0),
            "vertex type 0x%x: read %u,%u,%u,%u", types[i], px[0], px[1], px[2], px[3]);
      CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
            "vertex type 0x%x: context failed", types[i]);
   }
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(1, &buffer);
}

static void
snorm_attachments(void)
{
   const GLenum internal[] = {GL_R8_SNORM, GL_RG8_SNORM, GL_RGB8_SNORM, GL_RGBA8_SNORM};
   const GLenum format[] = {GL_RED, GL_RG, GL_RGB, GL_RGBA};
   GLuint texture, framebuffer;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D, texture);
   p_glGenFramebuffers(1, &framebuffer);
   p_glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
   p_glClampColor(GL_CLAMP_READ_COLOR, GL_FALSE);
   for (unsigned i = 0; i < 4; ++i) {
      p_glTexImage2D(GL_TEXTURE_2D, 0, internal[i], 4, 4, 0, format[i], GL_BYTE, NULL);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
      GLenum status = p_glCheckFramebufferStatus(GL_FRAMEBUFFER);
      CHECK(status == GL_FRAMEBUFFER_COMPLETE, "snorm 0x%x: framebuffer 0x%x", internal[i], status);
      if (status != GL_FRAMEBUFFER_COMPLETE)
         continue;
      p_glClearColor(-1.0f, -0.5f, 0.25f, 0.75f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      float px[4] = {0};
      p_glReadPixels(2, 2, 1, 1, GL_RGBA, GL_FLOAT, px);
      const float expected[4] = {-1.0f, i >= 1 ? -0.5f : 0.0f,
                                 i >= 2 ? 0.25f : 0.0f, i >= 3 ? 0.75f : 1.0f};
      for (unsigned c = 0; c < 4; ++c)
         CHECK(fabsf(px[c] - expected[c]) < 0.01f,
               "snorm 0x%x: component %u read %f expected %f", internal[i], c, px[c], expected[c]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "snorm attachments: context failed");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glClampColor(GL_CLAMP_READ_COLOR, GL_FIXED_ONLY);
   p_glDeleteFramebuffers(1, &framebuffer);
   p_glDeleteTextures(1, &texture);
}

static void
norm16_filtering(void)
{
   static const char *vs =
      "#version 330 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "uniform sampler2D tex; out vec4 color;\n"
      "void main() { color = texture(tex, vec2(0.5)); }\n";
   GLuint prog = link_program(vs, fs, "norm16 filtering");
   GLuint vao, texture;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D, texture);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   const uint16_t unorm[8] = {0, 65535, 32768, 65535, 65535, 0, 32768, 65535};
   const int16_t snorm[8] = {-32767, 32767, 0, 32767, 32767, -32767, 0, 32767};
   p_glUseProgram(prog);
   for (unsigned i = 0; i < 2; ++i) {
      p_glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_RGBA16_SNORM : GL_RGBA16,
                    2, 1, 0, GL_RGBA, i ? GL_SHORT : GL_UNSIGNED_SHORT,
                    i ? (const void *)snorm : (const void *)unorm);
      p_glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, i ? 0 : 128, i ? 0 : 128, i ? 0 : 128),
            "%snorm16 linear filtering: read %u,%u,%u,%u", i ? "s" : "u", px[0], px[1], px[2], px[3]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "norm16 filtering: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &texture);
}

static void
vertex_depth_sample(GLuint vao, const char *vs, const char *fs, int green)
{
   GLuint program = link_program(vs, fs, "vertex depth");
   p_glBindVertexArray(vao);
   p_glUseProgram(program);
   p_glClearColor(0, 0, 1, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 64, green, 0), "vertex depth: read %u,%u,%u,%u, expected 64,%d,0,255",
         px[0], px[1], px[2], px[3], green);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "vertex depth: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

static void
vertex_depth(void)
{
   const char *vs = "#version 150 core\n"
      "uniform sampler2D depth; out float z;"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);"
      "z=textureLod(depth,vec2(0.5),0.0).r; }\n";
   const char *single = "#version 150 core\n"
      "in float z; out vec4 color;"
      "void main() { color=vec4(z,0,0,1); }\n";
   const char *shared = "#version 150 core\n"
      "uniform sampler2D depth; in float z; out vec4 color;"
      "void main() { color=vec4(z,texelFetch(depth,ivec2(0),0).r,0,1); }\n";
   GLuint tex, vao;
   const float depth = 0.25f;
   p_glGenTextures(1, &tex);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 1, 1, 0,
                  GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   p_glGenVertexArrays(1, &vao);
   vertex_depth_sample(vao, vs, single, 0);
   vertex_depth_sample(vao, vs, shared, 64);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex);
}

/* What a draw leaves in a 16-bit normalized target is a normalized number,
 * also where the driver keeps the texels as floats: between 0 or -1 and 1,
 * and zero for NaN, which a pack that blends each frame into the last would
 * never be rid of. A float target, drawn to by the same program, keeps what
 * it is given. */
static void
norm16_attachments(void)
{
   static const char *vs =
      "#version 330 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *write_fs =
      "#version 330 core\n"
      "uniform int nan_bits; out vec4 color;\n"
      "void main() { color = vec4(intBitsToFloat(nan_bits), 2.0, -2.0, 0.25); }\n";
   static const char *read_fs =
      "#version 330 core\n"
      "uniform sampler2D tex; uniform vec4 expected; out vec4 color;\n"
      "void main() {\n"
      "  vec4 t = texelFetch(tex, ivec2(0), 0);\n"
      "  bool number = (floatBitsToInt(t.x) & 0x7fffffff) <= 0x7f800000;\n"
      "  bool x = expected.x > 8.0 ? !number : number && abs(t.x - expected.x) < 1e-3;\n"
      "  color = vec4(x, all(lessThan(abs(t.yz - expected.yz), vec2(1e-3))), abs(t.w - expected.w) < 1e-3, 1.0);\n"
      "}\n";
   /* And imageStore, to a format the shader names and one it leaves open. */
   static const char *store_cs =
      "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(%s) uniform writeonly image2D image; uniform int nan_bits;\n"
      "void main() { imageStore(image, ivec2(0), vec4(intBitsToFloat(nan_bits), 2.0, -2.0, 0.25)); }\n";
   static const struct { GLenum format; const char *name, *layout; float expected[4]; } cases[] = {
      { GL_RGBA16, "unorm16", NULL, { 0, 1, 0, 0.25f } },
      { GL_RGBA32F, "float32", NULL, { 9, 2, -2, 0.25f } },
      { GL_RGBA16_SNORM, "snorm16", NULL, { 0, 1, -1, 0.25f } },
      { GL_RGBA16, "unorm16 again", NULL, { 0, 1, 0, 0.25f } },
      { GL_RGBA16, "unorm16 image", "rgba16", { 0, 1, 0, 0.25f } },
      { GL_RGBA32F, "float32 image", "rgba32f", { 9, 2, -2, 0.25f } },
      { GL_RGBA16_SNORM, "snorm16 image", "rgba16_snorm", { 0, 1, -1, 0.25f } },
      { GL_RGBA16, "open unorm16 image", "", { 0, 1, 0, 0.25f } },
   };
   GLuint write_prog = link_program(vs, write_fs, "norm16 attachments write");
   GLuint read_prog = link_program(vs, read_fs, "norm16 attachments read");
   GLuint vao, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &fbo);
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D, texture);
      p_glTexImage2D(GL_TEXTURE_2D, 0, cases[i].format, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      GLuint store_prog = 0;
      if (cases[i].layout) {
         char source[512], *open = NULL;
         snprintf(source, sizeof(source), store_cs, cases[i].layout);
         if (!cases[i].layout[0] && (open = strstr(source, "layout() ")))
            memset(open, ' ', strlen("layout() "));
         GLuint shader = compile(GL_COMPUTE_SHADER, source);
         store_prog = p_glCreateProgram();
         p_glAttachShader(store_prog, shader);
         p_glLinkProgram(store_prog);
         p_glDeleteShader(shader);
         p_glUseProgram(store_prog);
         p_glUniform1i(p_glGetUniformLocation(store_prog, "nan_bits"), 0x7fc00000);
         p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_WRITE_ONLY, cases[i].format);
         p_glDispatchCompute(1, 1, 1);
         p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
      } else {
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
         p_glViewport(0, 0, 1, 1);
         p_glUseProgram(write_prog);
         p_glUniform1i(p_glGetUniformLocation(write_prog, "nan_bits"), 0x7fc00000);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
         p_glViewport(0, 0, W, H);
      }
      p_glUseProgram(read_prog);
      p_glUniform4fv(p_glGetUniformLocation(read_prog, "expected"), 1, cases[i].expected);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      p_glDeleteProgram(store_prog);
      CHECK(near(px, 255, 255, 255), "%s: NaN %s, 2 and -2 %s, 0.25 %s", cases[i].name,
            px[0] ? "right" : "wrong", px[1] ? "right" : "wrong", px[2] ? "right" : "wrong");
      p_glDeleteTextures(1, &texture);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "norm16 attachments: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(write_prog);
   p_glDeleteProgram(read_prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* What a shader stores the next one reads after glMemoryBarrier, with nothing
 * else between them: draw to draw in one render target, by a buffer and by an
 * image (r32f, and r8 that WebGPU can't store to), and draw to dispatch to
 * draw. Each step adds one, so a step that read too early shows. */
static void
shader_barriers(void)
{
   static const char *vs =
      "#version 430 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
#define BARRIER_DECLS                                                        \
      "layout(std430, binding=0) buffer Data { uint count; };\n"             \
      "layout(r32f, binding=0) uniform image2D image;\n"                     \
      "layout(r8, binding=1) uniform writeonly image2D small;\n"             \
      "uniform sampler2D small_tex;\n"
#define BARRIER_STEP                                                         \
      "  float was = imageLoad(image, ivec2(0)).r;\n"                        \
      "  uint small_was = uint(round(texelFetch(small_tex, ivec2(0), 0).r * 255.0));\n" \
      "  if (was == float(count) && small_was == count) {\n"                 \
      "    imageStore(image, ivec2(0), vec4(was + 1.0));\n"                  \
      "    imageStore(small, ivec2(0), vec4(float(small_was + 1u) / 255.0));\n" \
      "    count = count + 1u;\n"                                            \
      "  }\n"
   static const char *step_fs =
      "#version 430 core\n" BARRIER_DECLS "out vec4 color;\n"
      "void main() {\n" BARRIER_STEP "  color = vec4(0.0);\n}\n";
   static const char *step_cs =
      "#version 430 core\nlayout(local_size_x=1) in;\n" BARRIER_DECLS
      "void main() {\n" BARRIER_STEP "}\n";
   static const char *show_fs =
      "#version 430 core\n"
      "layout(std430, binding=0) buffer Data { uint count; }; out vec4 color;\n"
      "void main() { color = vec4(float(count) / 255.0, 0.0, 0.0, 1.0); }\n";
   GLuint step = link_program(vs, step_fs, "shader barriers draw");
   GLuint show = link_program(vs, show_fs, "shader barriers show");
   GLuint shader = compile(GL_COMPUTE_SHADER, step_cs), dispatch = p_glCreateProgram();
   p_glAttachShader(dispatch, shader);
   p_glLinkProgram(dispatch);
   p_glDeleteShader(shader);
   GLuint vao, buffer, textures[2], target, fbo;
   const uint32_t zero = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, 4, &zero, GL_DYNAMIC_DRAW);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   p_glGenTextures(2, textures);
   for (unsigned i = 0; i < 2; ++i) {
      const float none = 0;
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_R8 : GL_R32F, 1, 1, 0, GL_RED, GL_FLOAT, &none);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      p_glBindImageTexture(i, textures[i], 0, GL_FALSE, 0, i ? GL_WRITE_ONLY : GL_READ_WRITE, i ? GL_R8 : GL_R32F);
   }
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glViewport(0, 0, 1, 1);
   const GLbitfield bits = GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                           GL_TEXTURE_FETCH_BARRIER_BIT;
   unsigned want = 0;
   for (unsigned i = 0; i < 12; ++i, ++want) {
      if (i % 4 == 3) {
         p_glUseProgram(dispatch);
         p_glDispatchCompute(1, 1, 1);
      } else {
         p_glUseProgram(step);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      }
      p_glMemoryBarrier(bits);
   }
   p_glUseProgram(show);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(px[0] == want, "shader barriers: %u of %u steps saw the one before", px[0], want);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "shader barriers: context failed");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glDeleteProgram(step);
   p_glDeleteProgram(show);
   p_glDeleteProgram(dispatch);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
   p_glDeleteTextures(1, &target);
   p_glDeleteBuffers(1, &buffer);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

static double
now_ms(void)
{
   struct timespec t;
   timespec_get(&t, TIME_UTC);
   return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* A triangle that takes the GPU a while, in a target of its own. */
struct slow_draw {
   GLuint prog, vao, texture, fbo;
   int turns;
};

/* Reads a pixel of the target back, which waits for the draws to it. */
static void
slow_draw_read(void)
{
   uint8_t px[4];
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

/* Finds what makes a draw cost some `ms` milliseconds, whatever the GPU. */
static struct slow_draw
slow_draw_begin(double ms, const char *label)
{
   static const char *vs =
      "#version 150 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 150 core\n"
      "uniform int turns; out vec4 color;\n"
      "void main() {\n"
      "  float x = gl_FragCoord.x * 0.01;\n"
      "  for (int i = 0; i < turns; ++i) x = sin(x * 1.7 + gl_FragCoord.y);\n"
      "  color = vec4(x);\n"
      "}\n";
   enum { SIZE = 1024 };
   struct slow_draw d = {.prog = link_program(vs, fs, label)};
   p_glGenVertexArrays(1, &d.vao);
   p_glBindVertexArray(d.vao);
   p_glGenTextures(1, &d.texture);
   p_glBindTexture(GL_TEXTURE_2D, d.texture);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   p_glGenFramebuffers(1, &d.fbo);
   p_glUseProgram(d.prog);
   p_glBindFramebuffer(GL_FRAMEBUFFER, d.fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d.texture, 0);
   p_glViewport(0, 0, SIZE, SIZE);
   for (d.turns = 16;; d.turns *= 2) {
      p_glUniform1i(p_glGetUniformLocation(d.prog, "turns"), d.turns);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      slow_draw_read();
      const double start = now_ms();
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      slow_draw_read();
      if (now_ms() - start > ms || d.turns >= 1 << 14)
         return d;
   }
}

static void
slow_draw_end(struct slow_draw *d)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glDeleteProgram(d->prog);
   p_glDeleteFramebuffers(1, &d->fbo);
   p_glDeleteTextures(1, &d->texture);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &d->vao);
}

/* glFinish returns when the GPU is done, so what a pixel read after it waits
 * for is little next to the draws. */
static void
finish_waits(void)
{
   enum { ROUNDS = 5, DRAWS = 4 };
   struct slow_draw d = slow_draw_begin(8, "finish");
   double finished = 0, read = 0;
   for (unsigned round = 0; round < ROUNDS; ++round) {
      const double start = now_ms();
      for (unsigned i = 0; i < DRAWS; ++i)
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glFinish();
      const double end = now_ms();
      slow_draw_read();
      finished += end - start;
      read += now_ms() - end;
   }
   note("finish: %.1f ms for %d draws of %d turns, and %.1f ms to read a pixel after it", finished / ROUNDS, DRAWS,
        d.turns, read / ROUNDS);
   CHECK(read < finished, "finish: a read after it waited %.1f ms, and it %.1f ms", read / ROUNDS, finished / ROUNDS);
   slow_draw_end(&d);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "finish: context failed");
}

/* What is written to a texture after a draw to it is still there after
 * glFinish. The driver draws to this view through another texture, whose older
 * contents must not come back. */
static void
finish_keeps_upload(void)
{
   enum { SIDE = 4, BYTES = SIDE * SIDE * 4, WRITTEN = 77 };
   const GLuint program = link_program(
      "#version 430 core\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1, 0, 1); }",
      "#version 430 core\nout uint c; void main() { c = 0x01010101u; }", "finish after an upload");
   GLuint vao, fbo, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, SIDE, SIDE);
   p_glUseProgram(program);
   for (unsigned flushed = 0; flushed < 2; ++flushed) {
      GLubyte written[BYTES], got[BYTES] = {0};
      memset(written, WRITTEN, sizeof(written));
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, SIDE, SIDE);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_R32UI, 0, 1, 0, 1);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      if (flushed)
         p_glFlush();
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, written);
      p_glFinish();
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, got);
      CHECK(memcmp(got, written, sizeof(got)) == 0, "finish: a texture written after a %s holds %u and not %u",
            flushed ? "flushed draw" : "draw", got[0], WRITTEN);
      p_glDeleteTextures(2, textures);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glViewport(0, 0, W, H);
}

/* Not for a Waffle window, which has its own pacing (wink_swap_interval). */
#ifndef __wasi__
/* An unlimited frame rate is that of the frames drawn, not of the frames
 * asked for: a swap that waits for no animation frame still has to wait for
 * the GPU, or the picture falls further behind with each one. Draw frames
 * that take it a while, then see how much of the work is left. */
static void
unlimited_frames(wink_surface *surface)
{
   enum { FRAMES = 40 };
   struct slow_draw d = slow_draw_begin(8, "unlimited frames");
   wink_swap_interval(surface, 0);
   const double start = now_ms();
   for (unsigned i = 0; i < FRAMES; ++i) {
      p_glBindFramebuffer(GL_FRAMEBUFFER, d.fbo);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glClear(GL_COLOR_BUFFER_BIT);
      wink_swap_buffers(surface);
   }
   const double drawn = now_ms();
   p_glBindFramebuffer(GL_FRAMEBUFFER, d.fbo);
   slow_draw_read();
   const double end = now_ms(), frame = (end - start) / FRAMES;
   note("unlimited frames: %.1f ms each with %d turns, the GPU %.1f ms behind", frame, d.turns, end - drawn);
   CHECK(end - drawn < 6 * frame, "unlimited frames: the GPU was %.1f frames behind after %u",
         (end - drawn) / frame, (unsigned)FRAMES);
   wink_swap_interval(surface, (init_flags & WINK_INIT_GL_ON_MAIN_THREAD) ? 1 : WINK_SWAP_UNPACED);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "unlimited frames: context failed");
   slow_draw_end(&d);
}
#endif

/* A comparison-enabled depth texture is still read as raw depth by
 * texelFetch: this operation has no sampler. */
static void
raw_shadow_depth(void)
{
   const char *vs = "#version 330 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 330 core\n"
      "uniform sampler2D depth; out vec4 color;"
      "void main() { color=vec4(texelFetch(depth,ivec2(0),0).r,0,0,1); }\n";
   GLuint tex, vao;
   const float depth = 0.25f;
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 1, 1, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
   GLuint prog = link_program(vs, fs, "raw shadow depth");
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 64, 0, 0), "raw shadow depth: read %u,%u,%u,%u", px[0], px[1], px[2], px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "raw shadow depth: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex);
}

/* More binding shapes than a fixed layout cache would hold, drawn in turn for
 * long enough that a layout, pipeline or bind group made again for every draw
 * runs the device out of objects. */
#define LAYOUT_SHAPES 96
#define LAYOUT_ROUNDS 40

static GLuint
layout_shape_program(const char *vs, int shape)
{
   char fs[160], last[16];
   snprintf(fs, sizeof(fs), "#version 150 core\n"
            "uniform vec4 u[%d]; out vec4 color; void main() { color=u[%d]; }\n",
            shape + 1, shape);
   snprintf(last, sizeof(last), "u[%d]", shape);
   GLuint program = link_program(vs, fs, "layout shapes");
   p_glUseProgram(program);
   p_glUniform4f(p_glGetUniformLocation(program, last), shape / 255.0f, 1, 0, 1);
   return program;
}

static void
layout_shapes(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   GLuint vao, programs[LAYOUT_SHAPES];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   for (int i = 0; i < LAYOUT_SHAPES; ++i)
      programs[i] = layout_shape_program(vs, i);
   for (int draw = 0; draw < LAYOUT_SHAPES * LAYOUT_ROUNDS; ++draw) {
      p_glUseProgram(programs[draw % LAYOUT_SHAPES]);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   int wrong = 0;
   for (int i = 0; i < LAYOUT_SHAPES; ++i) {
      uint8_t px[4];
      p_glUseProgram(programs[i]);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      read_center(px, W, H);
      wrong += !near(px, i, 255, 0);
   }
   CHECK(wrong == 0, "layout shapes: %d of %d draws read wrong", wrong, LAYOUT_SHAPES);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "layout shapes: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   for (int i = 0; i < LAYOUT_SHAPES; ++i)
      p_glDeleteProgram(programs[i]);
   p_glDeleteVertexArrays(1, &vao);
}

static bool
offers_gl(int version)
{
   GLint major = 0, minor = 0;
   p_glGetIntegerv(GL_MAJOR_VERSION, &major);
   p_glGetIntegerv(GL_MINOR_VERSION, &minor);
   return major * 10 + minor >= version;
}

static bool
offers_shader_images(void)
{
   return offers_gl(43);
}

/* A check of what needs more than the context has says so and is left out. */
static void
run_from_gl(int version, void (*check)(void), const char *label)
{
   if (offers_gl(version))
      check();
   else
      note("%s skipped (GL %d.%d needed)", label, version / 10, version % 10);
}

/* With discard there is no render pass to copy a shader image back. Store
 * just the middle texel. RGBA8 bytes (0, 0, 128, 63) encode 1.0f in R32F. */
static void
stage_image_alias(GLenum stage, const char *label)
{
   const char *position = "#version 430 core\n"
      "void main() { gl_Position=vec4(0,0,0,1); }\n";
   const char *fragment = "#version 430 core\n"
      "out vec4 color; void main() { color=vec4(1); }\n";
   const char *store = "#version 430 core\n"
      "layout(rgba8, binding=0) writeonly uniform image2D dst;\n"
      "void main() { gl_Position=vec4(0,0,0,1);"
      " imageStore(dst,ivec2(1,0),vec4(0,0,128,63)/255.0); }\n";
   const char *geometry = "#version 430 core\n"
      "layout(points) in; layout(points, max_vertices=1) out;\n"
      "layout(rgba8, binding=0) writeonly uniform image2D dst;\n"
      "void main() { imageStore(dst,ivec2(1,0),vec4(0,0,128,63)/255.0);"
      " gl_Position=gl_in[0].gl_Position; EmitVertex(); EndPrimitive(); }\n";
   GLuint writer = link_program(stage == GL_VERTEX_SHADER ? store : position, fragment, label);
   if (stage == GL_GEOMETRY_SHADER) {
      GLuint gs = compile(stage, geometry);
      p_glAttachShader(writer, gs);
      p_glLinkProgram(writer);
      p_glDeleteShader(gs);
      GLint linked = 0;
      p_glGetProgramiv(writer, GL_LINK_STATUS, &linked);
      CHECK(linked, "%s: link failed", label);
   }

   GLuint vao, tex;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 3, 1);
   const float initial[] = {0.25f, 0.5f, 0.75f};
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 1, GL_RED, GL_FLOAT, initial);
   p_glBindImageTexture(0, tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(writer);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glDrawArrays(GL_POINTS, 0, 1);
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   float pixels[3] = {0};
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, pixels);
   CHECK(pixels[0] == initial[0] && pixels[1] == 1.0f && pixels[2] == initial[2],
         "%s: store left %g %g %g", label, pixels[0], pixels[1], pixels[2]);

   /* A later pass must not replay the alias over a newer upload. */
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   const float newer = 2.0f;
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RED, GL_FLOAT, &newer);
   GLuint draw = link_program(position, fragment, label);
   p_glUseProgram(draw);
   p_glDrawArrays(GL_POINTS, 0, 1);
   p_glFinish();
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, pixels);
   CHECK(pixels[1] == newer, "%s: later draw left %g", label, pixels[1]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", label);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex);
   p_glDeleteProgram(writer);
   p_glDeleteProgram(draw);
}

/* A dropped fragment draw that created a writable image alias before failing
 * view validation (such as a 2D slice of a 3D texture) must not leave a stale
 * alias copy queued for a later render pass to replay over newer uploads. */
static void
dropped_fragment_image_alias(void)
{
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *plain_fs = "#version 430 core\n"
      "out vec4 color; void main() { color=vec4(1); }\n";
   const char *one_fs = "#version 430 core\n"
      "layout(rgba8, binding=0) writeonly uniform image2D dst;\n"
      "out vec4 color;\n"
      "void main() { imageStore(dst,ivec2(1,0),vec4(0,0,128,63)/255.0);"
      " color=vec4(1); }\n";
   const char *two_fs = "#version 430 core\n"
      "layout(rgba8, binding=0) writeonly uniform image2D first;\n"
      "layout(rgba8, binding=1) writeonly uniform image2D second;\n"
      "out vec4 color;\n"
      "void main() { imageStore(first,ivec2(1,0),vec4(0,0,128,63)/255.0);"
      " imageStore(second,ivec2(1,0),vec4(0,0,128,63)/255.0); color=vec4(1); }\n";

   const GLuint plain = link_program(vs, plain_fs, "dropped fragment alias plain");
   const GLuint one = link_program(vs, one_fs, "dropped fragment alias one");
   const GLuint two = link_program(vs, two_fs, "dropped fragment alias two");

   GLuint vao = 0, tex2d[2] = {0, 0}, tex3d = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, tex2d);
   const float init2d[3] = {0.25f, 0.5f, 0.75f};
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, tex2d[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 3, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 1, GL_RED, GL_FLOAT, init2d);
   }

   p_glGenTextures(1, &tex3d);
   p_glBindTexture(GL_TEXTURE_3D, tex3d);
   p_glTexStorage3D(GL_TEXTURE_3D, 1, GL_R32F, 3, 1, 2);
   const float init3d[2][3] = {{0.25f, 0.5f, 0.75f}, {0.125f, 0.375f, 0.625f}};
   p_glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 3, 1, 2, GL_RED, GL_FLOAT, init3d);

   /* 1. Single unsupported 2D slice of a 3D texture drops after aliasing. */
   p_glBindImageTexture(0, tex3d, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(one);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   const float newer = 2.0f;
   p_glBindTexture(GL_TEXTURE_3D, tex3d);
   p_glTexSubImage3D(GL_TEXTURE_3D, 0, 1, 0, 0, 1, 1, 1, GL_RED, GL_FLOAT, &newer);
   p_glUseProgram(plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glFinish();
   float px3d[2][3] = {0};
   p_glGetTexImage(GL_TEXTURE_3D, 0, GL_RED, GL_FLOAT, px3d);
   CHECK(px3d[0][0] == init3d[0][0] && px3d[0][1] == newer &&
         px3d[0][2] == init3d[0][2] && px3d[1][1] == init3d[1][1],
         "dropped fragment alias (3D slice): slice0=%g %g %g slice1=%g, wanted middle %g",
         px3d[0][0], px3d[0][1], px3d[0][2], px3d[1][1], newer);

   /* 2. Valid 2D alias in slot 0 followed by unsupported 3D slice in slot 1. */
   p_glBindTexture(GL_TEXTURE_3D, tex3d);
   p_glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 3, 1, 2, GL_RED, GL_FLOAT, init3d);
   p_glBindTexture(GL_TEXTURE_2D, tex2d[0]);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 1, GL_RED, GL_FLOAT, init2d);
   p_glBindImageTexture(0, tex2d[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glBindImageTexture(1, tex3d, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(two);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   const float newer2 = 3.0f;
   p_glBindTexture(GL_TEXTURE_2D, tex2d[0]);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RED, GL_FLOAT, &newer2);
   p_glBindTexture(GL_TEXTURE_3D, tex3d);
   p_glTexSubImage3D(GL_TEXTURE_3D, 0, 1, 0, 0, 1, 1, 1, GL_RED, GL_FLOAT, &newer2);
   p_glUseProgram(plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glFinish();
   float px2d[3] = {0};
   p_glBindTexture(GL_TEXTURE_2D, tex2d[0]);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, px2d);
   p_glBindTexture(GL_TEXTURE_3D, tex3d);
   p_glGetTexImage(GL_TEXTURE_3D, 0, GL_RED, GL_FLOAT, px3d);
   CHECK(px2d[0] == init2d[0] && px2d[1] == newer2 && px2d[2] == init2d[2],
         "dropped fragment alias (slot 0 2D): read %g %g %g, wanted middle %g",
         px2d[0], px2d[1], px2d[2], newer2);
   CHECK(px3d[0][0] == init3d[0][0] && px3d[0][1] == newer2 && px3d[0][2] == init3d[0][2],
         "dropped fragment alias (slot 1 3D): read %g %g %g, wanted middle %g",
         px3d[0][0], px3d[0][1], px3d[0][2], newer2);

   /* 3. Valid fragment alias writes still land (after an open pass and with
    * two writable aliases in one draw) and do not replay over later uploads. */
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, tex2d[i]);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 1, GL_RED, GL_FLOAT, init2d);
   }
   p_glUseProgram(plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindImageTexture(0, tex2d[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glBindImageTexture(1, tex2d[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(two);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, tex2d[i]);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, px2d);
      CHECK(px2d[0] == init2d[0] && px2d[1] == 1.0f && px2d[2] == init2d[2],
            "valid fragment alias %d: store left %g %g %g",
            i, px2d[0], px2d[1], px2d[2]);
   }
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   const float newer3 = 4.0f;
   p_glBindTexture(GL_TEXTURE_2D, tex2d[0]);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RED, GL_FLOAT, &newer3);
   p_glUseProgram(plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glFinish();
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, px2d);
   CHECK(px2d[1] == newer3, "valid fragment alias: later draw left %g", px2d[1]);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "dropped fragment alias: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindTexture(GL_TEXTURE_3D, 0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(2, tex2d);
   p_glDeleteTextures(1, &tex3d);
   p_glDeleteProgram(plain);
   p_glDeleteProgram(one);
   p_glDeleteProgram(two);
}

/* Two images declared plainly, so as far as the linker knows both are read
 * and written and either may alias the other. One is only loaded and the other
 * only stored, which is what the pipeline's shader module is built from. */
static void
fragment_image_access(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "layout(r32f, binding=0) uniform image2D source;\n"
      "layout(r32f, binding=1) uniform image2D sink;\n"
      "out vec4 color;\n"
      "void main() { vec4 value=imageLoad(source, ivec2(0));\n"
      "imageStore(sink, ivec2(0), value*2.0); color=vec4(value.r,0,0,1); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2D tex; out vec4 color;\n"
      "void main() { color=vec4(0,texelFetch(tex,ivec2(0),0).r,0,1); }\n";
   const float values[2] = {0.25f, 0};
   GLuint vao, images[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, images);
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, images[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 1, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED, GL_FLOAT, &values[i]);
      p_glBindImageTexture(i, images[i], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
   }
   GLuint prog = link_program(vs, fs, "fragment image access");
   p_glUseProgram(prog);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 64, 0, 0), "fragment image access: load drew %u,%u,%u,%u",
         px[0], px[1], px[2], px[3]);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   GLuint shown = link_program(vs, show, "fragment image access: stored value");
   p_glUseProgram(shown);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   read_center(px, W, H);
   CHECK(near(px, 0, 128, 0), "fragment image access: store left %u,%u,%u,%u",
         px[0], px[1], px[2], px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "fragment image access: context failed");
   for (int i = 0; i < 2; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(2, images);
}

/* Images in a format WebGPU cannot store, so each is written through a buffer
 * and found by a description the driver passes beside it. Every draw has to get
 * the description of its own images, whatever the draws around it bind. */
static GLuint
packed_image(GLsizei width, const float *fill)
{
   static float texels[200 * 4 * 3];
   GLuint image;
   for (int i = 0; i < width * 4 * 3; ++i)
      texels[i] = fill[i % 3];
   p_glGenTextures(1, &image);
   p_glBindTexture(GL_TEXTURE_2D, image);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R11F_G11F_B10F, width, 4);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, 4, GL_RGB, GL_FLOAT, texels);
   return image;
}

static void
check_packed_texel(const char *what, GLuint show, GLuint image, int x, int y,
                   int r, int g, int b)
{
   uint8_t px[4];
   p_glBindTexture(GL_TEXTURE_2D, image);
   p_glUseProgram(show);
   p_glUniform4f(p_glGetUniformLocation(show, "at"), x, y, 0, 0);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   read_center(px, W, H);
   CHECK(near(px, r, g, b), "packed images: %s holds %u,%u,%u, wanted %d,%d,%d",
         what, px[0], px[1], px[2], r, g, b);
}

static void
packed_image_headers(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) uniform image2D image;\n"
      "uniform vec4 value; out vec4 color;\n"
      "void main() { color=imageLoad(image, ivec2(1));\n"
      "imageStore(image, ivec2(2), value); }\n";
   const char *pair = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) writeonly uniform image2D none;\n"
      "layout(r11f_g11f_b10f, binding=1) writeonly uniform image2D image;\n"
      "out vec4 color;\n"
      "void main() { color=vec4(0); imageStore(none, ivec2(2), vec4(1));\n"
      "imageStore(image, ivec2(2), vec4(0,0,1,0)); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2D tex; uniform vec4 at; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec2(at.xy),0).rgb,1); }\n";
   const float gray[3] = {0.5f, 0.5f, 0.5f};
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   const GLuint small = packed_image(4, gray), wide = packed_image(200, gray);
   const GLuint lone = packed_image(200, gray);
   const GLuint prog = link_program(vs, fs, "packed images: two draws");
   const GLuint both = link_program(vs, pair, "packed images: one unbound");
   const GLuint shown = link_program(vs, show, "packed images: stored value");
   const GLint value = p_glGetUniformLocation(prog, "value");

   p_glUseProgram(prog);
   p_glBindImageTexture(0, small, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R11F_G11F_B10F);
   p_glUniform4f(value, 1, 0, 0, 0);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindImageTexture(0, wide, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R11F_G11F_B10F);
   p_glUniform4f(value, 0, 1, 0, 0);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   check_packed_texel("the first draw's image", shown, small, 2, 2, 255, 0, 0);
   check_packed_texel("the second draw's image", shown, wide, 2, 2, 0, 255, 0);

   p_glUseProgram(both);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R11F_G11F_B10F);
   p_glBindImageTexture(1, lone, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R11F_G11F_B10F);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   check_packed_texel("an image beside an unbound one", shown, lone, 2, 2, 0, 0, 255);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "packed images: context failed");
   for (int i = 0; i < 2; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteProgram(both);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &small);
   p_glDeleteTextures(1, &wide);
   p_glDeleteTextures(1, &lone);
}

/* Draws that only write such images, and so have nothing else to make them
 * part ways: ones over images of different sizes, programs taking turns over
 * the same images, and a stage reading one while the next writes another. */
extern uint64_t gex_wgpu_packed_header_writes;

static void
packed_image_switches(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *load_vs = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) readonly uniform image2D source;\n"
      "flat out vec4 held;\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "held=imageLoad(source, ivec2(2)); gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *one = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) writeonly uniform image2D image;\n"
      "uniform vec4 value; out vec4 color;\n"
      "void main() { color=vec4(0); imageStore(image, ivec2(2), value); }\n";
   const char *two = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) writeonly uniform image2D image;\n"
      "layout(r11f_g11f_b10f, binding=1) writeonly uniform image2D other;\n"
      "uniform vec4 value; out vec4 color;\n"
      "void main() { color=vec4(0); imageStore(image, ivec2(2), value);\n"
      "imageStore(other, ivec2(2), value); }\n";
   const char *store = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=1) writeonly uniform image2D into;\n"
      "flat in vec4 held; out vec4 color;\n"
      "void main() { color=vec4(0); imageStore(into, ivec2(2), held.brga); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2D tex; uniform vec4 at; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec2(at.xy),0).rgb,1); }\n";
   enum { TURNS = 20 };
   const float gray[3] = {0.5f, 0.5f, 0.5f};
   GLuint vao, query, generated = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenQueries(1, &query);
   const GLuint small = packed_image(4, gray), wide = packed_image(200, gray);
   const GLuint progs[2] = {link_program(vs, one, "packed images: one"),
                            link_program(vs, two, "packed images: two")};
   const GLuint across = link_program(load_vs, store, "packed images: both stages");
   const GLuint shown = link_program(vs, show, "packed images: stored value");
   const GLint value = p_glGetUniformLocation(progs[0], "value");

   p_glUseProgram(progs[0]);
   p_glBeginQuery(GL_PRIMITIVES_GENERATED, query);
   for (int i = 0; i < 3; ++i) {
      p_glBindImageTexture(0, i == 1 ? wide : small, 0, GL_FALSE, 0,
                           GL_WRITE_ONLY, GL_R11F_G11F_B10F);
      p_glUniform4f(value, i == 0, i == 1, i == 2, 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   p_glEndQuery(GL_PRIMITIVES_GENERATED);
   p_glGetQueryObjectuiv(query, GL_QUERY_RESULT, &generated);
   CHECK(generated == 3, "packed images: 3 draws made %u primitives", generated);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   check_packed_texel("the write-only second draw's image", shown, wide, 2, 2, 0, 255, 0);
   check_packed_texel("the write-only third draw's image", shown, small, 2, 2, 0, 0, 255);

   p_glBindImageTexture(1, wide, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R11F_G11F_B10F);
   const uint64_t before = gex_wgpu_packed_header_writes;
   for (int i = 0; i < TURNS; ++i) {
      p_glUseProgram(progs[i & 1]);
      p_glUniform4f(p_glGetUniformLocation(progs[i & 1], "value"), 1, 1, 0, 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   const unsigned writes = (unsigned)(gex_wgpu_packed_header_writes - before);
   CHECK(writes <= 1, "packed images: %d draws over the same images described "
         "them %u times", TURNS, writes);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   check_packed_texel("an image of two programs", shown, small, 2, 2, 255, 255, 0);
   check_packed_texel("an image of the second program", shown, wide, 2, 2, 255, 255, 0);

   p_glBindImageTexture(0, small, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R11F_G11F_B10F);
   p_glUseProgram(across);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   check_packed_texel("an image written with what the vertex stage read", shown,
                      wide, 2, 2, 0, 255, 255);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "packed image switches: context failed");
   for (int i = 0; i < 2; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteQueries(1, &query);
   p_glDeleteProgram(progs[0]);
   p_glDeleteProgram(progs[1]);
   p_glDeleteProgram(across);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &small);
   p_glDeleteTextures(1, &wide);
}

/* The same images drawn for long enough that a view made again for every draw
 * runs the device out of objects. */
#define IMAGE_DRAWS 4000

static void
repeated_image_draws(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "layout(r32f, binding=0) readonly uniform image2D images[4];\n"
      "out vec4 color;\n"
      "#define AT(i) imageLoad(images[i], ivec2(0)).r\n"
      "void main() { color=vec4(AT(0)+AT(3),AT(1),AT(2),1); }\n";
   GLuint vao, images[4];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(4, images);
   for (int i = 0; i < 4; ++i) {
      const float value = 0.125f * (i + 1);
      p_glBindTexture(GL_TEXTURE_2D, images[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 1, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED, GL_FLOAT, &value);
      p_glBindImageTexture(i, images[i], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   }
   GLuint prog = link_program(vs, fs, "repeated image draws");
   p_glUseProgram(prog);
   for (int i = 0; i < IMAGE_DRAWS; ++i)
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 159, 64, 96), "repeated image draws: read %u,%u,%u,%u",
         px[0], px[1], px[2], px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "repeated image draws: context failed");
   for (int i = 0; i < 4; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(4, images);
}

/* Fills `texture`, 3x1, with the texels of `source`, by a copy or by the
 * image stores of a draw to another framebuffer. Nothing waits for either. */
static void
view_target_fill(bool by_store, GLuint store, GLuint source, GLuint texture,
                 GLenum format)
{
   if (!by_store) {
      p_glCopyImageSubData(source, GL_TEXTURE_2D, 0, 0, 0, 0, texture,
                           GL_TEXTURE_2D, 0, 0, 0, 0, 3, 1, 1);
      return;
   }
   p_glBindTexture(GL_TEXTURE_2D, source);
   p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
   p_glUseProgram(store);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
}

/* A 16-bit normalized view of a float texture, drawn into over all but its
 * first texel. Both are views of the same bytes, so the float texture has to
 * hold the drawn channels as 16-bit words, and the first texel what it had:
 * from an upload, or from a copy or a shader's stores just before the draw. */
static void
norm16_view_targets(void)
{
   enum { UPLOADED, COPIED, STORED, FILLS };
   static const char *const fills[FILLS] = {"uploaded", "copied", "stored"};
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "out vec4 color;\n"
      "void main() { color=(vec4(0,1,2,3)*256.0+12288.0+"
      "4096.0*floor(gl_FragCoord.x))/65535.0; }\n";
   /* One output channel per texel: whether every word of it is right. */
   const char *show = "#version 430 core\n"
      "uniform sampler2D tex; uniform int channels; out vec4 color;\n"
      "float right(int x) { vec4 t=texelFetch(tex,ivec2(x,0),0);\n"
      "uvec2 bits=channels==1 ? uvec2(packHalf2x16(vec2(t.r,0)),0) : floatBitsToUint(t.rg);\n"
      "for (int i=0; i<channels; ++i) {\n"
      "uint word=(bits[i/2]>>(16*(i&1)))&0xffffu;\n"
      "if (word!=uint(12288+256*i+4096*x)) return 0.0; }\n"
      "return 1.0; }\n"
      "void main() { color=vec4(right(0),right(1),right(2),1); }\n";
   const char *store = "#version 430 core\n"
      "uniform sampler2D tex; layout(%s) uniform writeonly image2D image; out vec4 color;\n"
      "void main() { ivec2 p=ivec2(gl_FragCoord.xy); color=vec4(1);\n"
      "imageStore(image,p,texelFetch(tex,p,0)); }\n";
   static const struct {
      const char *name, *layout;
      GLenum stored, format, type, view;
      int channels;
   } cases[] = {
      {"r16", "r16f", GL_R16F, GL_RED, GL_HALF_FLOAT, GL_R16, 1},
      {"rg16", "r32f", GL_R32F, GL_RED, GL_FLOAT, GL_RG16, 2},
      {"rgba16", "rg32f", GL_RG32F, GL_RG, GL_FLOAT, GL_RGBA16, 4},
   };
   GLuint vao, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &fbo);
   GLuint prog = link_program(vs, fs, "norm16 view targets");
   GLuint shown = link_program(vs, show, "norm16 view targets: stored words");
   GLuint store_prog = 0;
   for (unsigned n = 0; n < FILLS * sizeof(cases) / sizeof(cases[0]); ++n) {
      const unsigned c = n / FILLS, fill = n % FILLS;
      if (fill == STORED) {
         char source[512];
         snprintf(source, sizeof(source), store, cases[c].layout);
         store_prog = link_program(vs, source, "norm16 view targets: store");
      }
      uint16_t words[12];
      for (int i = 0; i < 12; ++i)
         words[i] = 12288 + 256 * (i % cases[c].channels);
      const uint16_t zeros[12] = {0};
      GLuint textures[3];
      p_glGenTextures(3, textures);
      for (int i = 0; i < 2; ++i) {
         p_glBindTexture(GL_TEXTURE_2D, textures[i]);
         p_glTexStorage2D(GL_TEXTURE_2D, 1, cases[c].stored, 3, 1);
         p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
         p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 1, cases[c].format,
                           cases[c].type, i || fill == UPLOADED ? words : zeros);
      }
      p_glTextureView(textures[2], GL_TEXTURE_2D, textures[0], cases[c].view,
                      0, 1, 0, 1);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, textures[2], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "norm16 view targets: %s incomplete", cases[c].name);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glViewport(0, 0, 3, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glFinish();
      if (fill != UPLOADED)
         view_target_fill(fill == STORED, store_prog, textures[1], textures[0],
                          cases[c].stored);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glEnable(GL_SCISSOR_TEST);
      p_glScissor(1, 0, 2, 1);
      p_glUseProgram(prog);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glDisable(GL_SCISSOR_TEST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glViewport(0, 0, W, H);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glUseProgram(shown);
      p_glUniform1i(p_glGetUniformLocation(shown, "channels"), cases[c].channels);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, 255, 255, 255),
            "norm16 view targets: %s, %s: kept %d, drew %d and %d", cases[c].name,
            fills[fill], px[0] != 0, px[1] != 0, px[2] != 0);
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glDeleteTextures(3, textures);
      p_glDeleteProgram(store_prog);
      store_prog = 0;
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "norm16 view targets: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteProgram(shown);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteVertexArrays(1, &vao);
}

/* Image stores that name no format, through a 16-bit normalized view of an
 * integer texture, from a dispatch and from a draw: the integers are the words
 * of the stored numbers, in range and zero for NaN. Nothing stores to a second
 * texel, whose words stay as they were. */
static void
norm16_view_open_stores(void)
{
   static const char *vs =
      "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   static const char *fs =
      "#version 430 core\n"
      "uniform writeonly image2D image; uniform int nan_bits; out vec4 color;\n"
      "void main() { color=vec4(1); if (ivec2(gl_FragCoord.xy)!=ivec2(0)) return;\n"
      "imageStore(image,ivec2(0),vec4(intBitsToFloat(nan_bits),2.0,-2.0,0.25)); }\n";
   static const char *cs =
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "uniform writeonly image2D image; uniform int nan_bits;\n"
      "void main() { imageStore(image,ivec2(0),"
      "vec4(intBitsToFloat(nan_bits),2.0,-2.0,0.25)); }\n";
   static const struct {
      const char *name;
      GLenum stored, view, type;
      int expected[4];
      uint16_t untouched[4];
   } cases[] = {
      {"unorm16", GL_RGBA16UI, GL_RGBA16, GL_UNSIGNED_SHORT, {0, 65535, 0, 16384},
       {1, 32767, 32768, 65535}},
      {"snorm16", GL_RGBA16I, GL_RGBA16_SNORM, GL_SHORT, {0, 32767, -32767, 8192},
       {0x8000, 0x8001, 0x7fff, 0x8000}},
   };
   GLuint vao, programs[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   programs[0] = link_program(vs, fs, "norm16 view open stores");
   GLuint shader = compile(GL_COMPUTE_SHADER, cs);
   programs[1] = p_glCreateProgram();
   p_glAttachShader(programs[1], shader);
   p_glLinkProgram(programs[1]);
   p_glDeleteShader(shader);
   for (unsigned n = 0; n < 2 * sizeof(cases) / sizeof(cases[0]); ++n) {
      const unsigned c = n / 2;
      const bool dispatched = n % 2;
      const uint16_t *untouched = cases[c].untouched;
      uint16_t words[8] = {0};
      memcpy(words + 4, untouched, sizeof(cases[c].untouched));
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, cases[c].stored, 2, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA_INTEGER, cases[c].type, words);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], cases[c].view, 0, 1, 0, 1);
      p_glBindImageTexture(0, textures[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, cases[c].view);
      p_glUseProgram(programs[dispatched]);
      p_glUniform1i(p_glGetUniformLocation(programs[dispatched], "nan_bits"), 0x7fc00000);
      if (dispatched)
         p_glDispatchCompute(1, 1, 1);
      else
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      memset(words, 0, sizeof(words));
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, cases[c].type, words);
      int got[4], wrong = 0;
      for (int i = 0; i < 4; ++i) {
         got[i] = cases[c].type == GL_SHORT ? (int16_t)words[i] : words[i];
         wrong += abs(got[i] - cases[c].expected[i]) > 1;
      }
      CHECK(!wrong, "norm16 view open stores: %s from a %s is %d,%d,%d,%d", cases[c].name,
            dispatched ? "dispatch" : "draw", got[0], got[1], got[2], got[3]);
      CHECK(!memcmp(words + 4, untouched, sizeof(cases[c].untouched)),
            "norm16 view open stores: %s from a %s left %04x,%04x,%04x,%04x beside it",
            cases[c].name, dispatched ? "dispatch" : "draw", words[4], words[5], words[6], words[7]);
      p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, cases[c].view);
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glDeleteTextures(2, textures);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "norm16 view open stores: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(programs[0]);
   p_glDeleteProgram(programs[1]);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* One texture attached beside each of 64 others, a draw each: more attachments
 * than the driver keeps views of, and the shared one is in use every time a view
 * has to go. */
static void
attachment_view_reuse(void)
{
   enum { OTHERS = 64 };
   static const char *vs =
      "#version 150\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   static const char *fs =
      "#version 150\n"
      "uniform vec4 value; out vec4 colors[2];\n"
      "void main() { colors[0] = vec4(1.0/255.0); colors[1] = value; }\n";
   static const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
   const GLuint program = link_program(vs, fs, "attachment view reuse");
   GLuint vao, fbo, textures[1 + OTHERS];
   uint8_t px[4] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1 + OTHERS, textures);
   for (int i = 0; i <= OTHERS; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
   }
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, both[0], GL_TEXTURE_2D, textures[0], 0);
   p_glDrawBuffers(2, both);
   p_glViewport(0, 0, 1, 1);
   p_glUseProgram(program);
   p_glEnable(GL_BLEND);
   p_glBlendFunc(GL_ONE, GL_ONE);
   for (int i = 1; i <= OTHERS; ++i) {
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, both[1], GL_TEXTURE_2D, textures[i], 0);
      p_glUniform4f(p_glGetUniformLocation(program, "value"), i / 255.0f, 0, 0, 1);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glFlush();   /* An open batch would hold the views too. */
   }
   p_glDisable(GL_BLEND);
   int wrong = 0;
   for (int i = 0; i <= OTHERS; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
      wrong += px[0] != (i ? i : OTHERS);
   }
   CHECK(!wrong, "attachment view reuse: %d of %d textures wrong", wrong, 1 + OTHERS);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "attachment view reuse: context failed");
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1 + OTHERS, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* gl_FragColor goes to every target, and each target clamps it by its own
 * format: a 16-bit normalized one to its range, a float one not at all. */
static void
broadcast_color_targets(void)
{
   static const char *vs =
      "#version 130\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   static const char *fs =
      "#version 120\n"
      "uniform vec4 value;\n"
      "void main() { gl_FragColor = value; }\n";
   static const char *show =
      "#version 130\n"
      "uniform sampler2D first, second; uniform vec4 expected; out vec4 color;\n"
      "void main() {\n"
      "  vec2 t = vec2(texelFetch(first, ivec2(0), 0).r, texelFetch(second, ivec2(0), 0).r);\n"
      "  color = vec4(lessThan(abs(t - expected.xy), vec2(1e-3)), 1.0, 1.0);\n"
      "}\n";
   static const struct {
      const char *name;
      GLenum formats[2];
      float high[4], low[4];   /* what 2 and -2 become */
   } cases[] = {
      {"unorm16 and float", {GL_R16, GL_R32F}, {1, 2}, {0, -2}},
      {"float and unorm16", {GL_R32F, GL_R16}, {2, 1}, {-2, 0}},
      {"unorm16 and snorm16", {GL_R16, GL_R16_SNORM}, {1, 1}, {0, -1}},
      {"snorm16 and unorm16", {GL_R16_SNORM, GL_R16}, {1, 1}, {-1, 0}},
   };
   GLuint write = link_program(vs, fs, "broadcast color write");
   GLuint read = link_program(vs, show, "broadcast color read");
   GLuint vao, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &fbo);
   p_glClampColor(GL_CLAMP_FRAGMENT_COLOR, GL_FALSE);
   p_glUseProgram(read);
   p_glUniform1i(p_glGetUniformLocation(read, "second"), 1);
   for (unsigned n = 0; n < 2 * sizeof(cases) / sizeof(cases[0]); ++n) {
      const unsigned c = n / 2;
      const float value = n % 2 ? -2.0f : 2.0f;
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      for (int i = 0; i < 2; ++i) {
         p_glActiveTexture(GL_TEXTURE0 + i);
         p_glBindTexture(GL_TEXTURE_2D, textures[i]);
         p_glTexImage2D(GL_TEXTURE_2D, 0, cases[c].formats[i], 1, 1, 0, GL_RED, GL_FLOAT, NULL);
         p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
         p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D,
                                  textures[i], 0);
      }
      static const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
      p_glDrawBuffers(2, both);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "broadcast color: %s incomplete", cases[c].name);
      p_glViewport(0, 0, 1, 1);
      p_glUseProgram(write);
      p_glUniform4f(p_glGetUniformLocation(write, "value"), value, value, value, value);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glViewport(0, 0, W, H);
      p_glUseProgram(read);
      p_glUniform4fv(p_glGetUniformLocation(read, "expected"), 1,
                     n % 2 ? cases[c].low : cases[c].high);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, 255, 255, 255), "broadcast color: %g to %s: first %s, second %s", value,
            cases[c].name, px[0] ? "right" : "wrong", px[1] ? "right" : "wrong");
      for (int i = 1; i >= 0; --i) {
         p_glActiveTexture(GL_TEXTURE0 + i);
         p_glBindTexture(GL_TEXTURE_2D, 0);
      }
      p_glDeleteTextures(2, textures);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "broadcast color: context failed");
   p_glClampColor(GL_CLAMP_FRAGMENT_COLOR, GL_FIXED_ONLY);
   p_glUseProgram(0);
   p_glDeleteProgram(write);
   p_glDeleteProgram(read);
   p_glDeleteFramebuffers(1, &fbo);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A draw that loads one texel of an image and stores the other: -32768 loads as
 * exactly -1, and is still -32768 in the integer texture behind the view. */
static void
snorm16_view_loads(void)
{
   static const char *vs =
      "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   static const char *fs =
      "#version 430 core\n"
      "layout(r16_snorm, binding=0) uniform image2D image; out vec4 color;\n"
      "void main() { float held=imageLoad(image,ivec2(1,0)).r;\n"
      "color=held==-1.0?vec4(0,1,0,1):vec4(1,0,0,1);\n"
      "imageStore(image,ivec2(0),vec4(1)); }\n";
   static const GLshort words[2] = {0, -32768};
   GLuint vao, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   const GLuint program = link_program(vs, fs, "snorm16 view loads");
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R16I, 2, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_SHORT, words);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_R16_SNORM, 0, 1, 0, 1);
   p_glBindImageTexture(0, textures[1], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R16_SNORM);
   p_glUseProgram(program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 0, 255, 0), "snorm16 view loads: -32768 is not -1 (%u,%u,%u)",
         px[0], px[1], px[2]);
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   GLshort got[2] = {0};
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_SHORT, got);
   CHECK(got[0] == 32767 && got[1] == -32768, "snorm16 view loads: left %d,%d", got[0], got[1]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "snorm16 view loads: context failed");
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R16_SNORM);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(2, textures);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A texture sampled through a view of the same bytes in another format, where
 * either side is a 16-bit normalized one. The view is of one layer of one
 * level, of an odd width, and the texels around the sampled one differ. */
static void
norm16_view_samples(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "uniform sampler2D tex; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec2(2,1),0).rga,1); }\n";
   static const struct {
      const char *name;
      GLenum stored, format, type, view;
      uint16_t words[4];
      int channels, red, green, alpha;
   } cases[] = {
      {"rg16 as rg16_snorm", GL_RG16, GL_RG, GL_UNSIGNED_SHORT, GL_RG16_SNORM,
       {0x2000, 0x4000}, 2, 64, 128, 255},
      {"rg16_snorm as rg16", GL_RG16_SNORM, GL_RG, GL_SHORT, GL_RG16,
       {0x2000, 0x4000}, 2, 32, 64, 255},
      {"rgba8 as rg16", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_RG16,
       {0x2000, 0x4000}, 2, 32, 64, 255},
      {"rg16ui as rg16", GL_RG16UI, GL_RG_INTEGER, GL_UNSIGNED_SHORT, GL_RG16,
       {0x2000, 0x4000}, 2, 32, 64, 255},
      {"r32f as rg16", GL_R32F, GL_RED, GL_FLOAT, GL_RG16,
       {0x2000, 0x4000}, 2, 32, 64, 255},
      {"r32f as rg16_snorm", GL_R32F, GL_RED, GL_FLOAT, GL_RG16_SNORM,
       {0x2000, 0x4000}, 2, 64, 128, 255},
      {"rg16 as r32f", GL_RG16, GL_RG, GL_UNSIGNED_SHORT, GL_R32F,
       {0x0000, 0x3f00}, 2, 128, 0, 255},
      {"r16f as r16", GL_R16F, GL_RED, GL_HALF_FLOAT, GL_R16, {0x2000}, 1, 32, 0, 255},
      {"rg32f as rgba16", GL_RG32F, GL_RG, GL_FLOAT, GL_RGBA16,
       {0x2000, 0x4000, 0x6000, 0x7000}, 4, 32, 64, 112},
      /* No alpha in either format: it reads 1, whatever is stored beside. */
      {"rgb16 as rgb16f", GL_RGB16, GL_RGB, GL_UNSIGNED_SHORT, GL_RGB16F,
       {0x3000, 0x3800, 0x3800}, 3, 32, 128, 255},
      {"rgb16f as rgb16", GL_RGB16F, GL_RGB, GL_HALF_FLOAT, GL_RGB16,
       {0x2000, 0x4000, 0x6000}, 3, 32, 64, 255},
      {"rgb16ui as rgb16f", GL_RGB16UI, GL_RGB_INTEGER, GL_UNSIGNED_SHORT,
       GL_RGB16F, {0x3000, 0x3800, 0x3800}, 3, 32, 128, 255},
   };
   enum { LAYERS = 3, LEVEL = 1, LAYER = 1, WIDTH = 5, HEIGHT = 3 };
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   GLuint prog = link_program(vs, fs, "norm16 view samples");
   p_glUseProgram(prog);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      const int channels = cases[c].channels;
      uint16_t words[WIDTH * HEIGHT * 4] = {0};
      memcpy(words + (WIDTH + 2) * channels, cases[c].words,
             channels * sizeof(words[0]));
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
      p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, LEVEL + 1, cases[c].stored,
                       WIDTH * 2, HEIGHT * 2, LAYERS);
      p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, LEVEL, 0, 0, LAYER, WIDTH, HEIGHT, 1,
                        cases[c].format, cases[c].type, words);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], cases[c].view,
                      LEVEL, 1, LAYER, 1);
      p_glBindTexture(GL_TEXTURE_2D, textures[1]);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glClearColor(0, 0, 1, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, cases[c].red, cases[c].green, cases[c].alpha),
            "norm16 view samples: %s read %u,%u and alpha %u, wanted %d,%d and %d",
            cases[c].name, px[0], px[1], px[2], cases[c].red, cases[c].green,
            cases[c].alpha);
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      p_glDeleteTextures(2, textures);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "norm16 view samples: context failed");
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
}

/* The same, of arrays the size of a large window: a view is either converted
 * whole or refused, and one refused reads 0 with no GL error. The texels are
 * in the first rows of the first layer and the last rows of the last. */
static void
large_view_samples(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "uniform sampler2DArray tex; uniform ivec4 at; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,at.xyz,0).rg,0,1); }\n";
   static const struct {
      const char *name;
      GLenum stored, format, type, view;
      uint16_t words[2];
      int red, green;
   } cases[] = {
      {"r32f as rg16", GL_R32F, GL_RED, GL_FLOAT, GL_RG16, {0x2000, 0x4000}, 32, 64},
      {"rgba8 as rg16", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_RG16,
       {0x2000, 0x4000}, 32, 64},
      {"rg16 as rg16f", GL_RG16, GL_RG, GL_UNSIGNED_SHORT, GL_RG16F,
       {0x3000, 0x3800}, 32, 128},
      {"rgba8 as rg16f", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_RG16F,
       {0x3000, 0x3800}, 32, 128},
   };
   enum { WIDTH = 4096, HEIGHT = 2304, LAYERS = 2 };
   static const int at[2][3] = {{3, 2, 0}, {WIDTH - 2, HEIGHT - 3, LAYERS - 1}};
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   GLuint prog = link_program(vs, fs, "large view samples");
   p_glUseProgram(prog);
   const GLint where = p_glGetUniformLocation(prog, "at");
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
      p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, cases[c].stored, WIDTH, HEIGHT, LAYERS);
      for (unsigned t = 0; t < 2; ++t)
         p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, at[t][0], at[t][1], at[t][2],
                           1, 1, 1, cases[c].format, cases[c].type, cases[c].words);
      p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], cases[c].view,
                      0, 1, 0, LAYERS);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[1]);
      p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      for (unsigned t = 0; t < 2; ++t) {
         p_glUniform4i(where, at[t][0], at[t][1], at[t][2], 0);
         p_glClearColor(0, 0, 1, 1);
         p_glClear(GL_COLOR_BUFFER_BIT);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         uint8_t px[4];
         read_center(px, W, H);
         CHECK(near(px, cases[c].red, cases[c].green, 0),
               "large view samples: %s read %u,%u,%u in layer %d, wanted %d,%d,0",
               cases[c].name, px[0], px[1], px[2], at[t][2], cases[c].red,
               cases[c].green);
      }
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      p_glDeleteTextures(2, textures);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "large view samples: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
}

static GLuint
view_compute_program(const char *source)
{
   const GLuint shader = compile(GL_COMPUTE_SHADER, source);
   const GLuint program = p_glCreateProgram();
   p_glAttachShader(program, shader);
   p_glLinkProgram(program);
   p_glDeleteShader(shader);
   GLint linked = 0;
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   CHECK(linked, "texture view compute program did not link");
   return program;
}

/* A float texture, drawn to or cleared as itself and then drawn to through a
 * view of another format class, over one of its two texels: the other keeps what
 * came first. OpenGL needs no barrier for that, and one for shaders may stand in
 * between. */
static void
view_target_after_draw(void)
{
   enum { DRAWN, CLEARED, FIRSTS };
   static const char *const firsts[FIRSTS] = {"drawn", "cleared"};
   static const struct {
      const char *name;
      GLbitfield bits;
   } barriers[] = {
      {"no", 0},
      {"a fetch", GL_TEXTURE_FETCH_BARRIER_BIT},
      {"an image", GL_SHADER_IMAGE_ACCESS_BARRIER_BIT},
      {"a storage", GL_SHADER_STORAGE_BARRIER_BIT},
   };
   enum { BARRIERS = sizeof(barriers) / sizeof(barriers[0]) };
   static const char *vs =
      "#version 150\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const GLuint five = link_program(vs, "#version 150\n"
      "out vec4 color; void main() { color=vec4(5); }\n", "view target after draw");
   const GLuint seven = link_program(vs, "#version 150\n"
      "out uvec4 color; void main() { color=uvec4(0x40e00000u); }\n",
      "view target after draw: view");
   const float ones[2] = {1, 1};
   GLuint vao, fbos[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(2, fbos);
   for (unsigned n = 0; n < FIRSTS * BARRIERS; ++n) {
      const unsigned first = n / BARRIERS, b = n % BARRIERS;
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 2, 1);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED, GL_FLOAT, ones);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_R32UI, 0, 1, 0, 1);
      for (int i = 1; i >= 0; --i) {
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
         p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
         CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
               "view target after draw: incomplete");
      }
      p_glFinish();
      if (first == CLEARED) {
         p_glClearColor(5, 5, 5, 5);
         p_glClear(GL_COLOR_BUFFER_BIT);
      } else {
         p_glViewport(0, 0, 2, 1);
         p_glUseProgram(five);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      }
      if (barriers[b].bits)
         p_glMemoryBarrier(barriers[b].bits);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
      p_glViewport(1, 0, 1, 1);
      p_glUseProgram(seven);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      float got[2] = {-1, -1};
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, got);
      CHECK(got[0] == 5 && got[1] == 7, "view target after draw: %s, %s barrier: %g %g, wanted 5 7",
            firsts[first], barriers[b].name, got[0], got[1]);
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glDeleteTextures(2, textures);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "view target after draw: context failed");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glDeleteProgram(five);
   p_glDeleteProgram(seven);
   p_glDeleteFramebuffers(2, fbos);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

extern uint64_t wink_test_written_serial(uint32_t texture);
/* The sampler that Mesa bound last for the fragment stage. */
extern const void *wink_test_bound_sampler(unsigned unit);

#ifdef __wasi__
extern int64_t gex_wgpu_test_live_pipelines(void);

/* Which of the next conversions the driver gets no pass for, the lowest bit
 * being the next one. */
static uint64_t refused_conversions;

bool wink_test_refuse_conversion(void);
bool
wink_test_refuse_conversion(void)
{
   const bool refused = refused_conversions & 1;
   refused_conversions >>= 1;
   return refused;
}

/* The driver converts a view between a 16-bit normalized format and another in
 * a pass of its own, one or two for each level, and WebGPU can refuse each. */
struct converted_view {
   const char *name;
   GLenum stored, format, type, view;
   const char *channels; /* the two with the words' high bytes */
   int scale, passes;
};

enum { CONVERTED_LEVELS = 2, CONVERTED_OLD = 0, CONVERTED_NEW };

/* The high bytes of the two words, by state and level. */
static const uint8_t converted_high[][CONVERTED_LEVELS][2] = {
   [CONVERTED_OLD] = {{0x10, 0x20}, {0x30, 0x40}},
   [CONVERTED_NEW] = {{0x60, 0x18}, {0x08, 0x50}},
};

static void
converted_view_upload(const struct converted_view *v, const GLuint textures[2], int state)
{
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   for (int level = 0; level < CONVERTED_LEVELS; ++level) {
      const uint8_t *high = converted_high[state][level];
      uint8_t bytes[16];
      for (int i = 0; i < 16; ++i)
         bytes[i] = i % 2 ? high[i / 2 % 2] : 0;
      p_glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, 2 >> level, 2 >> level, v->format, v->type, bytes);
   }
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
}

/* Draws both levels of the bound view while WebGPU refuses the passes in the
 * mask, and compares with the texels of `state`. */
static void
converted_view_shows(const struct converted_view *v, uint64_t refused, int state, const char *when)
{
   refused_conversions = refused;
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   CHECK(!refused_conversions, "%s %s: no conversion was asked for", v->name, when);
   refused_conversions = 0;
   uint8_t px[4] = {0};
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   int want[4], wrong = 0;
   for (int i = 0; i < 4; ++i) {
      want[i] = converted_high[state][i / 2][i % 2] * v->scale;
      wrong += abs(px[i] - want[i]) > 2;
   }
   CHECK(!wrong, "%s %s (passes %llx): %02x,%02x and %02x,%02x, wanted %02x,%02x and %02x,%02x", v->name, when,
         (unsigned long long)refused, px[0], px[1], px[2], px[3], want[0], want[1], want[2], want[3]);
}

/* Without one of its passes the view keeps all its last texels. The next draw
 * has to show the new ones, although nothing was written in between. */
static void
converted_view_refused(const struct converted_view *v, int pass)
{
   GLuint textures[2];
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, CONVERTED_LEVELS, v->stored, 2, 2);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], v->view, 0, CONVERTED_LEVELS, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   converted_view_upload(v, textures, CONVERTED_OLD);
   converted_view_shows(v, 0, CONVERTED_OLD, "at first");
   converted_view_upload(v, textures, CONVERTED_NEW);
   converted_view_shows(v, 1ull << pass, CONVERTED_OLD, "without a pass");
   converted_view_shows(v, 0, CONVERTED_NEW, "after that");
   p_glDeleteTextures(2, textures);
}

static void
norm16_views_refused(void)
{
   static const struct converted_view views[] = {
      {"rgba8 as rg16", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_RG16, "rg", 1, 1},
      {"rg16 as rgba8", GL_RG16, GL_RG, GL_UNSIGNED_SHORT, GL_RGBA8, "ga", 1, 1},
      {"rg16 as rg16_snorm", GL_RG16, GL_RG, GL_UNSIGNED_SHORT, GL_RG16_SNORM, "rg", 2, 2},
   };
   GLuint vao, target, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
   p_glViewport(0, 0, 1, 1);
   for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
      const struct converted_view *v = &views[i];
      char fs[256];
      snprintf(fs, sizeof(fs), "#version 430 core\nuniform sampler2D tex; out vec4 color;\n"
               "void main() { color=vec4(texelFetch(tex,ivec2(0),0).%s,texelFetch(tex,ivec2(0),1).%s); }\n",
               v->channels, v->channels);
      const GLuint program = link_program("#version 430 core\n"
         "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
         "gl_Position=vec4(p*2.0-1.0,0,1); }\n", fs, v->name);
      p_glUseProgram(program);
      for (int pass = 0; pass < CONVERTED_LEVELS * v->passes; ++pass)
         converted_view_refused(v, pass);
      p_glUseProgram(0);
      p_glDeleteProgram(program);
   }
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "refused views: context failed");
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &target);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* What is written to stderr goes to a pipe until told_count puts it back and
 * counts a text in it. */
static int told_stderr = -1, told_log = -1;

static void
told_start(void)
{
   int ends[2];
   fflush(stderr);
   told_stderr = dup(STDERR_FILENO);
   const bool ready = told_stderr >= 0 && !pipe(ends);
   CHECK(ready, "stderr could not be taken");
   if (!ready)
      return;
   dup2(ends[1], STDERR_FILENO);
   close(ends[1]);
   told_log = ends[0];
}

static unsigned
told_count(const char *text)
{
   static char log[1 << 14];
   size_t length = 0;
   fflush(stderr);
   dup2(told_stderr, STDERR_FILENO);
   close(told_stderr);
   for (ssize_t got = 1; got > 0 && length < sizeof(log) - 1; length += got) {
      got = read(told_log, log + length, sizeof(log) - 1 - length);
      if (got < 0)
         break;
   }
   close(told_log);
   log[length] = 0;
   fputs(log, stderr);
   unsigned count = 0;
   for (const char *at = log; (at = strstr(at, text)); ++at)
      ++count;
   return count;
}

/* A program that stores to the first texel of the view in one of its stages. */
struct storing_stage {
   GLenum stage;
   const char *name, *layout, *body;
};

#define STORING_TRIANGLE "gl_Position=vec4(vec2((gl_VertexID<<1)&2,gl_VertexID&2)*2.0-1.0,0,1);"
#define STORING_VERTEX 0
#define STORING_FRAGMENT 1
static const struct storing_stage storing_stages[] = {
   [STORING_VERTEX] = {GL_VERTEX_SHADER, "vertex", "", STORING_TRIANGLE},
   [STORING_FRAGMENT] = {GL_FRAGMENT_SHADER, "fragment", "out vec4 color;", "color=vec4(0,1,0,1);"},
   {GL_TESS_CONTROL_SHADER, "tessellation control", "layout(vertices=3) out;",
    "gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position; gl_TessLevelInner[0]=1.0;"
    "gl_TessLevelOuter[0]=1.0; gl_TessLevelOuter[1]=1.0; gl_TessLevelOuter[2]=1.0;"},
   {GL_TESS_EVALUATION_SHADER, "tessellation evaluation", "layout(triangles) in;",
    "gl_Position=gl_in[0].gl_Position*gl_TessCoord.x+gl_in[1].gl_Position*gl_TessCoord.y"
    "+gl_in[2].gl_Position*gl_TessCoord.z;"},
   {GL_GEOMETRY_SHADER, "geometry", "layout(triangles) in; layout(triangle_strip,max_vertices=3) out;",
    "for (int i=0;i<3;++i) { gl_Position=gl_in[i].gl_Position; EmitVertex(); } EndPrimitive();"},
   {GL_COMPUTE_SHADER, "compute", "layout(local_size_x=1) in;", ""},
};

static bool
storing_program_has(GLenum stage, GLenum storing)
{
   if (stage == storing)
      return true;
   if (storing == GL_COMPUTE_SHADER)
      return false;
   if (stage == GL_VERTEX_SHADER || stage == GL_FRAGMENT_SHADER)
      return true;
   return (stage == GL_TESS_CONTROL_SHADER && storing == GL_TESS_EVALUATION_SHADER) ||
          (stage == GL_TESS_EVALUATION_SHADER && storing == GL_TESS_CONTROL_SHADER);
}

static GLuint
storing_program(const struct storing_stage *storing, const char *image, const char *use)
{
   const GLuint program = p_glCreateProgram();
   for (size_t i = 0; i < sizeof(storing_stages) / sizeof(storing_stages[0]); ++i) {
      const struct storing_stage *s = &storing_stages[i];
      if (!storing_program_has(s->stage, storing->stage))
         continue;
      char source[700];
      snprintf(source, sizeof(source), "#version 430 core\n%s\n%s\nvoid main() { %s %s }\n", s->layout,
               s == storing ? image : "", s->body, s == storing ? use : "");
      const GLuint shader = compile(s->stage, source);
      p_glAttachShader(program, shader);
      p_glDeleteShader(shader);
   }
   p_glLinkProgram(program);
   GLint linked = 0;
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   CHECK(linked, "the %s program did not link", storing->name);
   return program;
}

static void
storing_work(const struct storing_stage *storing)
{
   if (storing->stage == GL_COMPUTE_SHADER) {
      p_glDispatchCompute(1, 1, 1);
      return;
   }
   const bool patches = storing->stage == GL_TESS_CONTROL_SHADER || storing->stage == GL_TESS_EVALUATION_SHADER;
   p_glDrawArrays(patches ? GL_PATCHES : GL_TRIANGLES, 0, 3);
}

/* A view that is converted, bound as image 0. */
static void
storing_view(GLuint textures[2], GLenum access)
{
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16UI, 2, 1);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RGBA16, 0, 1, 0, 1);
   p_glBindImageTexture(0, textures[1], 0, GL_FALSE, 0, access, GL_RGBA16);
}

/* A store over new texels while WebGPU refuses the passes in the mask. It is
 * lost without one of its two, and the second texel keeps what it has either
 * way. Returns how many writes of the texture the driver counted. */
static uint64_t
converted_store(const struct storing_stage *storing, GLuint texture, uint64_t refused, unsigned base, const char *when)
{
   uint16_t want[8], got[8] = {0};
   for (int i = 0; i < 8; ++i)
      want[i] = (uint16_t)(base + i);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, want);
   const uint64_t serial = wink_test_written_serial(texture);
   refused_conversions = refused;
   storing_work(storing);
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, got);
   CHECK(!refused_conversions, "a %s store %s: no conversion was asked for", storing->name, when);
   refused_conversions = 0;
   const uint64_t writes = wink_test_written_serial(texture) - serial;
   if (!refused)
      memcpy(want, (uint16_t[4]){65535, 0, 65535, 0}, 4 * sizeof(want[0]));
   CHECK(!memcmp(got, want, sizeof(got)),
         "a %s store %s (passes %llx): %u,%u,%u,%u and %u,%u,%u,%u, wanted %u,%u,%u,%u and %u,%u,%u,%u",
         storing->name, when, (unsigned long long)refused, got[0], got[1], got[2], got[3], got[4], got[5], got[6],
         got[7], want[0], want[1], want[2], want[3], want[4], want[5], want[6], want[7]);
   return writes;
}

/* A draw that has nothing to do with the refused work. */
static void
plain_draw_shows(GLuint plain, const char *after)
{
   p_glUseProgram(plain);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4] = {0};
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px, 0, 255, 0), "a draw after a refused %s store: %u,%u,%u", after, px[0], px[1], px[2]);
}

#define LOST_STORE "an image store is lost"

/* Returns how often the driver said that a store is lost. */
static unsigned
converted_stores_refused(const struct storing_stage *storing, GLuint plain)
{
   const GLuint program = storing_program(storing, "layout(rgba16,binding=0) uniform writeonly image2D image;",
                                          "imageStore(image,ivec2(0),vec4(1,0,1,0));");
   GLuint textures[2];
   p_glUseProgram(program);
   storing_view(textures, GL_WRITE_ONLY);
   converted_store(storing, textures[0], 0, 1000, "at first");
   const uint64_t begun = converted_store(storing, textures[0], 1, 2000, "that is not begun");
   CHECK(!begun, "a %s store that is not begun: its texture was written", storing->name);
   plain_draw_shows(plain, storing->name);
   p_glUseProgram(program);
   const uint64_t copied = converted_store(storing, textures[0], 0, 3000, "after that");
   told_start();
   const uint64_t kept = converted_store(storing, textures[0], 2, 4000, "that is not finished");
   const unsigned told = told_count(LOST_STORE);
   /* The copy back to the texture is a write of its own. */
   CHECK(kept < copied, "a %s store that is not finished: its texels were copied all the same", storing->name);
   plain_draw_shows(plain, storing->name);
   p_glUseProgram(program);
   converted_store(storing, textures[0], 0, 5000, "at last");
   p_glDeleteTextures(2, textures);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   return told;
}

/* A draw whose image is refused gives back the render pipeline it made. The
 * cache keeps one of the first draw. With GEX_WGPU_NO_PIPELINE_CACHE in the
 * environment every draw makes its own. */
static void
refused_draws_keep_no_pipeline(const struct storing_stage *reading, const char *image, GLenum access, const char *use)
{
   const GLuint program = storing_program(reading, image, use);
   GLuint textures[2];
   p_glUseProgram(program);
   storing_view(textures, access);
   int64_t first = 0;
   for (int draw = 0; draw < 4; ++draw) {
      refused_conversions = 1;
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      CHECK(!refused_conversions, "a refused %s image: no conversion was asked for", reading->name);
      if (!draw)
         first = gex_wgpu_test_live_pipelines();
   }
   refused_conversions = 0;
   CHECK(gex_wgpu_test_live_pipelines() == first, "three draws with a refused %s image kept %lld pipelines",
         reading->name, (long long)(gex_wgpu_test_live_pipelines() - first));
   p_glDeleteTextures(2, textures);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

/* Two captures into one feedback buffer by a vertex shader that also stores.
 * One whose image is refused records nothing, and the next starts where it
 * would have. The room is in triangles. */
static void
feedback_after_refused_capture(uint64_t refused, int room, const float want[6], GLuint recorded, bool overflow)
{
   const char *const varying = "value";
   const GLuint program = p_glCreateProgram(), shader = compile(GL_VERTEX_SHADER, "#version 430 core\n"
      "layout(rgba16,binding=0) uniform writeonly image2D image; out float value;\n"
      "void main() { value=float(gl_VertexID+1); gl_Position=vec4(0,0,0,1);"
      " if (gl_VertexID==0) imageStore(image,ivec2(0),vec4(1)); }\n");
   p_glAttachShader(program, shader);
   p_glDeleteShader(shader);
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   p_glUseProgram(program);
   GLuint textures[2], buffer, queries[2], results[2] = {99, 99};
   storing_view(textures, GL_WRITE_ONLY);
   float got[6] = {0};
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
   p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_STATIC_DRAW);
   p_glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer, 0, room * 3 * (GLsizeiptr)sizeof(float));
   static const GLenum targets[2] = {GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, GL_TRANSFORM_FEEDBACK_OVERFLOW};
   p_glGenQueries(2, queries);
   p_glEnable(GL_RASTERIZER_DISCARD);
   for (int i = 0; i < 2; ++i)
      p_glBeginQuery(targets[i], queries[i]);
   p_glBeginTransformFeedback(GL_TRIANGLES);
   refused_conversions = refused;
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   CHECK(!refused_conversions, "feedback beside a refused store: no conversion was asked for");
   refused_conversions = 0;
   p_glDrawArrays(GL_TRIANGLES, 3, 3);
   p_glEndTransformFeedback();
   for (int i = 0; i < 2; ++i) {
      p_glEndQuery(targets[i]);
      p_glGetQueryObjectuiv(queries[i], GL_QUERY_RESULT, &results[i]);
   }
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
   CHECK(!memcmp(got, want, sizeof(got)) && results[0] == recorded && !!results[1] == overflow,
         "feedback of two draws, passes %llx refused in the first, room for %d: %g,%g,%g,%g,%g,%g, %u written, "
         "overflow %u, wanted %g,%g,%g,%g,%g,%g, %u, %d",
         (unsigned long long)refused, room, got[0], got[1], got[2], got[3], got[4], got[5], results[0], results[1],
         want[0], want[1], want[2], want[3], want[4], want[5], recorded, overflow);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glDeleteQueries(2, queries);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteTextures(2, textures);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

static void
feedback_after_refused_captures(void)
{
   enum { NONE = 0, FIRST_PASS = 1, SECOND_PASS = 2 };
   static const float both[6] = {1, 2, 3, 4, 5, 6}, first[6] = {1, 2, 3}, second[6] = {4, 5, 6};
   if (!offers_gl(46))
      return;
   feedback_after_refused_capture(NONE, 2, both, 2, false);
   feedback_after_refused_capture(NONE, 1, first, 1, true);
   feedback_after_refused_capture(FIRST_PASS, 2, second, 1, false);
   feedback_after_refused_capture(FIRST_PASS, 1, second, 1, false);
   /* The store is lost after the capture ran. */
   feedback_after_refused_capture(SECOND_PASS, 2, both, 2, false);
}

/* An image with stores that only its buffer has, while the copy to its texture
 * is refused once. What needs the texture then gets the old texel or is left
 * out, and the next use has the new one, although nothing was written since. */
#define REFUSED_UNREAD 0xdeadbeefu
#define REFUSED_BESIDE 0x0c0c0b0bu
enum refused_reader { READER_VIEW, READER_TEXTURE, READER_LOAD, REFUSED_READERS };

struct refused_copy {
   GLuint textures[2], result, store, readers[REFUSED_READERS];
};

/* Returns how often the driver says that it left out a dispatch. */
static unsigned
refused_copy_reads(const struct refused_copy *t, enum refused_reader reader, uint64_t refused, GLuint want,
                   const char *when)
{
   static const char *const names[REFUSED_READERS] = {"a view", "the texture", "an image load"};
   GLuint got = REFUSED_UNREAD;
   p_glBindTexture(GL_TEXTURE_2D, t->textures[reader == READER_VIEW]);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(got), &got, GL_DYNAMIC_DRAW);
   p_glUseProgram(t->readers[reader]);
   told_start();
   refused_conversions = refused;
   p_glDispatchCompute(1, 1, 1);
   CHECK(!refused_conversions, "refused copy: %s asked for no conversion", names[reader]);
   refused_conversions = 0;
   const unsigned told = told_count("dispatch declined (the texture of image 0");
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), &got);
   CHECK(got == want, "refused copy: %s %s has %08x, wanted %08x", names[reader], when, got, want);
   return told;
}

static void
refused_copy_stores(const struct refused_copy *t, GLuint word)
{
   p_glUseProgram(t->store);
   p_glUniform1ui(p_glGetUniformLocation(t->store, "word"), word);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
}

/* A draw that samples its own target. Without the newest texels it would write
 * old ones back, so it is left out. */
static void
refused_copy_drawn(const struct refused_copy *t, GLuint word)
{
   const GLuint program = link_program("#version 430 core\nvoid main() { " STORING_TRIANGLE " }\n",
      "#version 430 core\nlayout(binding=0) uniform sampler2D tex; out vec4 color;\n"
      "void main() { color=texelFetch(tex,ivec2(0),0); }\n", "refused copy");
   GLuint fbo, got[2] = {0};
   GLint before = 0;
   p_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &before);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->textures[0], 0);
   p_glViewport(0, 0, 2, 1);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[0]);
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(1, 0, 1, 1);
   for (int turn = 0; turn < 2; ++turn) {
      p_glUseProgram(program);
      refused_conversions = turn ? 0 : 1;
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      CHECK(!refused_conversions, "refused copy: a draw asked for no conversion");
      refused_conversions = 0;
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_UNSIGNED_SHORT, got);
      const GLuint drawn = turn ? word : REFUSED_BESIDE;
      CHECK(got[0] == word && got[1] == drawn, "refused copy: draw %d leaves %08x and %08x, wanted %08x and %08x", turn,
            got[0], got[1], word, drawn);
   }
   p_glDisable(GL_SCISSOR_TEST);
   p_glViewport(0, 0, 1, 1);
   p_glBindFramebuffer(GL_FRAMEBUFFER, before);
   p_glDeleteFramebuffers(1, &fbo);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

static void
packed_copy_refused(void)
{
#define REFUSED_CS "#version 430 core\nlayout(local_size_x=1) in;\n"
#define REFUSED_RESULT "layout(std430,binding=0) buffer Result { uint result; };\n"
   struct refused_copy t = {
      .store = view_compute_program(REFUSED_CS "layout(rg16,binding=0) uniform image2D image; uniform uint word;\n"
         "void main() { vec4 was=imageLoad(image,ivec2(0));\n"
         "imageStore(image,ivec2(0),was.x>2.0?was:vec4(unpackUnorm2x16(word),0,1)); }\n"),
      .readers = {
         view_compute_program(REFUSED_CS REFUSED_RESULT "layout(binding=0) uniform sampler2D tex;\n"
            "void main() { result=packUnorm4x8(texelFetch(tex,ivec2(0),0)); }\n"),
         view_compute_program(REFUSED_CS REFUSED_RESULT "layout(binding=0) uniform sampler2D tex;\n"
            "void main() { result=packUnorm2x16(texelFetch(tex,ivec2(0),0).rg); }\n"),
         view_compute_program(REFUSED_CS REFUSED_RESULT "layout(rg16,binding=0) uniform readonly image2D image;\n"
            "void main() { result=packUnorm2x16(imageLoad(image,ivec2(0)).rg); }\n"),
      },
   };
   static const GLuint first[2] = {0x20201010, REFUSED_BESIDE};
   p_glGenBuffers(1, &t.result);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, t.result);
   p_glGenTextures(2, t.textures);
   p_glBindTexture(GL_TEXTURE_2D, t.textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG16, 2, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RG, GL_UNSIGNED_SHORT, first);
   p_glTextureView(t.textures[1], GL_TEXTURE_2D, t.textures[0], GL_RGBA8, 0, 1, 0, 1);
   p_glBindImageTexture(0, t.textures[0], 0, GL_FALSE, 0, GL_READ_WRITE, GL_RG16);
   unsigned told = refused_copy_reads(&t, READER_VIEW, 0, first[0], "at first");
   refused_copy_stores(&t, 0x40403030);
   told += refused_copy_reads(&t, READER_VIEW, 1, first[0], "without the copy");
   told += refused_copy_reads(&t, READER_VIEW, 0, 0x40403030, "after that");
   refused_copy_stores(&t, 0x60605050);
   told += refused_copy_reads(&t, READER_TEXTURE, 1, 0x40403030, "without the copy");
   told += refused_copy_reads(&t, READER_TEXTURE, 0, 0x60605050, "after that");
   told += refused_copy_reads(&t, READER_VIEW, 0, 0x60605050, "after the texture");
   CHECK(!told, "refused copy: %u dispatches that sample were left out", told);
   refused_copy_stores(&t, 0x80807070);
   told = refused_copy_reads(&t, READER_LOAD, 1, REFUSED_UNREAD, "without the copy");
   CHECK(told == 1, "refused copy: the driver said %u times that it left out a dispatch", told);
   told = refused_copy_reads(&t, READER_LOAD, 0, 0x80807070, "after that");
   CHECK(!told, "refused copy: a dispatch was left out for nothing");
   refused_copy_stores(&t, 0xa0a09090);
   refused_copy_drawn(&t, 0xa0a09090);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(0);
   p_glDeleteTextures(2, t.textures);
   p_glDeleteBuffers(1, &t.result);
   p_glDeleteProgram(t.store);
   for (int i = 0; i < REFUSED_READERS; ++i)
      p_glDeleteProgram(t.readers[i]);
#undef REFUSED_CS
#undef REFUSED_RESULT
}

static void
norm16_stores_refused(void)
{
   void (*const patch_parameter)(GLenum, GLint) =
      (void (*)(GLenum, GLint))wink_get_proc_address("glPatchParameteri");
   GLuint vao, target, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
   p_glViewport(0, 0, 1, 1);
   p_glClearColor(1, 0, 0, 1);
   patch_parameter(GL_PATCH_VERTICES, 3);
   const GLuint plain = storing_program(&storing_stages[STORING_FRAGMENT], "", "");
   static unsigned told;
   for (size_t i = 0; i < sizeof(storing_stages) / sizeof(storing_stages[0]); ++i)
      told += converted_stores_refused(&storing_stages[i], plain);
   CHECK(told == 1, "the driver said %u times that a store is lost", told);
   refused_draws_keep_no_pipeline(&storing_stages[STORING_FRAGMENT],
                                  "layout(rgba16,binding=0) uniform writeonly image2D image;", GL_WRITE_ONLY,
                                  "imageStore(image,ivec2(0),vec4(1));");
   refused_draws_keep_no_pipeline(&storing_stages[STORING_VERTEX],
                                  "layout(rgba16,binding=0) uniform readonly image2D image;", GL_READ_ONLY,
                                  "gl_Position.z=imageLoad(image,ivec2(0)).x*0.5;");
   feedback_after_refused_captures();
   packed_copy_refused();
   plain_draw_shows(plain, "vertex or fragment");
   p_glClearColor(0, 0, 0, 0);
   p_glUseProgram(0);
   p_glDeleteProgram(plain);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "refused stores: context failed");
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &target);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}
#endif

/* A float texture, drawn into through a view of another format class and then
 * read as itself, with a barrier and nothing else in between: by an image load
 * and a texel fetch in a dispatch and in the next draw to the view, by a copy
 * and into a buffer. The view stays bound, or the window was bound meanwhile.
 * The draw's image is writable, which is the one read that joins the batch. */
static void
view_target_barriers(void)
{
   enum { LOADED, FETCHED, COPIED, PACKED, DRAW_LOADED, DRAW_FETCHED, READS };
   static const char *const reads[READS] = {"loaded", "fetched", "copied", "packed",
                                            "loaded by a draw", "fetched by a draw"};
   static const struct {
      GLenum format;
      const char *name, *output, *value;
   } views[] = {
      {GL_R32UI, "r32ui", "uvec4", "uvec4(bits)"},
      {GL_RG16, "rg16", "vec4", "vec4(unpackUnorm2x16(bits),0,1)"},
   };
   enum { VIEWS = sizeof(views) / sizeof(views[0]) };
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in; layout(r32f,binding=0) uniform readonly image2D image;\n"
      "uniform sampler2D tex; uniform bool fetched;\n"
      "layout(std430,binding=0) buffer Result { float result; };\n"
      "void main() { result=fetched?texelFetch(tex,ivec2(0),0).r:imageLoad(image,ivec2(0)).r; }\n";
   const float zeros[2] = {0, 0};
   GLuint vao, fbo, result, textures[2 + VIEWS], draws[VIEWS][2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &result);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, result);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_COPY);
   p_glGenTextures(2 + VIEWS, textures);
   for (int i = 1; i >= 0; --i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 2, 1);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED, GL_FLOAT, zeros);
   }
   for (unsigned v = 0; v < VIEWS; ++v) {
      static const char *const sources[2] = {
         "layout(r32f,binding=0) uniform image2D image;\n"
         "float value() { imageStore(image,ivec2(-1),vec4(0)); return imageLoad(image,ivec2(0)).r; }\n",
         "uniform sampler2D tex; float value() { return texelFetch(tex,ivec2(0),0).r; }\n"};
      for (int i = 0; i < 2; ++i) {
         char fs[600];
         snprintf(fs, sizeof(fs), "#version 430 core\nuniform uint given; uniform bool read; out %s color;\n%s"
                  "void main() { uint bits=read?floatBitsToUint(value()):given; color=%s; }\n",
                  views[v].output, sources[i], views[v].value);
         draws[v][i] = link_program("#version 430 core\nvoid main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
                                    "gl_Position=vec4(p*2.0-1.0,0,1); }\n", fs, "view target barriers");
      }
      p_glTextureView(textures[2 + v], GL_TEXTURE_2D, textures[0], views[v].format, 0, 1, 0, 1);
   }
   const GLuint reader = view_compute_program(cs);
   p_glBindImageTexture(0, textures[0], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
   p_glGenFramebuffers(1, &fbo);
   for (unsigned n = 0; n < VIEWS * READS * 2; ++n) {
      const unsigned v = n / (READS * 2), read = n / 2 % READS;
      const bool bound = n % 2 == 0;
      const float want = n + 1;
      const GLuint draw = draws[v][read == DRAW_FETCHED];
      uint32_t word;
      memcpy(&word, &want, 4);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[2 + v], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "view target barriers: %s incomplete", views[v].name);
      p_glViewport(0, 0, 1, 1);
      p_glUseProgram(draw);
      p_glUniform1ui(p_glGetUniformLocation(draw, "given"), word);
      p_glUniform1i(p_glGetUniformLocation(draw, "read"), 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      if (!bound)
         p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glMemoryBarrier(read == FETCHED || read == DRAW_FETCHED ? GL_TEXTURE_FETCH_BARRIER_BIT
                                                                : GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      float got = -1, texels[2] = {-1, -1};
      if (read == COPIED) {
         p_glCopyImageSubData(textures[0], GL_TEXTURE_2D, 0, 0, 0, 0, textures[1],
                              GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
         p_glBindTexture(GL_TEXTURE_2D, textures[1]);
         p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, texels);
         p_glBindTexture(GL_TEXTURE_2D, textures[0]);
         got = texels[0];
      } else if (read >= DRAW_LOADED) {
         /* Writes what it read from the first texel to the second. */
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         p_glViewport(1, 0, 1, 1);
         p_glUniform1i(p_glGetUniformLocation(draw, "read"), 1);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, texels);
         got = texels[1];
      } else {
         if (read == PACKED) {
            p_glBindBuffer(GL_PIXEL_PACK_BUFFER, result);
            p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, NULL);
            p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
         } else {
            p_glUseProgram(reader);
            p_glUniform1i(p_glGetUniformLocation(reader, "fetched"), read == FETCHED);
            p_glDispatchCompute(1, 1, 1);
         }
         p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
         p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 4, &got);
      }
      CHECK(got == want, "view target barriers: %s, %s with the %s bound: %g, wanted %g",
            views[v].name, reads[read], bound ? "view" : "window", got, want);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "view target barriers: context failed");
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glDeleteProgram(reader);
   for (unsigned v = 0; v < 2 * VIEWS; ++v)
      p_glDeleteProgram(draws[v / 2][v % 2]);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2 + VIEWS, textures);
   p_glDeleteBuffers(1, &result);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* One program that stores without naming a format, into a texture of the unit's
 * format and through a view of an integer one: the first takes the store as it
 * is, the second has it packed. In both orders, each with a new program. */
static void
norm16_open_store_backings(void)
{
   static const char *cs =
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "uniform writeonly image2D image;\n"
      "void main() { imageStore(image,ivec2(0),vec4(1)); }\n";
   static const struct {
      const char *name;
      GLenum stored, format;
   } backings[2] = {
      {"texture", GL_RGBA16, GL_RGBA},
      {"view", GL_RGBA16UI, GL_RGBA_INTEGER},
   };
   for (int first = 0; first < 2; ++first) {
      const GLuint program = view_compute_program(cs);
      p_glUseProgram(program);
      for (int turn = 0; turn < 2; ++turn) {
         const int b = first ^ turn;
         const uint16_t zeros[4] = {0};
         GLuint textures[2];
         p_glGenTextures(2, textures);
         p_glBindTexture(GL_TEXTURE_2D, textures[0]);
         p_glTexStorage2D(GL_TEXTURE_2D, 1, backings[b].stored, 1, 1);
         p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, backings[b].format,
                           GL_UNSIGNED_SHORT, zeros);
         p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RGBA16, 0, 1, 0, 1);
         p_glBindImageTexture(0, textures[b], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16);
         p_glDispatchCompute(1, 1, 1);
         p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
         uint16_t got[4] = {0};
         p_glGetTexImage(GL_TEXTURE_2D, 0, backings[b].format, GL_UNSIGNED_SHORT, got);
         CHECK(got[0] == 65535 && got[1] == 65535 && got[2] == 65535 && got[3] == 65535,
               "norm16 open store backings: %s %s is %u,%u,%u,%u", turn ? "then" : "first",
               backings[b].name, got[0], got[1], got[2], got[3]);
         p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16);
         p_glBindTexture(GL_TEXTURE_2D, 0);
         p_glDeleteTextures(2, textures);
      }
      p_glUseProgram(0);
      p_glDeleteProgram(program);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "norm16 open store backings: context failed");
}

/* std430 keeps the unreferenced block active at GL link time. Only ten
 * buffers are used. Slot 10 must still read its own bit past the hole. */
static void
unused_storage_block(void)
{
#define INPUT(n) "layout(std430,binding=" #n ") readonly buffer B" #n " { uint v" #n "; };\n"
#define INPUTS "#version 430 core\n" \
   INPUT(1) INPUT(2) INPUT(3) INPUT(4) INPUT(5) \
   INPUT(6) INPUT(7) INPUT(8) INPUT(9) INPUT(10) \
   "uint bits() { return v1|v2|v3|v4|v6|v7|v8|v9|v10; }\n"
   const char *vs = INPUTS INPUT(0)
      "flat out uint mask; void main() { mask = v0 | bits();"
      " vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);"
      " gl_Position = vec4(p*2.0-1.0,0,1); }";
   const char *fs = "#version 430 core\n"
      "flat in uint mask; out vec4 color; void main() {"
      " color = mask == 0x7dfu ? vec4(0,1,0,1) : vec4(1,0,0,1); }";
   const char *cs = INPUTS
      "layout(local_size_x=1) in; layout(std430,binding=0) buffer Result { uint v0; };"
      "void main() { v0 |= bits(); }";
#undef INPUTS
#undef INPUT
   enum { BLOCKS = 11 };
   GLuint buffers[BLOCKS], vao;
   const GLuint draw = link_program(vs, fs, "unused storage block");
   const GLuint compute = view_compute_program(cs);
   p_glGenBuffers(BLOCKS, buffers);
   for (unsigned i = 0; i < BLOCKS; ++i) {
      const GLuint data[4] = {1u << i};
      p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
      p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(data), data, GL_DYNAMIC_COPY);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
   }

   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glClearColor(0, 0, 1, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glUseProgram(draw);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 0, 255, 0), "unused vertex block read %u,%u,%u", px[0], px[1], px[2]);

   p_glUseProgram(compute);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   GLuint mask = 0;
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(mask), &mask);
   CHECK(mask == 0x7dfu, "unused compute block read 0x%x, wanted 0x7df", mask);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "unused block context failed");

   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(BLOCKS, buffers);
   p_glDeleteProgram(draw);
   p_glDeleteProgram(compute);
}

static void
dispatch_image_views(GLint offset, GLuint src, GLuint first, GLuint second, int x)
{
   p_glBindImageTexture(0, src, 0, GL_TRUE, 0, GL_READ_WRITE, GL_RGBA8);
   p_glBindImageTexture(1, first, 0, GL_TRUE, 0, GL_READ_WRITE, GL_RGBA8);
   p_glBindImageTexture(2, second, 0, GL_TRUE, 0, GL_READ_WRITE, GL_RGBA8);
   p_glUniform1i(offset, x);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
}

static void
compute_image_aliases(void)
{
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in; uniform int offset;\n"
      "layout(rgba8,binding=0) readonly uniform image2D src;\n"
      "layout(rgba8,binding=1) writeonly uniform image2D first;\n"
      "layout(rgba8,binding=2) writeonly uniform image2D second;\n"
      "void main() { vec4 v=imageLoad(src,ivec2(0));\n"
      "imageStore(first,ivec2(0),v.gbar);\n"
      "if (offset>0) imageStore(second,ivec2(offset,0),v.bgra); }\n";
   const GLuint program = view_compute_program(cs);
   p_glUseProgram(program);
   const GLint offset = p_glGetUniformLocation(program, "offset");
   const uint8_t seed[4] = {10, 20, 30, 40};
   GLuint texture, views[3];
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D, texture);
   p_glTexStorage2D(GL_TEXTURE_2D, 8, GL_RGBA8, 146, 146);
   p_glTexSubImage2D(GL_TEXTURE_2D, 6, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seed);
   p_glGenTextures(3, views);
   for (unsigned i = 0; i < 3; ++i)
      p_glTextureView(views[i], GL_TEXTURE_2D, texture, GL_RGBA8, 5 + i, 1, 0, 1);

   /* An odd mip tail binds the last level twice. Then split the outputs
    * and alias them again with both stores active, without a CPU readback. */
   dispatch_image_views(offset, views[1], views[2], views[2], 0);
   dispatch_image_views(offset, views[2], views[1], views[0], 3);
   dispatch_image_views(offset, views[1], views[0], views[0], 1);

   uint8_t px[16][4] = {0};
   p_glGetTexImage(GL_TEXTURE_2D, 7, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(!memcmp(px[0], (uint8_t[]){20,30,40,10}, 4),
         "compute tail read %u,%u,%u,%u", px[0][0], px[0][1], px[0][2], px[0][3]);
   p_glGetTexImage(GL_TEXTURE_2D, 5, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(!memcmp(px[0], (uint8_t[]){40,10,20,30}, 4) &&
         !memcmp(px[1], (uint8_t[]){10,40,30,20}, 4) &&
         !memcmp(px[3], (uint8_t[]){40,30,20,10}, 4),
         "compute alias red channels read %u,%u,%u", px[0][0], px[1][0], px[3][0]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "compute image alias context failed");
   for (unsigned i = 0; i < 3; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteTextures(3, views);
   p_glDeleteTextures(1, &texture);
}

static void
packed_image_multimip(void)
{
   const char *r8_cs = "#version 430 core\n"
      "layout(local_size_x=1,local_size_y=1) in;\n"
      "layout(r8,binding=0) readonly uniform image2D src;\n"
      "layout(r8,binding=1) writeonly uniform image2D out1;\n"
      "layout(r8,binding=2) writeonly uniform image2D out2;\n"
      "void main() {\n"
      "  ivec2 p=ivec2(gl_GlobalInvocationID.xy);\n"
      "  ivec2 s1=imageSize(out1);\n"
      "  if (p.x<s1.x && p.y<s1.y) {\n"
      "    float v=0.25*(imageLoad(src,p*2).r+imageLoad(src,p*2+ivec2(1,0)).r\n"
      "      +imageLoad(src,p*2+ivec2(0,1)).r+imageLoad(src,p*2+ivec2(1,1)).r);\n"
      "    imageStore(out1,p,vec4(v,0.0,0.0,1.0));\n"
      "  }\n"
      "  ivec2 s2=imageSize(out2);\n"
      "  if (p.x<s2.x && p.y<s2.y) {\n"
      "    float sum=0.0;\n"
      "    for (int dy=0;dy<4;++dy) for (int dx=0;dx<4;++dx)\n"
      "      sum+=imageLoad(src,p*4+ivec2(dx,dy)).r;\n"
      "    imageStore(out2,p,vec4(sum/16.0,0.0,0.0,1.0));\n"
      "  }\n"
      "}\n";
   const char *r16f_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(r16f,binding=0) writeonly uniform image2D small_mip;\n"
      "layout(r16f,binding=1) writeonly uniform image2D large_mip;\n"
      "void main() {\n"
      "  imageStore(small_mip,ivec2(0,0),vec4(0.5,0.0,0.0,1.0));\n"
      "  imageStore(large_mip,ivec2(0,0),vec4(0.75,0.0,0.0,1.0));\n"
      "}\n";
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "uniform sampler2D tex; out vec4 color;\n"
      "void main() { color=vec4(textureLod(tex,vec2(0.25,0.5),3.0).r,"
      "textureLod(tex,vec2(0.75,0.5),3.0).r,textureLod(tex,vec2(0.5),4.0).r,1.0); }\n";
   const GLuint r8_prog = view_compute_program(r8_cs);
   const GLuint r16f_prog = view_compute_program(r16f_cs);
   const GLuint sample_prog = link_program(vs, fs, "packed multimip sample");
   GLuint r8_tex, r8_views[5], r16f_tex, vao;
   p_glGenVertexArrays(1, &vao);
   p_glGenTextures(1, &r8_tex);
   p_glBindTexture(GL_TEXTURE_2D, r8_tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 5, GL_R8, 16, 16);
   uint8_t base[16 * 16];
   for (unsigned y = 0; y < 16; ++y)
      for (unsigned x = 0; x < 16; ++x)
         base[y * 16 + x] = x < 8 ? 200 : 80;
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 16, GL_RED, GL_UNSIGNED_BYTE, base);
   p_glGenTextures(5, r8_views);
   for (unsigned m = 0; m < 5; ++m)
      p_glTextureView(r8_views[m], GL_TEXTURE_2D, r8_tex, GL_R8, m, 1, 0, 1);

   p_glUseProgram(r8_prog);
   p_glBindImageTexture(0, r8_views[0], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindImageTexture(1, r8_views[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindImageTexture(2, r8_views[2], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glDispatchCompute(8, 8, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   p_glBindImageTexture(0, r8_views[2], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindImageTexture(1, r8_views[3], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindImageTexture(2, r8_views[4], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glDispatchCompute(2, 2, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT |
                     GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t m1[8 * 8] = {0}, m2[4 * 4] = {0}, m3[2 * 2] = {0}, m4[1] = {0};
   p_glBindTexture(GL_TEXTURE_2D, r8_tex);
   p_glGetTexImage(GL_TEXTURE_2D, 1, GL_RED, GL_UNSIGNED_BYTE, m1);
   p_glGetTexImage(GL_TEXTURE_2D, 2, GL_RED, GL_UNSIGNED_BYTE, m2);
   p_glGetTexImage(GL_TEXTURE_2D, 3, GL_RED, GL_UNSIGNED_BYTE, m3);
   p_glGetTexImage(GL_TEXTURE_2D, 4, GL_RED, GL_UNSIGNED_BYTE, m4);
   CHECK(abs((int)m1[0] - 200) <= 2 && abs((int)m1[7] - 80) <= 2 &&
         abs((int)m2[0] - 200) <= 2 && abs((int)m2[3] - 80) <= 2 &&
         abs((int)m3[0] - 200) <= 2 && abs((int)m3[1] - 80) <= 2 &&
         abs((int)m4[0] - 140) <= 2,
         "packed r8 multimip read m1=%u/%u m2=%u/%u m3=%u/%u m4=%u",
         m1[0], m1[7], m2[0], m2[3], m3[0], m3[1], m4[0]);

   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glBindVertexArray(vao);
   p_glUseProgram(sample_prog);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, r8_tex);
   p_glUniform1i(p_glGetUniformLocation(sample_prog, "tex"), 0);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4] = {0};
   read_center(px, W, H);
   CHECK(near(px, 200, 80, 140),
         "packed r8 mip sample read %u,%u,%u, wanted 200,80,140",
         px[0], px[1], px[2]);

   /* Smaller mip bound before larger mip on two writable r16f slots. */
   p_glGenTextures(1, &r16f_tex);
   p_glBindTexture(GL_TEXTURE_2D, r16f_tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 3, GL_R16F, 8, 8);
   p_glUseProgram(r16f_prog);
   p_glBindImageTexture(0, r16f_tex, 2, GL_FALSE, 0, GL_WRITE_ONLY, GL_R16F);
   p_glBindImageTexture(1, r16f_tex, 1, GL_FALSE, 0, GL_WRITE_ONLY, GL_R16F);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   float f1[4 * 4] = {0}, f2[2 * 2] = {0};
   p_glGetTexImage(GL_TEXTURE_2D, 1, GL_RED, GL_FLOAT, f1);
   p_glGetTexImage(GL_TEXTURE_2D, 2, GL_RED, GL_FLOAT, f2);
   CHECK(fabsf(f1[0] - 0.75f) < 0.02f && fabsf(f2[0] - 0.5f) < 0.02f,
         "packed r16f small-before-large read %.3f, %.3f", f1[0], f2[0]);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "packed multimip context failed");
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
   for (unsigned i = 0; i < 3; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(r8_prog);
   p_glDeleteProgram(r16f_prog);
   p_glDeleteProgram(sample_prog);
   p_glDeleteTextures(5, r8_views);
   p_glDeleteTextures(1, &r8_tex);
   p_glDeleteTextures(1, &r16f_tex);
}

static void
packed_image_aliases(void)
{
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in; uniform int second_x;\n"
      "layout(r8,binding=0) readonly uniform image2D src;\n"
      "layout(r8,binding=1) writeonly uniform image2D first;\n"
      "layout(r8,binding=2) writeonly uniform image2D second;\n"
      "void main() {\n"
      "  float v=imageLoad(src,ivec2(0)).r;\n"
      "  imageStore(first,ivec2(0,0),vec4(v,0.0,0.0,1.0));\n"
      "  if (second_x>0)\n"
      "    imageStore(second,ivec2(second_x,0),vec4(v*0.5,0.0,0.0,1.0));\n"
      "}\n";
   const GLuint prog = view_compute_program(cs);
   const GLint second_x = p_glGetUniformLocation(prog, "second_x");
   GLuint tex, views[4];
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 4, GL_R8, 8, 8);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
   uint8_t m0[8 * 8], m2[2 * 2];
   memset(m0, 200, sizeof(m0));
   memset(m2, 160, sizeof(m2));
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RED, GL_UNSIGNED_BYTE, m0);
   p_glTexSubImage2D(GL_TEXTURE_2D, 2, 0, 0, 2, 2, GL_RED, GL_UNSIGNED_BYTE, m2);
   p_glGenTextures(4, views);
   for (unsigned m = 0; m < 4; ++m)
      p_glTextureView(views[m], GL_TEXTURE_2D, tex, GL_R8, m, 1, 0, 1);

   p_glUseProgram(prog);
   /* Odd mip tail: last level bound to both writable packed outputs. */
   p_glBindImageTexture(0, views[2], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindImageTexture(1, views[3], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindImageTexture(2, views[3], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glUniform1i(second_x, 0);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   /* Distinct mips: switch back to the base module between aliased passes. */
   p_glBindImageTexture(0, views[0], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindImageTexture(1, views[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindImageTexture(2, views[2], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glUniform1i(second_x, 1);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   /* Switch back to the cached shared variant: both aliased outputs active on
    * adjacent bytes of the same 32-bit word. */
   p_glBindImageTexture(0, views[0], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindImageTexture(1, views[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindImageTexture(2, views[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glUniform1i(second_x, 1);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t tail[1] = {0}, m2_out[2 * 2] = {0}, m1[4 * 4] = {0};
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glGetTexImage(GL_TEXTURE_2D, 3, GL_RED, GL_UNSIGNED_BYTE, tail);
   p_glGetTexImage(GL_TEXTURE_2D, 2, GL_RED, GL_UNSIGNED_BYTE, m2_out);
   p_glGetTexImage(GL_TEXTURE_2D, 1, GL_RED, GL_UNSIGNED_BYTE, m1);
   CHECK(abs((int)tail[0] - 160) <= 2,
         "packed r8 odd mip tail read %u, wanted 160", tail[0]);
   CHECK(abs((int)m2_out[1] - 100) <= 2,
         "packed r8 distinct mip switch read %u, wanted 100", m2_out[1]);
   CHECK(abs((int)m1[0] - 200) <= 2 && abs((int)m1[1] - 100) <= 2,
         "packed r8 aliased word read %u,%u, wanted 200,100", m1[0], m1[1]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "packed image alias context failed");

   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
   for (unsigned i = 0; i < 3; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(4, views);
   p_glDeleteTextures(1, &tex);
}

/* The R32F parent stores one normalized pair per word. Exercise
 * nonzero layer offsets and padded rows. */
static void
packed_norm16_roundtrip(GLuint prog, GLenum format, bool compute)
{
   enum { WIDTH = 80, HEIGHT = 3, LAYERS = 4 };
   uint32_t words[LAYERS][HEIGHT][WIDTH];
   for (unsigned i = 0; i < LAYERS; ++i)
      memset(words[i], 0x30 + i, sizeof(words[i]));
   words[2][1][71] = 0x4000a000u;
   words[2][0][5] = 0x40008000u; /* Preserve the alternate SNORM -1. */
   GLuint textures[2];
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, WIDTH, HEIGHT, LAYERS);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, WIDTH, HEIGHT, LAYERS,
                     GL_RED, GL_FLOAT, words);
   p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], format, 0, 1, 1, 2);
   p_glBindImageTexture(0, textures[1], 0, GL_TRUE, 0, GL_READ_WRITE, format);
   p_glUseProgram(prog);
   if (compute)
      p_glDispatchCompute(1, 1, 1);
   else
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   uint32_t result[LAYERS][HEIGHT][WIDTH] = {0};
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED, GL_FLOAT, result);
   words[1][2][69] = 0xa0004000u;
   CHECK(!memcmp(words, result, sizeof(words)),
         "packed image %#x: target %#x, untouched %#x, wanted %#x and %#x", format,
         result[1][2][69], result[2][0][5], words[1][2][69], words[2][0][5]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed norm16 context failed");
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glUseProgram(0);
   p_glDeleteTextures(2, textures);
   p_glDeleteProgram(prog);
}

static void
packed_norm16_view(void)
{
   const char *vs = "#version 430 core\n"
      "void main(){ vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);"
      "gl_Position = vec4(p * 2.0 - 1.0, 0, 1); }";
   const char *fs = "#version 430 core\n"
      "layout(binding=0, rg16) uniform image2DArray img;\n"
      "out vec4 color; void main(){ color = vec4(1);"
      "if (all(equal(ivec2(gl_FragCoord.xy),ivec2(0)))) {"
      "vec4 v = imageLoad(img, ivec3(71, 1, 1));"
      "imageStore(img, ivec3(69, 2, 0), v.yxzw); }}";
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in; layout(binding=0, rg16_snorm) uniform image2DArray img;\n"
      "void main(){ vec4 v = imageLoad(img, ivec3(71, 1, 1));"
      "imageStore(img, ivec3(69, 2, 0), v.yxzw); }";
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   packed_norm16_roundtrip(link_program(vs, fs, "packed norm16 view"), GL_RG16, false);
   packed_norm16_roundtrip(view_compute_program(cs), GL_RG16_SNORM, true);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* Both writable views share one buffer. Check their independent decoding
 * before storing to distinct words through each view. */
static void
packed_norm16_mixed(void)
{
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(binding=0, rg16) uniform image2D u;\n"
      "layout(binding=1, rg16_snorm) uniform image2D s;\n"
      "void main(){ vec4 a = imageLoad(u, ivec2(0));"
      "vec4 b = imageLoad(s, ivec2(0));"
      "if (a.x > 0.6 && b.x < -0.7) {"
      "imageStore(u, ivec2(1,0), vec4(a.y, 0.5, 0, 0));"
      "imageStore(s, ivec2(2,0), vec4(b.y, -0.5, 0, 0)); }}";
   const GLuint prog = view_compute_program(cs);
   p_glUseProgram(prog);
   const GLenum views[] = {GL_RG16, GL_RG16_SNORM};
   const struct { GLenum parent, format, type; } cases[] = {
      {GL_R32F, GL_RED, GL_FLOAT},
      {GL_RG16, GL_RG, GL_UNSIGNED_SHORT},
   };
   for (unsigned i = 0; i < 2; i++) {
      enum { WIDTH = 80 };
      uint32_t words[WIDTH] = {0x4000a000u, 0, 0, 0x40008000u};
      GLuint tex[3];
      p_glGenTextures(3, tex);
      p_glBindTexture(GL_TEXTURE_2D, tex[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, cases[i].parent, WIDTH, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, 1, cases[i].format, cases[i].type, words);
      for (unsigned j = 0; j < 2; ++j) {
         p_glTextureView(tex[j+1], GL_TEXTURE_2D, tex[0], views[j], 0, 1, 0, 1);
         p_glBindImageTexture(j, tex[j+1], 0, GL_FALSE, 0, GL_READ_WRITE, views[j]);
      }
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      uint32_t got[WIDTH] = {0};
      p_glGetTexImage(GL_TEXTURE_2D, 0, cases[i].format, cases[i].type, got);
      words[1] = 0x80004000u;
      words[2] = 0xc0004000u;
      CHECK(!memcmp(words, got, sizeof(words)),
            "mixed norm16 parent %#x read %#x %#x %#x %#x", cases[i].parent,
            got[0], got[1], got[2], got[3]);
      CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "mixed norm16 context failed");
      for (unsigned j = 0; j < 2; ++j)
         p_glBindImageTexture(j, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
      p_glDeleteTextures(3, tex);
   }
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
}

static void
compute_layer_aliases(void)
{
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(binding=0) writeonly uniform image2D a;\n"
      "layout(binding=2) writeonly uniform image2D b;\n"
      "layout(binding=3) writeonly uniform image2D c;\n"
      "void main() { imageStore(a,ivec2(0),vec4(1,0,0,1));\n"
      "imageStore(b,ivec2(1,0),vec4(0,1,0,1));\n"
      "imageStore(c,ivec2(2,0),vec4(0,0,1,1)); }\n";
   const GLuint program = view_compute_program(cs);
   p_glUseProgram(program);
   GLuint texture;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, 3, 1, 2);
   p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glBindImageTexture(3, texture, 0, GL_FALSE, 1, GL_WRITE_ONLY, GL_RGBA8);
   for (int layer = 0; layer < 2; ++layer) {
      p_glBindImageTexture(2, texture, 0, GL_FALSE, layer, GL_WRITE_ONLY, GL_RGBA8);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   }
   uint8_t px[2][3][4] = {0};
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px[0][0], 255, 0, 0) && near(px[0][1], 0, 255, 0) &&
         near(px[1][1], 0, 255, 0) && near(px[1][2], 0, 0, 255),
         "compute layer alias read %u,%u,%u,%u",
         px[0][0][0], px[0][1][1], px[1][1][1], px[1][2][2]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "compute layer alias context failed");
   for (unsigned i = 0; i < 4; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteTextures(1, &texture);
}

static int
r11g11b10_vec4_close(const float got[4], float r, float g, float b, float a)
{
   return fabsf(got[0] - r) <= 1e-3f && fabsf(got[1] - g) <= 1e-3f &&
          fabsf(got[2] - b) <= 1e-3f && fabsf(got[3] - a) <= 1e-3f;
}

static void
r11g11b10_read_dispatch(GLuint program, GLuint ssbo, GLuint tex,
                        GLint layer, float out_vals[2][4])
{
   const float sentinel[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(sentinel), sentinel);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glBindImageTexture(1, tex, 0, GL_FALSE, layer, GL_READ_ONLY, GL_R11F_G11F_B10F);
   p_glUseProgram(program);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 8 * sizeof(float), out_vals);
}

/* EEVEE binds pooled 32-bit textures (GL_R32F / GL_R32UI) as read-only and
 * read-write GL_R11F_G11F_B10F shader images. WebGPU has no storage texture
 * format for RG11B10Ufloat, so a read-only alias must use a sampleable texture
 * alias while read-write uses the packed buffer path and invalidates cached
 * reads on the same texture. */
static void
r11g11b10_image_alias(void)
{
   const char *read_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(r11f_g11f_b10f, binding=1) readonly uniform image2D src;\n"
      "layout(std430, binding=0) writeonly buffer Out { vec4 values[2]; };\n"
      "void main() {\n"
      "  values[0] = imageLoad(src, ivec2(0, 0));\n"
      "  values[1] = imageLoad(src, ivec2(1, 0));\n"
      "}\n";
   const char *rw_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(r11f_g11f_b10f, binding=0) uniform image2D img;\n"
      "void main() {\n"
      "  vec4 v = imageLoad(img, ivec2(0, 0));\n"
      "  imageStore(img, ivec2(0, 0), vec4(v.r + 0.25, v.g + 0.5, v.b + 0.25, 1.0));\n"
      "}\n";
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *fs = "#version 430 core\n"
      "layout(r11f_g11f_b10f, binding=0) readonly uniform image2D src;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(imageLoad(src, ivec2(0, 0)).rgb, 1.0); }\n";

   /* Packed R11F_G11F_B10F words whose IEEE-754 float32 bit patterns are
    * finite normal floats (exponents 0xd0 and 0xe0):
    *   word0 = (0.5, 1.0, 0.25) -> 0x681e0380
    *   word1 = (2.0, 0.75, 0.5) -> 0x701d0400
    *   updated0 = (0.75, 1.5, 0.5) -> 0x701f03a0 */
   const uint32_t init_words[2] = {0x681e0380u, 0x701d0400u};
   const uint32_t expected_updated = 0x701f03a0u;

   const GLuint read_prog = view_compute_program(read_cs);
   const GLuint rw_prog = view_compute_program(rw_cs);
   const GLuint draw_prog = link_program(vs, fs, "r11g11b10 fragment alias");

   GLuint ssbo = 0, vao = 0, tex_r32f = 0, tex_r32ui = 0, tex_arr = 0;
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, 8 * sizeof(float), NULL, GL_DYNAMIC_READ);
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);

   p_glGenTextures(1, &tex_r32f);
   p_glBindTexture(GL_TEXTURE_2D, tex_r32f);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 2, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED, GL_FLOAT, init_words);

   /* 1. Compute read-only r11g11b10_float alias over r32_float 2D texture. */
   float out_vals[2][4] = {{0}};
   r11g11b10_read_dispatch(read_prog, ssbo, tex_r32f, 0, out_vals);
   CHECK(r11g11b10_vec4_close(out_vals[0], 0.5f, 1.0f, 0.25f, 1.0f) &&
         r11g11b10_vec4_close(out_vals[1], 2.0f, 0.75f, 0.5f, 1.0f),
         "r11g11b10 compute ro over r32f: got (%g,%g,%g,%g) (%g,%g,%g,%g)",
         out_vals[0][0], out_vals[0][1], out_vals[0][2], out_vals[0][3],
         out_vals[1][0], out_vals[1][1], out_vals[1][2], out_vals[1][3]);

   /* 2. Compute read-write r11g11b10_float over r32_float, then verify both
    * raw bits and fresh re-seeding on a subsequent read-only alias dispatch. */
   p_glBindImageTexture(0, tex_r32f, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R11F_G11F_B10F);
   p_glUseProgram(rw_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint32_t readback[2] = {0, 0};
   p_glBindTexture(GL_TEXTURE_2D, tex_r32f);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, readback);
   CHECK(readback[0] == expected_updated && readback[1] == init_words[1],
         "r11g11b10 compute rw bits over r32f: got 0x%08x 0x%08x, want 0x%08x 0x%08x",
         readback[0], readback[1], expected_updated, init_words[1]);

   r11g11b10_read_dispatch(read_prog, ssbo, tex_r32f, 0, out_vals);
   CHECK(r11g11b10_vec4_close(out_vals[0], 0.75f, 1.5f, 0.5f, 1.0f) &&
         r11g11b10_vec4_close(out_vals[1], 2.0f, 0.75f, 0.5f, 1.0f),
         "r11g11b10 compute ro after rw: got (%g,%g,%g,%g) (%g,%g,%g,%g)",
         out_vals[0][0], out_vals[0][1], out_vals[0][2], out_vals[0][3],
         out_vals[1][0], out_vals[1][1], out_vals[1][2], out_vals[1][3]);

   /* 3. Compute read-only r11g11b10_float over r32_uint 2D and r32_float array layer 1. */
   p_glGenTextures(1, &tex_r32ui);
   p_glBindTexture(GL_TEXTURE_2D, tex_r32ui);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 2, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, init_words);
   r11g11b10_read_dispatch(read_prog, ssbo, tex_r32ui, 0, out_vals);
   CHECK(r11g11b10_vec4_close(out_vals[0], 0.5f, 1.0f, 0.25f, 1.0f) &&
         r11g11b10_vec4_close(out_vals[1], 2.0f, 0.75f, 0.5f, 1.0f),
         "r11g11b10 compute ro over r32ui: got (%g,%g,%g,%g) (%g,%g,%g,%g)",
         out_vals[0][0], out_vals[0][1], out_vals[0][2], out_vals[0][3],
         out_vals[1][0], out_vals[1][1], out_vals[1][2], out_vals[1][3]);

   p_glGenTextures(1, &tex_arr);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, tex_arr);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, 2, 1, 2);
   const uint32_t arr_words[2][2] = {{0u, 0u}, {init_words[1], init_words[0]}};
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 2, 1, 2, GL_RED, GL_FLOAT, arr_words);
   r11g11b10_read_dispatch(read_prog, ssbo, tex_arr, 1, out_vals);
   CHECK(r11g11b10_vec4_close(out_vals[0], 2.0f, 0.75f, 0.5f, 1.0f) &&
         r11g11b10_vec4_close(out_vals[1], 0.5f, 1.0f, 0.25f, 1.0f),
         "r11g11b10 compute ro over r32f array layer 1: got (%g,%g,%g,%g) (%g,%g,%g,%g)",
         out_vals[0][0], out_vals[0][1], out_vals[0][2], out_vals[0][3],
         out_vals[1][0], out_vals[1][1], out_vals[1][2], out_vals[1][3]);

   /* 4. Fragment read-only r11g11b10_float alias over r32_float. */
   p_glBindImageTexture(0, tex_r32f, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R11F_G11F_B10F);
   p_glUseProgram(draw_prog);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4] = {0};
   read_center(px, W, H);
   CHECK(near(px, 191, 255, 128),
         "r11g11b10 fragment ro over r32f: read %u,%u,%u, want 191,255,128",
         px[0], px[1], px[2]);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "r11g11b10 image alias: context failed");

   for (unsigned i = 0; i < 2; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glDeleteProgram(read_prog);
   p_glDeleteProgram(rw_prog);
   p_glDeleteProgram(draw_prog);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex_r32f);
   p_glDeleteTextures(1, &tex_r32ui);
   p_glDeleteTextures(1, &tex_arr);
}

static GLuint
link_gs_shaders(GLuint v, GLuint g, GLuint f, const char *label)
{
   GLuint p = p_glCreateProgram();
   p_glAttachShader(p, v);
   p_glAttachShader(p, g);
   p_glAttachShader(p, f);
   p_glLinkProgram(p);
   GLint ok = 0;
   p_glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      char log[512];
      p_glGetProgramInfoLog(p, sizeof(log), NULL, log);
      note("FAIL %s: link: %s", label, log);
      ++failures;
   }
   p_glDeleteShader(v);
   p_glDeleteShader(g);
   p_glDeleteShader(f);
   return p;
}

static GLuint
link_gs_program(const char *vs_src, const char *gs_src, const char *fs_src,
                const char *label)
{
   return link_gs_shaders(compile(GL_VERTEX_SHADER, vs_src),
                          compile(GL_GEOMETRY_SHADER, gs_src),
                          compile(GL_FRAGMENT_SHADER, fs_src), label);
}

static GLuint
link_tess_program(const char *vs_src, const char *tcs_src,
                  const char *tes_src, const char *fs_src, const char *label)
{
   GLuint v = compile(GL_VERTEX_SHADER, vs_src);
   GLuint tc = compile(GL_TESS_CONTROL_SHADER, tcs_src);
   GLuint te = compile(GL_TESS_EVALUATION_SHADER, tes_src);
   GLuint f = compile(GL_FRAGMENT_SHADER, fs_src);
   GLuint p = p_glCreateProgram();
   p_glAttachShader(p, v);
   p_glAttachShader(p, tc);
   p_glAttachShader(p, te);
   p_glAttachShader(p, f);
   p_glLinkProgram(p);
   GLint ok = 0;
   p_glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      char log[512];
      p_glGetProgramInfoLog(p, sizeof(log), NULL, log);
      note("FAIL %s: link: %s", label, log);
      ++failures;
   }
   p_glDeleteShader(v);
   p_glDeleteShader(tc);
   p_glDeleteShader(te);
   p_glDeleteShader(f);
   return p;
}

/* Point 2 leaves the left viewport of layer 1 at its clear color.
 * Point 4 revisits point 0's destination but covers only its first triangle. */
static void
gs_routed_strips(void)
{
   const char *vs = "#version 430 core\n"
      "void main() { gl_Position = vec4(0,0,0,1); }\n";
   const char *gs = "#version 430 core\n"
      "layout(points) in; layout(triangle_strip, max_vertices=4) out;\n"
      "out vec4 tint;\n"
      "void main() {\n"
      "  int id = gl_PrimitiveIDIn;\n"
      "  if (id == 2) return;\n"
      "  for (int i = 0; i < (id == 4 ? 3 : 4); ++i) {\n"
      "    gl_ViewportIndex = id & 1; gl_Layer = (id >> 1) & 1;\n"
      "    gl_Position = vec4(2 * (i & 1) - 1, 2 * (i >> 1) - 1, 0, 1);\n"
      "    tint = vec4(id == 0, id >= 3, id & 1, 1);\n"
      "    EmitVertex();\n"
      "  }\n"
      "  EndPrimitive();\n"
      "}\n";
   const char *fs = "#version 430 core\n"
      "in vec4 tint; out vec4 color; void main() { color = tint; }\n";
   GLuint prog = link_gs_program(vs, gs, fs, "routed geometry strips");
   p_glUseProgram(prog);
   GLuint vao, tex, fb;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, 16, 8, 2);
   p_glGenFramebuffers(1, &fb);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fb);
   p_glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "routed geometry framebuffer incomplete");
   const GLfloat viewports[] = {0, 0, 8, 8, 8, 0, 8, 8};
   p_glViewportArrayv(0, 2, viewports);
   p_glClearColor(1, 0, 1, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_POINTS, 0, 5);

   /* Sample opposite sides of each strip's diagonal. */
   uint8_t pixels[2][8][16][4] = {0};
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
   const int expected[][3] = {
      {0, 255, 0}, {255, 0, 0}, {0, 0, 255}, {0, 0, 255},
      {255, 0, 255}, {255, 0, 255}, {0, 255, 255}, {0, 255, 255},
   };
   for (int i = 0; i < 8; ++i) {
      const int layer = i / 4, viewport = (i / 2) % 2, pos = i % 2 ? 6 : 1;
      const uint8_t *px = pixels[layer][pos][8 * viewport + pos];
      CHECK(near(px, expected[i][0], expected[i][1], expected[i][2]),
            "gs layer %d viewport %d triangle %d read %u,%u,%u",
            layer, viewport, i % 2, px[0], px[1], px[2]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR, "routed geometry GL error");
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(1, &fb);
   p_glDeleteTextures(1, &tex);
   p_glDeleteVertexArrays(1, &vao);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
}

/* Keep the first and last primitive of every instance visible. The large
 * draw reserves 32 invocations x 32 bytes x 35000 triangles per instance,
 * so even one instance spans more than one geometry capture. */
static void
gs_instanced_capture(void)
{
   const char *vs = "#version 430 core\n"
      "layout(location=0) in float tag; flat out ivec3 ids;\n"
      "void main() { ids = ivec3(gl_VertexID, gl_InstanceID, int(tag));"
      " gl_Position = vec4(0,0,0,1); }\n";
   const char *gs = "#version 430 core\n"
      "layout(triangles, invocations=32) in; layout(points, max_vertices=1) out;\n"
      "flat in ivec3 ids[]; out vec4 tint; uniform int last;\n"
      "void main() {\n"
      "  int prim = ids[0].x / 3, inst = ids[0].y;\n"
      "  if (gl_InvocationID != 31 || (prim != 0 && prim != last)) return;\n"
      "  bool id = gl_PrimitiveIDIn == prim, tag = ids[0].z == 1 + inst / 2;\n"
      "  tint = vec4(float(!id), float(id && tag), float(!tag), 1);\n"
      "  gl_Position = vec4(-0.75 + 0.5 * inst, prim == 0 ? -0.5 : 0.0, 0, 1);\n"
      "  gl_Position.xy += vec2(1.0/128.0); EmitVertex(); EndPrimitive();\n"
      "}\n";
   const char *fs = "#version 430 core\n"
      "in vec4 tint; out vec4 color; void main() { color = tint; }\n";
   GLuint prog = link_gs_program(vs, gs, fs, "instanced geometry capture");
   p_glUseProgram(prog);
   GLuint vbo;
   const float tags[] = {0, 1, 2};
   p_glGenBuffers(1, &vbo);
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(tags), tags, GL_STATIC_DRAW);
   p_glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, sizeof(float), NULL);
   p_glEnableVertexAttribArray(0);
   p_glVertexAttribDivisor(0, 2);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   /* One batch, a partially filled last batch, then two slices per instance. */
   const int primitives[] = {2, 12000, 35000};
   for (unsigned i = 0; i < 3; ++i) {
      const int instances = 4 - i;
      p_glUniform1i(p_glGetUniformLocation(prog, "last"), primitives[i] - 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArraysInstancedBaseInstance(GL_TRIANGLES, 0, primitives[i] * 3, instances, 1);
      for (int j = 0; j < instances; ++j) {
         uint8_t first[4] = {0}, last[4] = {0};
         int x = (2 * j + 1) * W / 8;
         p_glReadPixels(x, H / 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, first);
         p_glReadPixels(x, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, last);
         CHECK(near(first, 0, 255, 0) && near(last, 0, 255, 0),
               "gs %d triangles, instance %d: first=%u,%u,%u last=%u,%u,%u",
               primitives[i], j, first[0], first[1], first[2], last[0], last[1], last[2]);
      }
   }
   p_glVertexAttribDivisor(0, 0);
   p_glDisableVertexAttribArray(0);
   p_glDeleteBuffers(1, &vbo);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
}

/* Emulated compute passes (gs stage, side-effect vertex capture, tcs stage)
 * must fold workgroup counts > maxComputeWorkgroupsPerDimension (65535) onto
 * a 2D WebGPU dispatch grid without validation errors, and indirect compute
 * dispatches exceeding the device grid limit must decline cleanly. */
static void
emulated_compute_2d_dispatch(void)
{
   GLuint vao = 0, ssbo = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   const uint32_t zeros[4] = {0u, 0u, 0u, 0u};
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_READ);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);

   /* 1. Side-effects-only GS: 66,000 points x 32 invocations = 2,112,000 runs
    * -> 66,000 workgroups (> 65,535) in gs stage. */
   const char *gs_se_vs = "#version 430 core\nvoid main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
   const char *gs_se_gs = "#version 430 core\n"
      "layout(points, invocations=32) in;\n"
      "layout(points, max_vertices=1) out;\n"
      "layout(std430, binding=0) buffer Out { uint vals[4]; };\n"
      "void main() {\n"
      "  if (gl_PrimitiveIDIn == 0 && gl_InvocationID == 0) vals[0] = 0x11223344u;\n"
      "  if (gl_PrimitiveIDIn == 65999 && gl_InvocationID == 31) vals[1] = 0x55aa1234u;\n"
      "  if ((gl_PrimitiveIDIn & 1023) == 0 && gl_InvocationID == 0) atomicAdd(vals[2], 1u);\n"
      "}\n";
   const char *solid_fs = "#version 430 core\nout vec4 color;\nvoid main() { color = vec4(0.0, 1.0, 0.0, 1.0); }\n";
   GLuint gs_se_prog = link_gs_program(gs_se_vs, gs_se_gs, solid_fs, "gs 2d dispatch side-effects");
   p_glUseProgram(gs_se_prog);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glDrawArrays(GL_POINTS, 0, 66000);
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   uint32_t got[4] = {0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
   CHECK(got[0] == 0x11223344u && got[1] == 0x55aa1234u && got[2] == 65u,
         "gs 2d dispatch side-effects: got 0x%x,0x%x,%u want 0x11223344,0x55aa1234,65",
         got[0], got[1], got[2]);

   /* 2. Rasterizing GS, including a split within one instance. */
   gs_instanced_capture();
   uint8_t px[4] = {0};

   /* 3. Side-effect vertex capture: 66,000 vertices x 64 instances = 4,224,000
    * invocations -> 66,000 workgroups (> 65,535) with only a 264 KiB slot table. */
   p_glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zeros), zeros);
   const char *vs_cap = "#version 430 core\n"
      "layout(std430, binding=0) buffer Out { uint vals[4]; };\n"
      "void main() {\n"
      "  if (gl_VertexID == 0 && gl_InstanceID == 0) vals[0] = 0xa1b2c3d4u;\n"
      "  if (gl_VertexID == 65999 && gl_InstanceID == 63) vals[1] = 0xdeadbeefu;\n"
      "  if (gl_VertexID == 0) atomicAdd(vals[2], 1u);\n"
      "  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n"
      "}\n";
   GLuint vs_cap_prog = link_program(vs_cap, solid_fs, "vs capture 2d dispatch");
   p_glUseProgram(vs_cap_prog);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glDrawArraysInstanced(GL_POINTS, 0, 66000, 64);
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   memset(got, 0, sizeof(got));
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
   CHECK(got[0] == 0xa1b2c3d4u && got[1] == 0xdeadbeefu && got[2] == 64u,
         "vs capture 2d dispatch: got 0x%x,0x%x,%u want 0xa1b2c3d4,0xdeadbeef,64",
         got[0], got[1], got[2]);

   /* 4. TCS + TES with 65,537 (prime > 65,535) patches + barrier() in TCS:
    * exact 2-slice dispatch (65535 + 2) keeps storageBarrier() uniform. */
   void (*p_glPatchParameteri_local)(GLenum, GLint) =
      (void (*)(GLenum, GLint))wink_get_proc_address("glPatchParameteri");
   const char *tcs_src = "#version 430 core\n"
      "layout(vertices=1) out;\n"
      "void main() {\n"
      "  gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
      "  barrier();\n"
      "  float on = (gl_PrimitiveID == 65536) ? 1.0 : 0.0;\n"
      "  gl_TessLevelOuter[0] = on; gl_TessLevelOuter[1] = on;\n"
      "  gl_TessLevelOuter[2] = on; gl_TessLevelInner[0] = on;\n"
      "}\n";
   const char *tes_src = "#version 430 core\n"
      "layout(triangles, equal_spacing, ccw) in;\n"
      "void main() {\n"
      "  vec2 pos[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));\n"
      "  vec2 p = pos[0] * gl_TessCoord.x + pos[1] * gl_TessCoord.y + pos[2] * gl_TessCoord.z;\n"
      "  gl_Position = vec4(p, 0.0, 1.0);\n"
      "}\n";
   const char *cyan_fs = "#version 430 core\nout vec4 color;\nvoid main() { color = vec4(0.0, 1.0, 1.0, 1.0); }\n";
   GLuint tess_prog = link_tess_program(gs_se_vs, tcs_src, tes_src, cyan_fs, "tcs 2d dispatch");
   if (p_glPatchParameteri_local) {
      p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glPatchParameteri_local(GL_PATCH_VERTICES, 1);
      p_glUseProgram(tess_prog);
      p_glDrawArrays(GL_PATCHES, 0, 65537);
      read_center(px, W, H);
      CHECK(near(px, 0, 255, 255),
            "tcs 2d dispatch (65537 patches): read %u,%u,%u want 0,255,255",
            px[0], px[1], px[2]);
   }

   /* 5. Indirect glDispatchComputeIndirect > 65535 must decline with 0 WebGPU errors. */
   void (*p_glDispatchComputeIndirect_local)(GLintptr) =
      (void (*)(GLintptr))wink_get_proc_address("glDispatchComputeIndirect");
   GLuint ind_buf = 0, ind_prog = 0;
   if (p_glDispatchComputeIndirect_local) {
      const char *ind_cs = "#version 430 core\n"
         "layout(local_size_x=1) in;\n"
         "layout(std430, binding=0) buffer Out { uint vals[4]; };\n"
         "void main() { vals[3] = 99u; }\n";
      ind_prog = view_compute_program(ind_cs);
      const uint32_t over_grid[3] = {70000u, 1u, 1u};
      p_glGenBuffers(1, &ind_buf);
      p_glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, ind_buf);
      p_glBufferData(GL_DISPATCH_INDIRECT_BUFFER, sizeof(over_grid), over_grid, GL_STATIC_DRAW);
      p_glUseProgram(ind_prog);
      p_glDispatchComputeIndirect_local(0);
      p_glFinish();
      p_glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, 0);
      p_glDeleteBuffers(1, &ind_buf);
      p_glDeleteProgram(ind_prog);
   }

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "emulated_compute_2d_dispatch: err=0x%x lost=%d",
         p_glGetError(), wink_device_lost());

   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(gs_se_prog);
   p_glDeleteProgram(vs_cap_prog);
   p_glDeleteProgram(tess_prog);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteVertexArrays(1, &vao);
}

/* Large geometry-shader draws exceeding the 32 MiB per-buffer chunk budget
 * must split cleanly across chunks (both non-indexed and indexed) preserving
 * gl_PrimitiveIDIn and vertex index lookups, and oversized buffer allocations
 * must report GL_OUT_OF_MEMORY with zero WebGPU validation errors. */
static void
gs_chunking_and_oom_guard(void)
{
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);

   const char *vs_src = "#version 430 core\n"
      "flat out int v_id;\n"
      "void main() {\n"
      "  v_id = gl_VertexID;\n"
      "  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n"
      "}\n";
   /* 8 vec4 outputs + gl_Position = 144 B/vertex -> 432 B/prim;
    * 120,000 prims => ~51.8 MiB (> 32 MiB chunk cap => 2 chunks). */
   const char *gs_src = "#version 430 core\n"
      "layout(points) in;\n"
      "layout(triangle_strip, max_vertices=3) out;\n"
      "flat in int v_id[];\n"
      "out vec4 g_c0; out vec4 g_c1; out vec4 g_c2; out vec4 g_c3;\n"
      "out vec4 g_c4; out vec4 g_c5; out vec4 g_c6; out vec4 g_c7;\n"
      "uniform int u_use_vid;\n"
      "void emit_half(float x0, float x1, vec4 col) {\n"
      "  g_c0 = col; g_c1 = col; g_c2 = col; g_c3 = col;\n"
      "  g_c4 = col; g_c5 = col; g_c6 = col; g_c7 = col;\n"
      "  gl_Position = vec4(x0, -1.0, 0.0, 1.0); EmitVertex();\n"
      "  gl_Position = vec4(x1, -1.0, 0.0, 1.0); EmitVertex();\n"
      "  gl_Position = vec4(x0,  3.0, 0.0, 1.0); EmitVertex();\n"
      "  EndPrimitive();\n"
      "}\n"
      "void main() {\n"
      "  if (u_use_vid == 0) {\n"
      "    if (gl_PrimitiveIDIn == 0) emit_half(-1.0, 0.0, vec4(1.0, 0.0, 0.0, 1.0));\n"
      "    if (gl_PrimitiveIDIn == 119999) emit_half(0.0, 2.0, vec4(0.0, 1.0, 0.0, 1.0));\n"
      "    return;\n"
      "  }\n"
      "  if (gl_PrimitiveIDIn == 0 && v_id[0] == 7) emit_half(-1.0, 0.0, vec4(0.0, 0.0, 1.0, 1.0));\n"
      "  if (gl_PrimitiveIDIn == 119999 && v_id[0] == 13) emit_half(0.0, 2.0, vec4(1.0, 1.0, 0.0, 1.0));\n"
      "}\n";
   const char *fs_src = "#version 430 core\n"
      "in vec4 g_c0; in vec4 g_c1; in vec4 g_c2; in vec4 g_c3;\n"
      "in vec4 g_c4; in vec4 g_c5; in vec4 g_c6; in vec4 g_c7;\n"
      "out vec4 color;\n"
      "void main() { color = (g_c0 + g_c1 + g_c2 + g_c3 + g_c4 + g_c5 + g_c6 + g_c7) * 0.125; }\n";

   GLuint prog = link_gs_program(vs_src, gs_src, fs_src, "gs chunked raster");
   GLint u_use_vid = p_glGetUniformLocation(prog, "u_use_vid");
   p_glViewport(0, 0, W, H);
   p_glUseProgram(prog);

   /* 1. Non-indexed 120,000-prim chunked draw. */
   p_glUniform1i(u_use_vid, 0);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_POINTS, 0, 120000);
   uint8_t left[4] = {0}, right[4] = {0};
   p_glReadPixels(W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
   p_glReadPixels(3 * W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);
   CHECK(near(left, 255, 0, 0) && near(right, 0, 255, 0),
         "gs chunked non-indexed: left=%u,%u,%u right=%u,%u,%u",
         left[0], left[1], left[2], right[0], right[1], right[2]);

   /* 2. Indexed 120,000-prim chunked draw (slot table built per chunk). */
   uint32_t *idx_data = calloc(120000u, sizeof(uint32_t));
   CHECK(idx_data != NULL, "gs chunked idx alloc");
   if (idx_data) {
      idx_data[0] = 7u;
      idx_data[119999] = 13u;
      GLuint ibo = 0;
      p_glGenBuffers(1, &ibo);
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
      p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, 120000u * sizeof(uint32_t),
                     idx_data, GL_STATIC_DRAW);
      free(idx_data);
      p_glUniform1i(u_use_vid, 1);
      p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawElements(GL_POINTS, 120000, GL_UNSIGNED_INT, NULL);
      memset(left, 0, sizeof(left));
      memset(right, 0, sizeof(right));
      p_glReadPixels(W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
      p_glReadPixels(3 * W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);
      CHECK(near(left, 0, 0, 255) && near(right, 255, 255, 0),
            "gs chunked indexed: left=%u,%u,%u right=%u,%u,%u",
            left[0], left[1], left[2], right[0], right[1], right[2]);
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
      p_glDeleteBuffers(1, &ibo);
   }

   /* 3. Chunked MESA_PRIM_POINTS GS: unemitted zeroed index slots must hit an
    * off-screen clipped sentinel at gs_vertices[0], never redrawing chunk 0's
    * or chunk 1's invocation-0 point or leaking stale gs_vertices[0] across
    * chunks or draws. 32 inv x 32 B/vert = 1024 B/prim -> max_chunk = 32,767;
    * 40,000 prims splits into chunk 0 (0..32766) and chunk 1 (32767..39999). */
   const char *pts_vs = "#version 430 core\nvoid main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
   const char *pts_gs = "#version 430 core\n"
      "layout(points, invocations=32) in;\n"
      "layout(points, max_vertices=1) out;\n"
      "uniform int u_mode;\n"
      "out vec4 g_col;\n"
      "void emit_pt(float x, float y, vec4 col) {\n"
      "  g_col = col;\n"
      "  gl_Position = vec4(x, y, 0.0, 1.0);\n"
      "  EmitVertex(); EndPrimitive();\n"
      "}\n"
      "void main() {\n"
      "  if (u_mode == 0) {\n"
      "    if (gl_PrimitiveIDIn == 0 && gl_InvocationID == 0)\n"
      "      emit_pt(1.0 / 128.0, 1.0 / 128.0, vec4(1.0, 0.0, 0.0, 1.0));\n"
      "    if (gl_PrimitiveIDIn == 1 && gl_InvocationID == 0)\n"
      "      emit_pt(1.0 / 128.0, 1.0 / 128.0, vec4(0.0, 1.0, 0.0, 1.0));\n"
      "    if (gl_PrimitiveIDIn == 32767 && gl_InvocationID == 0)\n"
      "      emit_pt(-0.5 + 1.0 / 128.0, 1.0 / 128.0, vec4(1.0, 0.0, 0.0, 1.0));\n"
      "    if (gl_PrimitiveIDIn == 32768 && gl_InvocationID == 0)\n"
      "      emit_pt(-0.5 + 1.0 / 128.0, 1.0 / 128.0, vec4(0.0, 0.0, 1.0, 1.0));\n"
      "    return;\n"
      "  }\n"
      "  if (gl_PrimitiveIDIn == 39999 && gl_InvocationID == 31)\n"
      "    emit_pt(-0.5 + 1.0 / 128.0, 1.0 / 128.0, vec4(0.0, 1.0, 1.0, 1.0));\n"
      "}\n";
   const char *pts_fs = "#version 430 core\nin vec4 g_col;\nout vec4 color;\nvoid main() { color = g_col; }\n";
   GLuint pts_prog = link_gs_program(pts_vs, pts_gs, pts_fs, "gs chunked points sentinel");
   GLint u_mode = p_glGetUniformLocation(pts_prog, "u_mode");
   p_glUseProgram(pts_prog);
   p_glUniform1i(u_mode, 0);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_POINTS, 0, 40000);
   uint8_t center[4] = {0};
   memset(left, 0, sizeof(left));
   read_center(center, W, H);
   p_glReadPixels(W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
   CHECK(near(center, 0, 255, 0) && near(left, 0, 0, 255),
         "gs chunked points boundary: center=%u,%u,%u want 0,255,0 left=%u,%u,%u want 0,0,255",
         center[0], center[1], center[2], left[0], left[1], left[2]);

   p_glUniform1i(u_mode, 1);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_POINTS, 0, 40000);
   memset(center, 0, sizeof(center));
   memset(left, 0, sizeof(left));
   read_center(center, W, H);
   p_glReadPixels(W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
   CHECK(near(center, 0, 0, 0) && near(left, 0, 255, 255),
         "gs chunked points no stale leak: center=%u,%u,%u want 0,0,0 left=%u,%u,%u want 0,255,255",
         center[0], center[1], center[2], left[0], left[1], left[2]);
   p_glDeleteProgram(pts_prog);
   p_glUseProgram(prog);

   /* 4. Oversized buffer (> 1 GiB) must report GL_OUT_OF_MEMORY with 0 WebGPU
    * errors, and a follow-up draw must succeed cleanly. */
   while (p_glGetError() != GL_NO_ERROR) {}
   GLuint big = 0;
   p_glGenBuffers(1, &big);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, big);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)((1u << 30) + 16u),
                  NULL, GL_STATIC_DRAW);
   GLenum oom_err = p_glGetError();
   CHECK(oom_err == GL_OUT_OF_MEMORY,
         "oversized buffer error: got 0x%x want GL_OUT_OF_MEMORY (0x505)",
         oom_err);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glDeleteBuffers(1, &big);

   p_glUniform1i(u_use_vid, 0);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_POINTS, 0, 1);
   memset(left, 0, sizeof(left));
   p_glReadPixels(W / 4, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
   CHECK(near(left, 255, 0, 0) && p_glGetError() == GL_NO_ERROR &&
         !wink_device_lost(),
         "post-oom gs recovery: left=%u,%u,%u err=0x%x lost=%d",
         left[0], left[1], left[2], p_glGetError(), wink_device_lost());

   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
}

static int32_t
float_bits_to_ordered_int(float v)
{
   int32_t bits = 0;
   memcpy(&bits, &v, sizeof(bits));
   return bits < 0 ? (bits ^ 0x7fffffff) : bits;
}

/* Signed 32-bit atomicMin/atomicMax on SSBOs and packed iimage2D textures.
 *
 * gex_wgpu flattens storage blocks and packed images to array<u32>, so raw
 * OpAtomicSMin/OpAtomicSMax lower in Tint to WGSL atomicMin/atomicMax on
 * atomic<u32>, which compare unsigned. EEVEE's eevee_shadow_tilemap_bounds
 * (and eevee_lightprobe_volume_bake) initialize signed ordered-float SSBO
 * bounds to +FLT_MAX (0x7F7FFFFF) and -FLT_MAX (0x80800000) and reduce via
 * signed atomicMin/atomicMax; under unsigned comparison clip_far stays
 * -FLT_MAX and negative depths never tighten clip_near, dropping directional
 * sun shadows silently. */
static void
signed_deref_atomics(void)
{
   /* 1. EEVEE shadow tilemap bounds pattern: shared + SSBO ordered-int min/max. */
   const char *bounds_cs =
      "#version 430 core\n"
      "layout(local_size_x = 16) in;\n"
      "layout(std430, binding = 0) buffer Bounds {\n"
      "  int clip_near;\n"
      "  int clip_far;\n"
      "};\n"
      "shared int s_min;\n"
      "shared int s_max;\n"
      "int floatBitsToOrderedInt(float value) {\n"
      "  int v = floatBitsToInt(value);\n"
      "  return v < 0 ? (v ^ 0x7fffffff) : v;\n"
      "}\n"
      "void main() {\n"
      "  if (gl_LocalInvocationIndex == 0u) {\n"
      "    s_min = 0x7f7fffff;\n"
      "    s_max = int(0x80800000u);\n"
      "  }\n"
      "  barrier();\n"
      "  uint gid = gl_GlobalInvocationID.x;\n"
      "  float sample_z = float(int(gid) - 32) * 0.25;\n"
      "  if (gid == 7u) sample_z = -12.5;\n"
      "  if (gid == 53u) sample_z = 9.25;\n"
      "  int ord = floatBitsToOrderedInt(sample_z);\n"
      "  atomicMin(s_min, ord);\n"
      "  atomicMax(s_max, ord);\n"
      "  barrier();\n"
      "  if (gl_LocalInvocationIndex == 0u) {\n"
      "    atomicMin(clip_near, s_min);\n"
      "    atomicMax(clip_far, s_max);\n"
      "  }\n"
      "}\n";
   GLuint bounds_prog = view_compute_program(bounds_cs);
   GLuint ssbo = 0;
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   const int32_t init_bounds[2] = {0x7f7fffff, (int32_t)0x80800000u};
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(init_bounds), init_bounds, GL_DYNAMIC_READ);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glUseProgram(bounds_prog);
   p_glDispatchCompute(4, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   int32_t got_bounds[2] = {0, 0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got_bounds), got_bounds);
   const int32_t want_near = float_bits_to_ordered_int(-12.5f);
   const int32_t want_far = float_bits_to_ordered_int(9.25f);
   CHECK(got_bounds[0] == want_near && got_bounds[1] == want_far,
         "signed deref bounds: got near=0x%08x far=0x%08x want near=0x%08x far=0x%08x",
         (uint32_t)got_bounds[0], (uint32_t)got_bounds[1],
         (uint32_t)want_near, (uint32_t)want_far);

   /* 2. Direct SSBO signed min/max (edge values + return values including
    * no-change calls, plus a nested branch/loop dynamic-index update),
    * unsigned guard, and uvec2 bitmask64_test SSBO load sanity check. */
   const char *direct_cs =
      "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(std430, binding = 0) buffer Direct {\n"
      "  int smin_val;\n"
      "  int smax_val;\n"
      "  int ret_min_a;\n"
      "  int ret_min_b;\n"
      "  int ret_min_c;\n"
      "  int ret_max_a;\n"
      "  int ret_max_b;\n"
      "  int ret_max_c;\n"
      "  uint umin_val;\n"
      "  uint umax_val;\n"
      "  uvec2 mask_in;\n"
      "  uint mask_bits;\n"
      "  int dyn_vals[2];\n"
      "};\n"
      "bool bitmask64_test(uvec2 bitmask, uint bit_index) {\n"
      "  uint w = (bit_index >= 32u) ? bitmask.y : bitmask.x;\n"
      "  return (w & (1u << (bit_index & 31u))) != 0u;\n"
      "}\n"
      "void main() {\n"
      "  ret_min_a = atomicMin(smin_val, -10);\n"
      "  ret_min_b = atomicMin(smin_val, int(0x80000000u));\n"
      "  ret_min_c = atomicMin(smin_val, 5);\n"
      "  ret_max_a = atomicMax(smax_val, -20);\n"
      "  ret_max_b = atomicMax(smax_val, 2147483647);\n"
      "  ret_max_c = atomicMax(smax_val, -1);\n"
      "  atomicMin(umin_val, 0x7fffffffu);\n"
      "  atomicMax(umax_val, 0x80000000u);\n"
      "  uint bits = 0u;\n"
      "  if (bitmask64_test(mask_in, 0u)) bits |= 1u;\n"
      "  if (bitmask64_test(mask_in, 1u)) bits |= 2u;\n"
      "  if (bitmask64_test(mask_in, 32u)) bits |= 4u;\n"
      "  if (bitmask64_test(mask_in, 33u)) bits |= 8u;\n"
      "  mask_bits = bits;\n"
      "  int dyn_idx = 0;\n"
      "  for (int i = 0; i < 2; ++i) {\n"
      "    if ((i & 1) == 0)\n"
      "      atomicMin(dyn_vals[dyn_idx++], -77);\n"
      "    else\n"
      "      atomicMax(dyn_vals[dyn_idx++], 88);\n"
      "  }\n"
      "}\n";
   GLuint direct_prog = view_compute_program(direct_cs);
   const uint32_t init_direct[15] = {
      5u, 0x80000000u, 0u, 0u, 0u, 0u, 0u, 0u,
      0x80000000u, 0x7fffffffu,
      2u, 1u, 0u,
      12u, (uint32_t)-33,
   };
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(init_direct), init_direct, GL_DYNAMIC_READ);
   p_glUseProgram(direct_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   uint32_t got_direct[15] = {0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got_direct), got_direct);
   CHECK((int32_t)got_direct[0] == (int32_t)0x80000000u &&
         (int32_t)got_direct[1] == 0x7fffffff &&
         (int32_t)got_direct[2] == 5 &&
         (int32_t)got_direct[3] == -10 &&
         (int32_t)got_direct[4] == (int32_t)0x80000000u &&
         (int32_t)got_direct[5] == (int32_t)0x80000000u &&
         (int32_t)got_direct[6] == -20 &&
         (int32_t)got_direct[7] == 0x7fffffff,
         "signed deref direct: min=%d max=%d rets=%d,%d,%d,%d,%d,%d",
         (int32_t)got_direct[0], (int32_t)got_direct[1],
         (int32_t)got_direct[2], (int32_t)got_direct[3], (int32_t)got_direct[4],
         (int32_t)got_direct[5], (int32_t)got_direct[6], (int32_t)got_direct[7]);
   CHECK(got_direct[8] == 0x7fffffffu && got_direct[9] == 0x80000000u,
         "unsigned deref guard: umin=0x%08x umax=0x%08x want 0x7fffffff,0x80000000",
         got_direct[8], got_direct[9]);
   CHECK(got_direct[12] == 6u,
         "uvec2 bitmask64_test: got 0x%x want 0x6", got_direct[12]);
   CHECK((int32_t)got_direct[13] == -77 && (int32_t)got_direct[14] == 88,
         "signed deref dynamic loop: got %d,%d want -77,88",
         (int32_t)got_direct[13], (int32_t)got_direct[14]);

   /* 3. Packed iimage2D (GL_R32I) signed imageAtomicMin/Max in compute and fragment. */
   GLuint img_tex = 0;
   p_glGenTextures(1, &img_tex);
   p_glBindTexture(GL_TEXTURE_2D, img_tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32I, 2, 1);
   const int32_t init_img[2] = {0x7f7fffff, (int32_t)0x80800000u};
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_INT, init_img);

   const char *img_cs =
      "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(r32i, binding = 0) uniform iimage2D img;\n"
      "layout(std430, binding = 0) buffer Out { int ret_min; int ret_max; };\n"
      "void main() {\n"
      "  ret_min = imageAtomicMin(img, ivec2(0, 0), -42);\n"
      "  ret_max = imageAtomicMax(img, ivec2(1, 0), 17);\n"
      "}\n";
   GLuint img_cs_prog = view_compute_program(img_cs);
   const int32_t zero_ret[2] = {0, 0};
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero_ret), zero_ret, GL_DYNAMIC_READ);
   p_glBindImageTexture(0, img_tex, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32I);
   p_glUseProgram(img_cs_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                     GL_SHADER_STORAGE_BARRIER_BIT |
                     GL_TEXTURE_UPDATE_BARRIER_BIT |
                     GL_BUFFER_UPDATE_BARRIER_BIT);
   int32_t got_img_ret[2] = {0, 0};
   int32_t got_img[2] = {0, 0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got_img_ret), got_img_ret);
   p_glBindTexture(GL_TEXTURE_2D, img_tex);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_INT, got_img);
   CHECK(got_img[0] == -42 && got_img[1] == 17 &&
         got_img_ret[0] == 0x7f7fffff && got_img_ret[1] == (int32_t)0x80800000u,
         "signed iimage compute: tex=%d,%d ret=0x%08x,0x%08x want -42,17,0x7f7fffff,0x80800000",
         got_img[0], got_img[1], (uint32_t)got_img_ret[0], (uint32_t)got_img_ret[1]);

   const char *img_vs =
      "#version 430 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   const char *img_fs =
      "#version 430 core\n"
      "layout(r32i, binding = 0) uniform iimage2D img;\n"
      "out vec4 color;\n"
      "void main() {\n"
      "  imageAtomicMin(img, ivec2(0, 0), -100);\n"
      "  imageAtomicMax(img, ivec2(1, 0), 99);\n"
      "  color = vec4(0.0, 1.0, 0.0, 1.0);\n"
      "}\n";
   const int32_t init_img_fs[2] = {10, -10};
   p_glBindTexture(GL_TEXTURE_2D, img_tex);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_INT, init_img_fs);
   GLuint img_fs_prog = link_program(img_vs, img_fs, "signed iimage fragment");
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glViewport(0, 0, 1, 1);
   p_glUseProgram(img_fs_prog);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   memset(got_img, 0, sizeof(got_img));
   p_glBindTexture(GL_TEXTURE_2D, img_tex);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_INT, got_img);
   CHECK(got_img[0] == -100 && got_img[1] == 99,
         "signed iimage fragment: tex=%d,%d want -100,99", got_img[0], got_img[1]);

   const GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR && !wink_device_lost(),
         "signed_deref_atomics: err=0x%x lost=%d", err, wink_device_lost());

   p_glViewport(0, 0, W, H);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(bounds_prog);
   p_glDeleteProgram(direct_prog);
   p_glDeleteProgram(img_cs_prog);
   p_glDeleteProgram(img_fs_prog);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteTextures(1, &img_tex);
   p_glDeleteVertexArrays(1, &vao);
}

static GLuint
eft_make_fbo(GLenum depth_fmt, GLenum depth_attach, GLuint *color_out, GLuint *depth_out)
{
   GLuint fbo = 0, col = 0, dep = 0;
   p_glGenTextures(1, &col);
   p_glBindTexture(GL_TEXTURE_2D, col);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   p_glGenTextures(1, &dep);
   p_glBindTexture(GL_TEXTURE_2D, dep);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, depth_fmt, 16, 16);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, depth_attach, GL_TEXTURE_2D, dep, 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "early_fragment_tests: fbo incomplete (0x%x)",
         p_glCheckFramebufferStatus(GL_FRAMEBUFFER));
   *color_out = col;
   *depth_out = dep;
   return fbo;
}

static void
eft_read_img_px(GLuint img, int x, int y, uint8_t px[4])
{
   uint8_t buf[16 * 16 * 4];
   memset(buf, 0, sizeof(buf));
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
   memcpy(px, buf + ((y * 16 + x) * 4), 4);
}

static void
eft_draw_quad(GLuint vbo, float x0, float x1, float z0, float z1, bool cw)
{
   const float verts_ccw[6 * 3] = {
      x0, -1.0f, z0,  x1, -1.0f, z1,  x1,  1.0f, z1,
      x0, -1.0f, z0,  x1,  1.0f, z1,  x0,  1.0f, z0,
   };
   const float verts_cw[6 * 3] = {
      x0, -1.0f, z0,  x1,  1.0f, z1,  x1, -1.0f, z1,
      x0, -1.0f, z0,  x0,  1.0f, z0,  x1,  1.0f, z1,
   };
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(verts_ccw),
                  cw ? verts_cw : verts_ccw, GL_STREAM_DRAW);
   p_glDrawArrays(GL_TRIANGLES, 0, 6);
}

static void
eft_test_depth_equal(GLuint vbo, GLenum depth_fmt, GLenum depth_attach,
                     const char *tag)
{
   GLuint col = 0, dep = 0, img = 0;
   GLuint fbo = eft_make_fbo(depth_fmt, depth_attach, &col, &dep);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t zero[4] = {0, 0, 0, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "out vec2 v_uv;\n"
      "void main() {\n"
      "  v_uv = (a_pos.xy * 0.5 + 0.5) * 16.0;\n"
      "  gl_Position = vec4(a_pos, 1.0);\n"
      "}\n";
   const char *pre_fs = "#version 430 core\n"
      "out vec4 o_col;\n"
      "void main() { o_col = vec4(0.0, 0.0, 0.0, 1.0); }\n";
   const char *def_fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "uniform vec4 u_col;\n"
      "in vec2 v_uv;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  vec2 grad = vec2(abs(dFdx(v_uv.x)), abs(dFdy(v_uv.y)));\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), vec4(u_col.rg, clamp(grad.x, 0.0, 1.0), clamp(grad.y, 0.0, 1.0)));\n"
      "  o_col = u_col;\n"
      "}\n";
   GLuint pre_prog = link_program(vs, pre_fs, "eft depth prepass");
   GLuint def_prog = link_program(vs, def_fs, "eft depth equal");
   GLint u_col = p_glGetUniformLocation(def_prog, "u_col");

   p_glViewport(0, 0, 16, 16);
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthMask(GL_TRUE);
   p_glDepthFunc(GL_LESS);
   p_glClearDepth(1.0);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

   /* Pre-pass: sloped rear fullscreen quad (z: 0.1..0.3) and sloped front left quad (z: -0.5..-0.3). */
   p_glUseProgram(pre_prog);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.1f, 0.3f, false);
   eft_draw_quad(vbo, -1.0f, 0.0f, -0.5f, -0.3f, false);

   /* Deferred pass: GL_EQUAL with depth writes off. Front left quad writes green,
    * then occluded rear fullscreen quad writes red (must NOT overwrite left half,
    * MUST write right half including accurate dFdx/dFdy at boundary x=8). */
   p_glDepthMask(GL_FALSE);
   p_glDepthFunc(GL_EQUAL);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(def_prog);
   p_glUniform4f(u_col, 0.0f, 1.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 0.0f, -0.5f, -0.3f, false);
   p_glUniform4f(u_col, 1.0f, 0.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.1f, 0.3f, false);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t left_in[4], left_edge[4], right_edge[4], right_in[4];
   eft_read_img_px(img, 4, 8, left_in);
   eft_read_img_px(img, 7, 8, left_edge);
   eft_read_img_px(img, 8, 8, right_edge);
   eft_read_img_px(img, 12, 8, right_in);
   CHECK(near(left_in, 0, 255, 255) && abs(left_in[3] - 255) <= 2,
         "eft %s equal left interior: %u,%u,%u,%u want 0,255,255,255",
         tag, left_in[0], left_in[1], left_in[2], left_in[3]);
   CHECK(near(left_edge, 0, 255, 255) && abs(left_edge[3] - 255) <= 2,
         "eft %s equal left edge: %u,%u,%u,%u want 0,255,255,255",
         tag, left_edge[0], left_edge[1], left_edge[2], left_edge[3]);
   CHECK(near(right_edge, 255, 0, 255) && abs(right_edge[3] - 255) <= 2,
         "eft %s equal right edge+deriv: %u,%u,%u,%u want 255,0,255,255",
         tag, right_edge[0], right_edge[1], right_edge[2], right_edge[3]);
   CHECK(near(right_in, 255, 0, 255) && abs(right_in[3] - 255) <= 2,
         "eft %s equal right interior: %u,%u,%u,%u want 255,0,255,255",
         tag, right_in[0], right_in[1], right_in[2], right_in[3]);

   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(pre_prog);
   p_glDeleteProgram(def_prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

static void
eft_test_depth_less_and_write(GLuint vbo)
{
   GLuint col = 0, dep = 0, img = 0;
   GLuint fbo = eft_make_fbo(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, &col, &dep);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t zero[4] = {0, 0, 0, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "void main() { gl_Position = vec4(a_pos, 1.0); }\n";
   const char *fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "uniform vec4 u_col;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), u_col);\n"
      "  o_col = u_col;\n"
      "}\n";
   GLuint prog = link_program(vs, fs, "eft depth less+write");
   GLint u_col = p_glGetUniformLocation(prog, "u_col");

   p_glViewport(0, 0, 16, 16);
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   p_glDepthMask(GL_TRUE);
   p_glClearDepth(1.0);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(prog);

   /* 1. Depth-write enabled: left half at z=-0.4 (depth 0.3) writes green + depth. */
   p_glUniform4f(u_col, 0.0f, 1.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 0.0f, -0.4f, -0.4f, false);

   /* 2. Depth-write STILL enabled (snapshot path): fullscreen at z=+0.4 (depth 0.7)
    * writes red on right half + updates depth to 0.7, must NOT overwrite left half. */
   p_glUniform4f(u_col, 1.0f, 0.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.4f, 0.4f, false);

   /* 3. Depth-write STILL enabled: fullscreen at z=+0.6 (depth 0.8) must fail everywhere
    * (proving draw 2 updated depth and draw 3 snapshot observed it). */
   p_glUniform4f(u_col, 0.0f, 0.0f, 1.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.6f, 0.6f, false);

   /* 4. Read-only world fullscreen quad (GL_LESS, depthMask=FALSE) at z=1.0 (depth 1.0)
    * must fail everywhere. */
   p_glDepthMask(GL_FALSE);
   p_glUniform4f(u_col, 1.0f, 1.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 1.0f, 1.0f, false);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t left[4], right[4];
   eft_read_img_px(img, 4, 8, left);
   eft_read_img_px(img, 12, 8, right);
   CHECK(near(left, 0, 255, 0),
         "eft depth-write+less left: %u,%u,%u want 0,255,0", left[0], left[1], left[2]);
   CHECK(near(right, 255, 0, 0),
         "eft depth-write+less right: %u,%u,%u want 255,0,0", right[0], right[1], right[2]);

   /* 5. Read-only world quad (render_passes_environment pattern): clear depth=1.0,
    * geometry on left at z=-0.4 (green), world quad fullscreen at z=0.9 (blue, GL_LESS,
    * depthMask=FALSE) -> left stays green, sky right becomes blue; then z=1.0 red fails all. */
   p_glDepthMask(GL_TRUE);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
   p_glUniform4f(u_col, 0.0f, 1.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 0.0f, -0.4f, -0.4f, false);
   p_glDepthMask(GL_FALSE);
   p_glUniform4f(u_col, 0.0f, 0.0f, 1.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.9f, 0.9f, false);
   p_glUniform4f(u_col, 1.0f, 0.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 1.0f, 1.0f, false);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   eft_read_img_px(img, 4, 8, left);
   eft_read_img_px(img, 12, 8, right);
   CHECK(near(left, 0, 255, 0) && near(right, 0, 0, 255),
         "eft world depth less: left=%u,%u,%u want 0,255,0 right=%u,%u,%u want 0,0,255",
         left[0], left[1], left[2], right[0], right[1], right[2]);

   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

static void
eft_test_stencil(GLuint vbo)
{
   GLuint col = 0, dep = 0, img = 0, ssbo = 0;
   GLuint fbo = eft_make_fbo(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, &col, &dep);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t white[4] = {255, 255, 255, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);

   const uint32_t zeros[6] = {0, 0, 0, 0, 0, 0};
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_COPY);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "void main() { gl_Position = vec4(a_pos, 1.0); }\n";
   const char *fill_fs = "#version 430 core\n"
      "out vec4 o_col;\n"
      "void main() { o_col = vec4(0.0, 0.0, 0.0, 1.0); }\n";
   const char *st_fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "layout(std430, binding=0) buffer Counts { uint c[6]; };\n"
      "uniform int u_slot;\n"
      "uniform vec4 u_col;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  if (u_slot == 0) imageStore(u_img, ivec2(gl_FragCoord.xy), u_col);\n"
      "  atomicAdd(c[u_slot], 1u);\n"
      "  o_col = u_col;\n"
      "}\n";
   GLuint fill_prog = link_program(vs, fill_fs, "eft stencil fill");
   GLuint st_prog = link_program(vs, st_fs, "eft stencil gate");
   GLint u_slot = p_glGetUniformLocation(st_prog, "u_slot");
   GLint u_col = p_glGetUniformLocation(st_prog, "u_col");

   p_glViewport(0, 0, 16, 16);
   p_glDisable(GL_DEPTH_TEST);
   p_glEnable(GL_STENCIL_TEST);
   p_glFrontFace(GL_CCW);
   p_glStencilMask(0xff);
   p_glClearStencil(0x10);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

   /* Paint left 6 columns (x in [-1.0, -0.25] => 6*16 = 96 px) stencil = 0x25;
    * right 10 columns (10*16 = 160 px) stay 0x10. Asymmetric sizes ensure
    * swapping front/back faces or reversing GL_LESS fails loudly. */
   p_glStencilFunc(GL_ALWAYS, 0x25, 0xff);
   p_glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
   p_glUseProgram(fill_prog);
   eft_draw_quad(vbo, -1.0f, -0.25f, 0.0f, 0.0f, false);

   /* Read-only stencil tests guarding imageStore + SSBO atomicAdd. */
   p_glStencilMask(0x00);
   p_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glUseProgram(st_prog);

   /* (a) GL_EQUAL with mask 0x0f and ref 0x05 -> passes left 96 px (0x25&0xf==5), fails right 160 px. */
   p_glStencilFunc(GL_EQUAL, 0x05, 0x0f);
   p_glUniform1i(u_slot, 0);
   p_glUniform4f(u_col, 0.0f, 1.0f, 0.0f, 1.0f);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);

   /* (b) GL_LESS direction: (ref & mask) < (buf & mask). ref=0x18: left 0x18<0x25 (96 px) PASS, right FAIL. */
   p_glStencilFunc(GL_LESS, 0x18, 0xff);
   p_glUniform1i(u_slot, 1);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);

   /* (c) Two-sided stencil with same ref/mask and differing funcs (single-pass gl_FrontFacing):
    * front (CCW) = GL_EQUAL 0x25 -> left (96 px); back (CW) = GL_NOTEQUAL 0x25 -> right (160 px). */
   p_glStencilFuncSeparate(GL_FRONT, GL_EQUAL, 0x25, 0xff);
   p_glStencilFuncSeparate(GL_BACK, GL_NOTEQUAL, 0x25, 0xff);
   p_glUniform1i(u_slot, 2);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);
   p_glUniform1i(u_slot, 3);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, true);

   /* (d) Two-sided stencil with differing refs (split_faces path):
    * front (CCW) = GL_EQUAL 0x25 -> left (96 px); back (CW) = GL_EQUAL 0x10 -> right (160 px). */
   p_glStencilFuncSeparate(GL_FRONT, GL_EQUAL, 0x25, 0xff);
   p_glStencilFuncSeparate(GL_BACK, GL_EQUAL, 0x10, 0xff);
   p_glUniform1i(u_slot, 4);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);
   p_glUniform1i(u_slot, 5);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, true);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                     GL_SHADER_STORAGE_BARRIER_BIT |
                     GL_TEXTURE_UPDATE_BARRIER_BIT |
                     GL_BUFFER_UPDATE_BARRIER_BIT);

   uint8_t left[4], right[4];
   eft_read_img_px(img, 2, 8, left);
   eft_read_img_px(img, 12, 8, right);
   uint32_t counts[6] = {0, 0, 0, 0, 0, 0};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(counts), counts);
   CHECK(near(left, 0, 255, 0) && near(right, 255, 255, 255),
         "eft stencil equal image: left=%u,%u,%u want 0,255,0 right=%u,%u,%u want 255,255,255",
         left[0], left[1], left[2], right[0], right[1], right[2]);
   CHECK(counts[0] == 96 && counts[1] == 96 && counts[2] == 96 &&
         counts[3] == 160 && counts[4] == 96 && counts[5] == 160,
         "eft stencil ssbo counts: got %u,%u,%u,%u,%u,%u want 96,96,96,160,96,160",
         counts[0], counts[1], counts[2], counts[3], counts[4], counts[5]);

   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(fill_prog);
   p_glDeleteProgram(st_prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

/* Every triangle of both quads must reach the texture, including
 * primitives recorded after a depth snapshot or a batch boundary. */
static void
eft_check_packed_quads(GLuint image, int right)
{
   uint8_t texels[16 * 16] = {0};
   p_glBindTexture(GL_TEXTURE_2D, image);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_UNSIGNED_BYTE, texels);
   unsigned mismatches = 0;
   for (unsigned i = 0; i < sizeof(texels); ++i) {
      const int expected = i % 16 < 8 ? 204 : right;
      mismatches += abs((int)texels[i] - expected) > 2;
   }
   CHECK(!mismatches, "eft packed quads: %u incorrect texels, want ~204 and ~%d",
         mismatches, right);
}

static void
eft_test_same_draw_overdraw_and_nested(GLuint vbo)
{
   GLuint col = 0, dep = 0, r8_img = 0, ssbo = 0;
   GLuint fbo = eft_make_fbo(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, &col, &dep);
   p_glGenTextures(1, &r8_img);
   p_glBindTexture(GL_TEXTURE_2D, r8_img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, 16, 16);
   const uint8_t zero_r = 0;
   p_glClearTexImage(r8_img, 0, GL_RED, GL_UNSIGNED_BYTE, &zero_r);

   const uint32_t zeros[4] = {0, 0, 0, 0};
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_COPY);

   /* Consumed atomic return inside nested if/for + packed sub-word r8 imageStore. */
   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "layout(r32ui, binding=1) uniform readonly uimageBuffer vertex_word;\n"
      "flat out uint v_word;\n"
      "uniform int u_last;\n"
      "flat out int v_inst;\n"
      "void main() {\n"
      "  v_word = imageLoad(vertex_word, 0).x;\n"
      "  v_inst = gl_InstanceID;\n"
      "  float z = (gl_InstanceID == 0) ? a_pos.z : 0.4;\n"
      "  if (u_last > 0 && v_inst == u_last) z = -0.8;\n"
      "  gl_Position = vec4(a_pos.xy, z, 1.0);\n"
      "}\n";
   const char *fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(r8, binding=0) uniform writeonly image2D u_r8;\n"
      "layout(std430, binding=0) buffer Data { uint count; uint sum; uint inst_count; uint total; };\n"
      "uniform int u_mode;\n"
      "layout(r32ui, binding=2) uniform readonly uimageBuffer fragment_word;\n"
      "flat in uint v_word;\n"
      "flat in int v_inst;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  if (u_mode == 0) {\n"
      "    uint acc = 0u;\n"
      "    for (int i = 0; i < 2; ++i) {\n"
      "      if (i == 0) {\n"
      "        uint prev = atomicAdd(count, 1u);\n"
      "        acc += prev + 1u;\n"
      "      }\n"
      "    }\n"
      "    if (acc > 0u) atomicAdd(sum, 1u);\n"
      "    imageStore(u_r8, ivec2(gl_FragCoord.xy), vec4(gl_FragCoord.z < 0.5 ? 0.8 : 0.2, 0.0, 0.0, 1.0));\n"
      "  } else {\n"
      "    atomicAdd(inst_count, 1u);\n"
      "    atomicAdd(total, uint(v_inst));\n"
      "    imageStore(u_r8, ivec2(gl_FragCoord.xy), vec4(v_inst == 0 ? 0.8 : 0.2, 0.0, 0.0, 1.0));\n"
      "  }\n"
      "  bool changed = v_word != 1u || imageLoad(fragment_word, 0).x != 1u;\n"
      "  o_col = v_inst == 0 ? vec4(0,1,0,1) : vec4(1,0,float(changed),1);\n"
      "}\n";
   GLuint prog = link_program(vs, fs, "eft same-draw overdraw");
   GLint u_mode = p_glGetUniformLocation(prog, "u_mode");

   GLuint words[2], images[2];
   const uint32_t original = 1, replacement = 2;
   p_glGenBuffers(2, words);
   p_glGenTextures(2, images);
   for (unsigned i = 0; i < 2; ++i) {
      p_glBindBuffer(GL_TEXTURE_BUFFER, words[i]);
      p_glBufferData(GL_TEXTURE_BUFFER, sizeof(original), &original, GL_DYNAMIC_DRAW);
      p_glBindTexture(GL_TEXTURE_BUFFER, images[i]);
      p_glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, words[i]);
      p_glBindImageTexture(i + 1, images[i], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   }

   p_glViewport(0, 0, 16, 16);
   p_glDisable(GL_STENCIL_TEST);
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   p_glDepthMask(GL_TRUE);
   p_glClearDepth(1.0);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   p_glBindImageTexture(0, r8_img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glUseProgram(prog);

   /* 1. Single GL_TRIANGLES draw with two overlapping quads on left half (128 px):
    * near quad (z=-0.4 -> 0.3) followed by far quad (z=+0.4 -> 0.7).
    * Primitive-ordered snapshot must reject the far quad (count==128, sum==128, r8==204). */
   const float two_quads[12 * 3] = {
      -1.0f, -1.0f, -0.4f,  0.0f, -1.0f, -0.4f,  0.0f,  1.0f, -0.4f,
      -1.0f, -1.0f, -0.4f,  0.0f,  1.0f, -0.4f, -1.0f,  1.0f, -0.4f,
      -1.0f, -1.0f,  0.4f,  0.0f, -1.0f,  0.4f,  0.0f,  1.0f,  0.4f,
      -1.0f, -1.0f,  0.4f,  0.0f,  1.0f,  0.4f, -1.0f,  1.0f,  0.4f,
   };
   p_glUniform1i(u_mode, 0);
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(two_quads), two_quads, GL_STREAM_DRAW);
   p_glDrawArrays(GL_TRIANGLES, 0, 12);

   /* 2. Single instanced draw on right half (128 px): instance 0 at z=-0.4, instance 1 at z=+0.4.
    * Instance 1 must be rejected (inst_count==128, r8==204). */
   const float right_quad[6 * 3] = {
       0.0f, -1.0f, -0.4f,  1.0f, -1.0f, -0.4f,  1.0f,  1.0f, -0.4f,
       0.0f, -1.0f, -0.4f,  1.0f,  1.0f, -0.4f,  0.0f,  1.0f, -0.4f,
   };
   p_glUniform1i(u_mode, 1);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(right_quad), right_quad, GL_STREAM_DRAW);
   p_glDrawArraysInstanced(GL_TRIANGLES, 0, 6, 2);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                     GL_SHADER_STORAGE_BARRIER_BIT |
                     GL_TEXTURE_UPDATE_BARRIER_BIT |
                     GL_BUFFER_UPDATE_BARRIER_BIT);

   uint32_t data[4] = {0, 0, 0, 0};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(data), data);
   CHECK(data[0] == 128 && data[1] == 128 && data[2] == 128,
         "eft same-draw overdraw+nested atomic: got %u,%u,%u want 128,128,128",
         data[0], data[1], data[2]);
   eft_check_packed_quads(r8_img, 204);

   /* Each triangle and instance needs a fresh depth snapshot. No single
    * command encoder can hold this many passes. The first batch must
    * see the coherent vertex update. Only the first and last quads pass. */
   enum { INSTANCES = 8193 };
   GLuint stream = 0;
   p_glGenBuffers(1, &stream);
   p_glBindBuffer(GL_ARRAY_BUFFER, stream);
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   const float empty[6 * 3] = {0};
   p_glBufferStorage(GL_ARRAY_BUFFER, sizeof(empty), empty, flags);
   float *mapped = p_glMapBufferRange(GL_ARRAY_BUFFER, 0, sizeof(empty), flags);
   CHECK(mapped, "eft ordered batches: coherent vertex map");
   p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);
   p_glClear(GL_DEPTH_BUFFER_BIT);
   p_glFinish();
   if (mapped)
      memcpy(mapped, right_quad, sizeof(right_quad));
   p_glUniform1i(p_glGetUniformLocation(prog, "u_last"), INSTANCES - 1);
   p_glDrawArraysInstanced(GL_TRIANGLES, 0, 6, INSTANCES);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT |
                     GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(data), data);
   CHECK(data[2] == 384 && data[3] == 128 * (INSTANCES - 1),
         "eft ordered batches: %u writes, instance sum %u", data[2], data[3]);
   eft_check_packed_quads(r8_img, 51);
   uint8_t px[4] = {0};
   p_glReadPixels(12, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px, 255, 0, 0), "eft ordered batches: missing last instance");
   p_glDisable(GL_DEPTH_TEST);
   p_glDrawArrays(GL_TRIANGLES, 0, 6);
   p_glReadPixels(12, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px, 0, 255, 0), "eft ordered batches: missing follow-up draw");
   /* Leave the last quad in a fresh batch. Update only one stage at a
    * time so a submit for the other buffer cannot hide a missing dependency. */
   enum { TAIL_INSTANCES = 513 };
   p_glEnable(GL_DEPTH_TEST);
   p_glUniform1i(p_glGetUniformLocation(prog, "u_last"), TAIL_INSTANCES - 1);
   for (unsigned i = 0; i < 2; ++i) {
      p_glBindBuffer(GL_TEXTURE_BUFFER, words[i]);
      p_glClear(GL_DEPTH_BUFFER_BIT);
      p_glDrawArraysInstanced(GL_TRIANGLES, 0, 6, TAIL_INSTANCES);
      p_glBufferSubData(GL_TEXTURE_BUFFER, 0, sizeof(replacement), &replacement);
      p_glReadPixels(12, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(near(px, 255, 0, 0), "eft ordered image %u: got %u,%u,%u", i, px[0], px[1], px[2]);
      p_glBufferSubData(GL_TEXTURE_BUFFER, 0, sizeof(original), &original);
   }
   p_glDeleteTextures(2, images);
   p_glDeleteBuffers(2, words);
   if (mapped)
      p_glUnmapBuffer(GL_ARRAY_BUFFER);
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);
   p_glDeleteBuffers(1, &stream);

   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteTextures(1, &r8_img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

static void
eft_test_fragdepth_and_offset_clamp(GLuint vbo)
{
   void (*p_glPolygonOffsetClampEXT_local)(GLfloat, GLfloat, GLfloat) =
      (void (*)(GLfloat, GLfloat, GLfloat))wink_get_proc_address("glPolygonOffsetClampEXT");
   GLuint col = 0, dep = 0, img = 0;
   GLuint fbo = eft_make_fbo(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, &col, &dep);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t zero[4] = {0, 0, 0, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "void main() { gl_Position = vec4(a_pos, 1.0); }\n";
   const char *fd_fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  gl_FragDepth = 0.05;\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), vec4(1.0, 0.0, 0.0, 1.0));\n"
      "  o_col = vec4(1.0, 0.0, 0.0, 1.0);\n"
      "}\n";
   const char *oc_fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), vec4(0.0, 1.0, 0.0, 1.0));\n"
      "  o_col = vec4(0.0, 1.0, 0.0, 1.0);\n"
      "}\n";
   GLuint fd_prog = link_program(vs, fd_fs, "eft ignore fragdepth");
   GLuint oc_prog = link_program(vs, oc_fs, "eft offset clamp");

   /* 1. OpenGL 4.6 §15.2.4: gl_FragDepth=0.05 must be ignored when early_fragment_tests is set.
    * Depth cleared to 0.3 (with glDepthMask(GL_TRUE) so glClear actually writes depth!);
    * quad at z_ndc=+0.4 (raster depth 0.7 > 0.3) must fail GL_LESS even though gl_FragDepth=0.05 < 0.3. */
   p_glViewport(0, 0, 16, 16);
   p_glDisable(GL_STENCIL_TEST);
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   p_glDepthMask(GL_TRUE);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClearDepth(0.3);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   p_glDepthMask(GL_FALSE);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(fd_prog);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.4f, 0.4f, false);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t px_img[4], px_col[4];
   eft_read_img_px(img, 8, 8, px_img);
   p_glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px_col);
   CHECK(near(px_img, 0, 0, 0) && near(px_col, 0, 0, 0),
         "eft ignore user gl_FragDepth: img=%u,%u,%u col=%u,%u,%u want 0,0,0",
         px_img[0], px_img[1], px_img[2], px_col[0], px_col[1], px_col[2]);

   /* 2. Finite polygon-offset clamp: units=-1e7 would pull z=0.5 to 0.0 unclamped,
    * while clamp=-0.05 caps the offset at -0.05 -> biased depth = 0.45.
    * 2a: stored=0.50 -> 0.45 < 0.50 -> BOTH color and imageStore must PASS.
    * 2b: stored=0.42 -> 0.45 < 0.42 is false (unclamped 0.0 would pass!) -> BOTH must FAIL. */
   if (p_glPolygonOffsetClampEXT_local) {
      p_glDepthMask(GL_TRUE);
      p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      p_glClearDepth(0.5);
      p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      p_glDepthMask(GL_FALSE);
      p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
      p_glEnable(GL_POLYGON_OFFSET_FILL);
      p_glPolygonOffsetClampEXT_local(0.0f, -10000000.0f, -0.05f);
      p_glUseProgram(oc_prog);
      eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);
      p_glDisable(GL_POLYGON_OFFSET_FILL);
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

      eft_read_img_px(img, 8, 8, px_img);
      p_glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px_col);
      CHECK(near(px_img, 0, 255, 0) && near(px_col, 0, 255, 0),
            "eft polygon-offset clamp pass: img=%u,%u,%u col=%u,%u,%u want 0,255,0",
            px_img[0], px_img[1], px_img[2], px_col[0], px_col[1], px_col[2]);

      p_glDepthMask(GL_TRUE);
      p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      p_glClearDepth(0.42);
      p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      p_glDepthMask(GL_FALSE);
      p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
      p_glEnable(GL_POLYGON_OFFSET_FILL);
      p_glPolygonOffsetClampEXT_local(0.0f, -10000000.0f, -0.05f);
      p_glUseProgram(oc_prog);
      eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);
      p_glDisable(GL_POLYGON_OFFSET_FILL);
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

      eft_read_img_px(img, 8, 8, px_img);
      p_glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px_col);
      CHECK(near(px_img, 0, 0, 0) && near(px_col, 0, 0, 0),
            "eft polygon-offset clamp cap: img=%u,%u,%u col=%u,%u,%u want 0,0,0",
            px_img[0], px_img[1], px_img[2], px_col[0], px_col[1], px_col[2]);
   }

   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(fd_prog);
   p_glDeleteProgram(oc_prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

static void
eft_run_msaa_depth_resolve_check(GLuint ms_fbo, GLuint ss_fbo, GLuint ss_tex,
                                 GLuint show_prog, double depth_val,
                                 int want_r, const char *label)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, ms_fbo);
   p_glViewport(0, 0, 4, 4);
   p_glDepthMask(GL_TRUE);
   p_glClearDepth(depth_val);
   p_glClear(GL_DEPTH_BUFFER_BIT);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, ms_fbo);
   p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ss_fbo);
   p_glBlitFramebuffer(0, 0, 4, 4, 0, 0, 4, 4, GL_DEPTH_BUFFER_BIT, GL_NEAREST);

   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDisable(GL_DEPTH_TEST);
   p_glDisable(GL_STENCIL_TEST);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, ss_tex);
   p_glUseProgram(show_prog);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, want_r, 0, 0), "%s: read %u,%u,%u want %d,0,0",
         label, px[0], px[1], px[2], want_r);
}

/* Verifies the D24 quantization probe (single-sample depth_resolve_layout) and
 * 4-sample D32F MSAA depth resolve (msaa_depth_layout) do not stomp each other
 * in either ordering across multiple resolves. */
static void
eft_test_msaa_resolve_ordering(GLuint vbo)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2D depth; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(depth,ivec2(1,1),0).r,0,0,1); }\n";
   GLuint show_prog = link_program(vs, show, "eft msaa resolve show");
   GLuint fbos[2] = {0, 0}, texs[2] = {0, 0};
   const GLenum none = GL_NONE;
   p_glGenTextures(2, texs);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, texs[0]);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4,
                               GL_DEPTH_COMPONENT32F, 4, 4, GL_TRUE);
   p_glBindTexture(GL_TEXTURE_2D, texs[1]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, 4, 4);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glGenFramebuffers(2, fbos);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_TEXTURE_2D_MULTISAMPLE, texs[0], 0);
   p_glDrawBuffers(1, &none);
   p_glReadBuffer(GL_NONE);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_TEXTURE_2D, texs[1], 0);
   p_glDrawBuffers(1, &none);
   p_glReadBuffer(GL_NONE);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);

   /* Ordering A: D24 early-test draw -> 4x D32F resolve -> second 4x D32F resolve. */
   eft_test_depth_equal(vbo, GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT, "d24-before-msaa");
   eft_run_msaa_depth_resolve_check(fbos[0], fbos[1], texs[1], show_prog,
                                    0.25, 64, "eft msaa after d24 (1st)");
   eft_run_msaa_depth_resolve_check(fbos[0], fbos[1], texs[1], show_prog,
                                    0.75, 191, "eft msaa after d24 (2nd)");

   /* Ordering B: 4x D32F resolve -> D24S8 early-test draw -> second 4x D32F resolve. */
   eft_run_msaa_depth_resolve_check(fbos[0], fbos[1], texs[1], show_prog,
                                    0.25, 64, "eft msaa before d24s8");
   eft_test_depth_equal(vbo, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, "d24s8-between-msaa");
   eft_run_msaa_depth_resolve_check(fbos[0], fbos[1], texs[1], show_prog,
                                    0.75, 191, "eft msaa after d24s8");

   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(show_prog);
   p_glDeleteFramebuffers(2, fbos);
   p_glDeleteTextures(2, texs);
}

static void
eft_test_indexed_wide_points(GLuint vbo)
{
   void (*p_glPointSize_local)(GLfloat) =
      (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   CHECK(p_glPointSize_local != NULL, "eft indexed wide points: missing glPointSize");
   if (!p_glPointSize_local)
      return;
   GLuint col = 0, dep = 0, img = 0, ebo = 0;
   GLuint fbo = eft_make_fbo(GL_DEPTH_COMPONENT32F, GL_DEPTH_ATTACHMENT, &col, &dep);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t zero[4] = {0, 0, 0, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "out vec4 v_col;\n"
      "void main() {\n"
      "  v_col = a_pos.z < 0.0 ? vec4(0.0, 1.0, 0.0, 1.0) : vec4(1.0, 0.0, 0.0, 1.0);\n"
      "  gl_Position = vec4(a_pos, 1.0);\n"
      "}\n";
   const char *fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "in vec4 v_col;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), v_col);\n"
      "  o_col = v_col;\n"
      "}\n";
   GLuint prog = link_program(vs, fs, "eft indexed wide points");

   /* 10 indexed wide points at center: point 0 is near (green), points 1..9 are
    * far (red). Exercises count >= 9 under serial_early (must not overrun the
    * 6-vertex point_expand corner buffer) plus count == 2 at (0.5, 0.5) (must
    * emit both points rather than 0 primitives). */
   const float verts[4 * 3] = {
      0.0f, 0.0f, -0.6f,   /* idx 0: near green at center (8,8) */
      0.0f, 0.0f,  0.2f,   /* idx 1: far red at center (8,8) */
      0.5f, 0.5f, -0.6f,   /* idx 2: near green at (12,12) */
      0.5f, 0.5f,  0.2f,   /* idx 3: far red at (12,12) */
   };
   const uint16_t indices[12] = {
      0, 1, 1, 1, 1, 1, 1, 1, 1, 1,  /* 10 indexed points at center */
      2, 3,                           /* 2 indexed points at (12,12) */
   };
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
   p_glGenBuffers(1, &ebo);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STREAM_DRAW);

   p_glViewport(0, 0, 16, 16);
   p_glDisable(GL_STENCIL_TEST);
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   p_glDepthMask(GL_TRUE);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClearDepth(1.0);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(prog);
   p_glPointSize_local(6.0f);
   p_glDrawElements(GL_POINTS, 10, GL_UNSIGNED_SHORT, (const void *)0);
   p_glDrawElements(GL_POINTS, 2, GL_UNSIGNED_SHORT,
                    (const void *)(10 * sizeof(uint16_t)));
   p_glPointSize_local(1.0f);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t img_c[4], col_c[4], img_q[4], col_q[4];
   eft_read_img_px(img, 8, 8, img_c);
   p_glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, col_c);
   eft_read_img_px(img, 12, 12, img_q);
   p_glReadPixels(12, 12, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, col_q);
   CHECK(near(img_c, 0, 255, 0) && near(col_c, 0, 255, 0) &&
         near(img_q, 0, 255, 0) && near(col_q, 0, 255, 0),
         "eft indexed wide points: c_img=%u,%u,%u c_col=%u,%u,%u q_img=%u,%u,%u q_col=%u,%u,%u want 0,255,0",
         img_c[0], img_c[1], img_c[2], col_c[0], col_c[1], col_c[2],
         img_q[0], img_q[1], img_q[2], col_q[0], col_q[1], col_q[2]);

   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   p_glDeleteBuffers(1, &ebo);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &col);
   p_glDeleteTextures(1, &dep);
}

static void
eft_test_msaa_cross_face_stencil(GLuint vbo)
{
   void (*p_glCullFace_local)(GLenum) =
      (void (*)(GLenum))wink_get_proc_address("glCullFace");
   void (*p_glStencilMaskSeparate_local)(GLenum, GLuint) =
      (void (*)(GLenum, GLuint))wink_get_proc_address("glStencilMaskSeparate");
   CHECK(p_glCullFace_local != NULL && p_glStencilMaskSeparate_local != NULL,
         "eft msaa cross-face stencil: missing glCullFace or glStencilMaskSeparate");
   if (!p_glCullFace_local || !p_glStencilMaskSeparate_local)
      return;
   GLuint fbo = 0, ms_col = 0, ms_ds = 0, img = 0;
   p_glGenTextures(1, &ms_col);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, ms_col);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 16, 16, GL_TRUE);
   p_glGenTextures(1, &ms_ds);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, ms_ds);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_DEPTH24_STENCIL8, 16, 16, GL_TRUE);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D_MULTISAMPLE, ms_col, 0);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                            GL_TEXTURE_2D_MULTISAMPLE, ms_ds, 0);
   p_glGenTextures(1, &img);
   p_glBindTexture(GL_TEXTURE_2D, img);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
   const uint8_t zero[4] = {0, 0, 0, 255};
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);

   const char *vs = "#version 430 core\n"
      "layout(location=0) in vec3 a_pos;\n"
      "void main() { gl_Position = vec4(a_pos, 1.0); }\n";
   const char *fs = "#version 430 core\n"
      "layout(early_fragment_tests) in;\n"
      "layout(rgba8, binding=0) uniform writeonly image2D u_img;\n"
      "out vec4 o_col;\n"
      "void main() {\n"
      "  imageStore(u_img, ivec2(gl_FragCoord.xy), vec4(1.0, 0.0, 0.0, 1.0));\n"
      "  o_col = vec4(1.0, 0.0, 0.0, 1.0);\n"
      "}\n";
   GLuint prog = link_program(vs, fs, "eft msaa cross-face stencil");

   p_glViewport(0, 0, 16, 16);
   p_glDisable(GL_DEPTH_TEST);
   p_glStencilMask(0xff);
   p_glClearStencil(0);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   p_glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
   p_glUseProgram(prog);

   /* 1. Cross-face mask/op combination on 4x MSAA: front has writemask=0xff
    * with ops=KEEP, back has writemask=0x00 with zpass=REPLACE, and back faces
    * are culled. Key builder and draw path must agree (no MSAA snapshot copy
    * or multisample view mismatch; webgpu_errors == 0). */
   p_glEnable(GL_CULL_FACE);
   p_glCullFace_local(GL_BACK);
   p_glEnable(GL_STENCIL_TEST);
   p_glStencilFuncSeparate(GL_FRONT, GL_EQUAL, 1, 0xff);
   p_glStencilFuncSeparate(GL_BACK, GL_EQUAL, 1, 0xff);
   p_glStencilMaskSeparate_local(GL_FRONT, 0xff);
   p_glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_KEEP);
   p_glStencilMaskSeparate_local(GL_BACK, 0x00);
   p_glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_REPLACE);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);

   /* 2. Zero-copy read-only 4x MSAA stencil gating still suppresses imageStore
    * when both faces have KEEP ops and stencil is 0 != 1. */
   p_glClearTexImage(img, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
   p_glStencilMaskSeparate_local(GL_FRONT, 0x00);
   p_glStencilOpSeparate(GL_FRONT_AND_BACK, GL_KEEP, GL_KEEP, GL_KEEP);
   eft_draw_quad(vbo, -1.0f, 1.0f, 0.0f, 0.0f, false);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   uint8_t px[4];
   eft_read_img_px(img, 8, 8, px);
   CHECK(near(px, 0, 0, 0),
         "eft msaa read-only stencil gate: img=%u,%u,%u want 0,0,0",
         px[0], px[1], px[2]);

   p_glDisable(GL_CULL_FACE);
   p_glDisable(GL_STENCIL_TEST);
   p_glStencilMask(0xff);
   p_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &img);
   p_glDeleteTextures(1, &ms_col);
   p_glDeleteTextures(1, &ms_ds);
}

static void
early_fragment_tests(void)
{
   GLuint vao = 0, vbo = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &vbo);
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   p_glEnableVertexAttribArray(0);
   p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);

   eft_test_msaa_resolve_ordering(vbo);
   eft_test_depth_equal(vbo, GL_DEPTH_COMPONENT32F, GL_DEPTH_ATTACHMENT, "d32f");
   eft_test_depth_equal(vbo, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, "d24s8");
   eft_test_depth_equal(vbo, GL_DEPTH_COMPONENT16, GL_DEPTH_ATTACHMENT, "d16");
   eft_test_depth_less_and_write(vbo);
   eft_test_stencil(vbo);
   eft_test_same_draw_overdraw_and_nested(vbo);
   eft_test_fragdepth_and_offset_clamp(vbo);
   eft_test_indexed_wide_points(vbo);
   eft_test_msaa_cross_face_stencil(vbo);

   p_glDisable(GL_STENCIL_TEST);
   p_glDisable(GL_DEPTH_TEST);
   p_glDepthMask(GL_TRUE);
   p_glDepthFunc(GL_LESS);
   p_glStencilMask(0xff);
   p_glStencilFunc(GL_ALWAYS, 0, 0xff);
   p_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(0);
   p_glBindBuffer(GL_ARRAY_BUFFER, 0);
   p_glBindVertexArray(0);
   p_glDeleteBuffers(1, &vbo);
   p_glDeleteVertexArrays(1, &vao);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "early_fragment_tests: err=0x%x lost=%d",
         p_glGetError(), wink_device_lost());
}

extern uint64_t gex_wgpu_view_conversions;
extern uint64_t gex_wgpu_doomed_bytes;
#ifdef __wasi__
extern uint64_t wink_test_refused_creations;
#endif

static void
store_without_rasterization(void)
{
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glDrawArrays(GL_POINTS, 0, 1);
   p_glDisable(GL_RASTERIZER_DISCARD);
}

/* Pack four half-float values (two per float32 texel) into a GL_RG32F pair. */
static void
pack_half4_to_rg32f(const uint16_t h[4], float out[2])
{
   const uint32_t words[2] = {
      (uint32_t)h[0] | ((uint32_t)h[1] << 16),
      (uint32_t)h[2] | ((uint32_t)h[3] << 16),
   };
   memcpy(out, words, sizeof(words));
}

static void
fill_rg32f_mip(GLenum target, GLint level, GLsizei w, GLsizei h,
               GLint layer, const uint16_t halfs[4])
{
   float texel[2];
   pack_half4_to_rg32f(halfs, texel);
   float buf[16 * 16 * 2];
   const int count = w * h;
   for (int i = 0; i < count; ++i) {
      buf[i * 2] = texel[0];
      buf[i * 2 + 1] = texel[1];
   }
   if (target == GL_TEXTURE_2D) {
      p_glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, w, h,
                        GL_RG, GL_FLOAT, buf);
      return;
   }
   p_glTexSubImage3D(target, level, 0, 0, layer, w, h, 1,
                     GL_RG, GL_FLOAT, buf);
}

static void
check_reinterpret_lod(GLuint prog, GLint lod_loc, GLint alpha_loc, int lod,
                      const int want[4], const char *label)
{
   p_glViewport(0, 0, W, H);
   p_glUseProgram(prog);
   p_glUniform1i(lod_loc, lod);
   p_glUniform1i(alpha_loc, 0);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t rgb[4];
   read_center(rgb, W, H);
   p_glUniform1i(alpha_loc, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t alpha_px[4];
   read_center(alpha_px, W, H);
   const int ok = near(rgb, want[0], want[1], want[2]) &&
                  abs((int)alpha_px[0] - want[3]) <= 2;
   CHECK(ok, "multimip reinterpret %s lod %d read %u,%u,%u,%u, wanted %d,%d,%d,%d",
         label, lod, rgb[0], rgb[1], rgb[2], alpha_px[0],
         want[0], want[1], want[2], want[3]);
}

/* Multi-mip cross-class sampler views (e.g. GL_RGBA16F over GL_RG32F across
 * levels 0..3 for EEVEE's DoF pyramid) must create, sample every mip via
 * textureLod, cache across draws, and refresh coherently after CPU uploads,
 * FBO draws, and compute image stores -- including non-POT sub-ranges. */
static void
multimip_reinterpret_views(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *sample_fs = "#version 330 core\n"
      "uniform sampler2D tex; uniform int lod; uniform int show_alpha;\n"
      "out vec4 color;\n"
      "void main() {\n"
      "  vec4 v = textureLod(tex, vec2(0.5), float(lod));\n"
      "  color = show_alpha != 0 ? vec4(v.a, 0.0, 0.0, 1.0) : vec4(v.rgb, 1.0);\n"
      "}\n";
   const char *write_fs = "#version 330 core\n"
      "uniform vec4 value; layout(location=0) out vec4 color;\n"
      "void main() { color = value; }\n";
   const char *store_cs = "#version 430 core\n"
      "layout(local_size_x=2,local_size_y=2) in;\n"
      "layout(rg32f, binding=0) writeonly uniform image2D image;\n"
      "uniform vec4 value;\n"
      "void main() { imageStore(image, ivec2(gl_GlobalInvocationID.xy), value); }\n";

   static const uint16_t init_halfs[4][4] = {
      {0x3000, 0x3400, 0x3800, 0x3c00},
      {0x3400, 0x3800, 0x3a00, 0x3c00},
      {0x3800, 0x3a00, 0x3400, 0x3c00},
      {0x3a00, 0x3000, 0x3b00, 0x3800},
   };
   int expect[4][4] = {
      {32, 64, 128, 255},
      {64, 128, 191, 255},
      {128, 191, 64, 255},
      {191, 32, 223, 128},
   };

   GLuint vao, fbo, textures[4];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &fbo);
   p_glGenTextures(4, textures);
   const GLuint sample_prog = link_program(vs, sample_fs, "multimip sample");
   const GLuint write_prog = link_program(vs, write_fs, "multimip draw write");
   const GLuint store_prog = view_compute_program(store_cs);
   const GLint lod_loc = p_glGetUniformLocation(sample_prog, "lod");
   const GLint alpha_loc = p_glGetUniformLocation(sample_prog, "show_alpha");

   /* 1. Exact 4-mip (levels 0..3) GL_RGBA16F view of GL_RG32F 2D texture. */
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 4, GL_RG32F, 16, 16);
   for (int m = 0; m < 4; ++m)
      fill_rg32f_mip(GL_TEXTURE_2D, m, 16 >> m, 16 >> m, 0, init_halfs[m]);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RGBA16F, 0, 4, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

   uint64_t before = gex_wgpu_view_conversions;
   for (int m = 0; m < 4; ++m)
      check_reinterpret_lod(sample_prog, lod_loc, alpha_loc, m, expect[m], "init");
   CHECK(gex_wgpu_view_conversions - before == 1,
         "multimip reinterpret init: %u conversions, wanted 1",
         (unsigned)(gex_wgpu_view_conversions - before));

   /* 2. CPU upload to mip 2 triggers one coherent refresh across all mips. */
   static const uint16_t upload_h[4] = {0x3b00, 0x3600, 0x3000, 0x3c00};
   const int upload_want[4] = {223, 96, 32, 255};
   memcpy(expect[2], upload_want, sizeof(upload_want));
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   fill_rg32f_mip(GL_TEXTURE_2D, 2, 4, 4, 0, upload_h);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   before = gex_wgpu_view_conversions;
   for (int m = 0; m < 4; ++m)
      check_reinterpret_lod(sample_prog, lod_loc, alpha_loc, m, expect[m], "upload");
   CHECK(gex_wgpu_view_conversions - before == 1,
         "multimip reinterpret upload: %u conversions, wanted 1",
         (unsigned)(gex_wgpu_view_conversions - before));

   /* 3. FBO render write to mip 1 refreshes the multi-mip view coherently. */
   static const uint16_t draw_h[4] = {0x3900, 0x3400, 0x3b00, 0x3c00};
   const int draw_want[4] = {159, 64, 223, 255};
   memcpy(expect[1], draw_want, sizeof(draw_want));
   float draw_rg[2];
   pack_half4_to_rg32f(draw_h, draw_rg);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, textures[0], 1);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "multimip reinterpret: mip 1 framebuffer incomplete");
   p_glViewport(0, 0, 8, 8);
   p_glUseProgram(write_prog);
   p_glUniform4f(p_glGetUniformLocation(write_prog, "value"),
                 draw_rg[0], draw_rg[1], 0.0f, 1.0f);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   before = gex_wgpu_view_conversions;
   for (int m = 0; m < 4; ++m)
      check_reinterpret_lod(sample_prog, lod_loc, alpha_loc, m, expect[m], "draw");
   CHECK(gex_wgpu_view_conversions - before == 1,
         "multimip reinterpret draw: %u conversions, wanted 1",
         (unsigned)(gex_wgpu_view_conversions - before));

   /* 4. Compute imageStore to mip 3 refreshes the multi-mip view coherently. */
   static const uint16_t cs_h[4] = {0x3600, 0x3900, 0x3400, 0x3a00};
   const int cs_want[4] = {96, 159, 64, 191};
   memcpy(expect[3], cs_want, sizeof(cs_want));
   float cs_rg[2];
   pack_half4_to_rg32f(cs_h, cs_rg);
   p_glUseProgram(store_prog);
   p_glUniform4f(p_glGetUniformLocation(store_prog, "value"),
                 cs_rg[0], cs_rg[1], 0.0f, 0.0f);
   p_glBindImageTexture(0, textures[0], 3, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RG32F);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   before = gex_wgpu_view_conversions;
   for (int m = 0; m < 4; ++m)
      check_reinterpret_lod(sample_prog, lod_loc, alpha_loc, m, expect[m], "compute");
   CHECK(gex_wgpu_view_conversions - before == 1,
         "multimip reinterpret compute: %u conversions, wanted 1",
         (unsigned)(gex_wgpu_view_conversions - before));

   /* 5. Non-POT 13x11 2D array subset (levels 1..3, layer 1) down to 1x1. */
   static const uint16_t npot_h[3][4] = {
      {0x3400, 0x3a00, 0x3000, 0x3c00},
      {0x3a00, 0x3600, 0x3800, 0x3800},
      {0x3800, 0x3000, 0x3c00, 0x3a00},
   };
   static const int npot_want[3][4] = {
      {64, 191, 32, 255},
      {191, 96, 128, 128},
      {128, 32, 255, 191},
   };
   static const GLsizei npot_w[3] = {6, 3, 1};
   static const GLsizei npot_hgt[3] = {5, 2, 1};
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[2]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 4, GL_RG32F, 13, 11, 2);
   for (int m = 0; m < 3; ++m)
      fill_rg32f_mip(GL_TEXTURE_2D_ARRAY, 1 + m, npot_w[m], npot_hgt[m], 1, npot_h[m]);
   p_glTextureView(textures[3], GL_TEXTURE_2D, textures[2], GL_RGBA16F, 1, 3, 1, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[3]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   for (int m = 0; m < 3; ++m)
      check_reinterpret_lod(sample_prog, lod_loc, alpha_loc, m, npot_want[m], "npot-array");

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "multimip reinterpret views: context failed");
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(4, textures);
   p_glDeleteProgram(sample_prog);
   p_glDeleteProgram(write_prog);
   p_glDeleteProgram(store_prog);
   p_glDeleteVertexArrays(1, &vao);
}

static int
alias_vec4_close(const float got[4], float r, float g, float b, float a)
{
   return fabsf(got[0] - r) <= 1e-3f && fabsf(got[1] - g) <= 1e-3f &&
          fabsf(got[2] - b) <= 1e-3f && fabsf(got[3] - a) <= 1e-3f;
}

static void
read_four_rgba16f_mips(GLuint prog, GLuint ssbo, GLuint tex, float out_vals[4][4])
{
   const float sentinel[16] = {
      -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
   };
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(sentinel), sentinel);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   for (GLint mip = 0; mip < 4; ++mip)
      p_glBindImageTexture((GLuint)mip, tex, mip, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glUseProgram(prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 16 * sizeof(float), out_vals);
}

/* EEVEE DoF reduce binds 4 mip levels (128x128..16x16) of a pooled RG32F
 * texture as RGBA16F shader images in a single dispatch. Each subresource
 * (format, level, layer range, access) must keep its own live image alias
 * rather than dooming and destroying earlier aliases before submit, and
 * every writable alias must flush back to its own mip level and layer. */
static void
multimip_image_aliases(void)
{
   const char *reduce_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(rgba16f, binding=0) uniform image2D lod0;\n"
      "layout(rgba16f, binding=1) writeonly uniform image2D lod1;\n"
      "layout(rgba16f, binding=2) writeonly uniform image2D lod2;\n"
      "layout(rgba16f, binding=3) writeonly uniform image2D lod3;\n"
      "void main() {\n"
      "  vec4 v = imageLoad(lod0, ivec2(0, 0));\n"
      "  imageStore(lod0, ivec2(0, 0), v + vec4(0.5));\n"
      "  imageStore(lod1, ivec2(0, 0), v * 2.0);\n"
      "  imageStore(lod2, ivec2(0, 0), v * 3.0);\n"
      "  imageStore(lod3, ivec2(0, 0), v * 4.0);\n"
      "}\n";
   const char *read4_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(rgba16f, binding=0) readonly uniform image2D lod0;\n"
      "layout(rgba16f, binding=1) readonly uniform image2D lod1;\n"
      "layout(rgba16f, binding=2) readonly uniform image2D lod2;\n"
      "layout(rgba16f, binding=3) readonly uniform image2D lod3;\n"
      "layout(std430, binding=0) writeonly buffer Out { vec4 values[4]; };\n"
      "void main() {\n"
      "  values[0] = imageLoad(lod0, ivec2(0, 0));\n"
      "  values[1] = imageLoad(lod1, ivec2(0, 0));\n"
      "  values[2] = imageLoad(lod2, ivec2(0, 0));\n"
      "  values[3] = imageLoad(lod3, ivec2(0, 0));\n"
      "}\n";
   const char *layers_write_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(rgba16f, binding=0) writeonly uniform image2D l0;\n"
      "layout(rgba16f, binding=1) writeonly uniform image2D l1;\n"
      "void main() {\n"
      "  imageStore(l0, ivec2(0, 0), vec4(1.0, 2.0, 3.0, 4.0));\n"
      "  imageStore(l1, ivec2(0, 0), vec4(4.0, 3.0, 2.0, 1.0));\n"
      "}\n";
   const char *layers_read_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(rgba16f, binding=0) readonly uniform image2D l0;\n"
      "layout(rgba16f, binding=1) readonly uniform image2D l1;\n"
      "layout(std430, binding=0) writeonly buffer Out { vec4 values[2]; };\n"
      "void main() {\n"
      "  values[0] = imageLoad(l0, ivec2(0, 0));\n"
      "  values[1] = imageLoad(l1, ivec2(0, 0));\n"
      "}\n";
   const char *ro_rw_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(rgba16f, binding=0) readonly uniform image2D src;\n"
      "layout(rgba16f, binding=1) writeonly uniform image2D dst;\n"
      "void main() {\n"
      "  imageStore(dst, ivec2(0, 0), imageLoad(src, ivec2(0, 0)) + vec4(1.0));\n"
      "}\n";
   const char *sampled_multi_cs = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "uniform sampler2D src_tex;\n"
      "layout(rgba16f, binding=0) writeonly uniform image2D out1;\n"
      "layout(rgba16f, binding=1) writeonly uniform image2D out2;\n"
      "void main() {\n"
      "  vec4 v = texelFetch(src_tex, ivec2(0, 0), 0);\n"
      "  imageStore(out1, ivec2(0, 0), v * 2.0);\n"
      "  imageStore(out2, ivec2(0, 0), v * 3.0);\n"
      "}\n";
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *frag_multi_fs = "#version 430 core\n"
      "layout(rgba16f, binding=0) writeonly uniform image2D m1;\n"
      "layout(rgba16f, binding=1) writeonly uniform image2D m2;\n"
      "out vec4 color;\n"
      "void main() {\n"
      "  if (ivec2(gl_FragCoord.xy) == ivec2(0, 0)) {\n"
      "    imageStore(m1, ivec2(0, 0), vec4(6.0, 5.0, 4.0, 3.0));\n"
      "    imageStore(m2, ivec2(0, 0), vec4(3.0, 4.0, 5.0, 6.0));\n"
      "  }\n"
      "  color = vec4(0.0, 1.0, 0.0, 1.0);\n"
      "}\n";

   const GLuint reduce_prog = view_compute_program(reduce_cs);
   const GLuint read4_prog = view_compute_program(read4_cs);
   const GLuint layers_write_prog = view_compute_program(layers_write_cs);
   const GLuint layers_read_prog = view_compute_program(layers_read_cs);
   const GLuint ro_rw_prog = view_compute_program(ro_rw_cs);
   const GLuint sampled_multi_prog = view_compute_program(sampled_multi_cs);
   const GLuint frag_multi_prog = link_program(vs, frag_multi_fs, "frag multimip image alias");

   GLuint ssbo = 0, vao = 0, tex_rg32f = 0, tex_arr = 0, tex_rgba16f = 0;
   p_glGenBuffers(1, &ssbo);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, 16 * sizeof(float), NULL, GL_DYNAMIC_READ);
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);

   /* 1. 4-mip GL_RG32F (128x128 -> 64x64 -> 32x32 -> 16x16) aliased as GL_RGBA16F. */
   p_glGenTextures(1, &tex_rg32f);
   p_glBindTexture(GL_TEXTURE_2D, tex_rg32f);
   p_glTexStorage2D(GL_TEXTURE_2D, 4, GL_RG32F, 128, 128);
   const uint16_t init_h[4] = {0x3c00u, 0x4000u, 0x4200u, 0x4400u}; /* 1, 2, 3, 4 */
   float init_rg32f[2];
   pack_half4_to_rg32f(init_h, init_rg32f);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RG, GL_FLOAT, init_rg32f);

   for (GLint mip = 0; mip < 4; ++mip) {
      p_glBindImageTexture((GLuint)mip, tex_rg32f, mip, GL_FALSE, 0,
                           mip == 0 ? GL_READ_WRITE : GL_WRITE_ONLY, GL_RGBA16F);
   }
   p_glUseProgram(reduce_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   float got4[4][4] = {{0}};
   read_four_rgba16f_mips(read4_prog, ssbo, tex_rg32f, got4);
   CHECK(alias_vec4_close(got4[0], 1.5f, 2.5f, 3.5f, 4.5f) &&
         alias_vec4_close(got4[1], 2.0f, 4.0f, 6.0f, 8.0f) &&
         alias_vec4_close(got4[2], 3.0f, 6.0f, 9.0f, 12.0f) &&
         alias_vec4_close(got4[3], 4.0f, 8.0f, 12.0f, 16.0f),
         "multimip alias pass 1: m0=(%g,%g,%g,%g) m1=(%g,%g,%g,%g) m2=(%g,%g,%g,%g) m3=(%g,%g,%g,%g)",
         got4[0][0], got4[0][1], got4[0][2], got4[0][3],
         got4[1][0], got4[1][1], got4[1][2], got4[1][3],
         got4[2][0], got4[2][1], got4[2][2], got4[2][3],
         got4[3][0], got4[3][1], got4[3][2], got4[3][3]);

   /* Second dispatch reuses all 4 cached per-mip aliases and re-seeds mip 0. */
   for (GLint mip = 0; mip < 4; ++mip) {
      p_glBindImageTexture((GLuint)mip, tex_rg32f, mip, GL_FALSE, 0,
                           mip == 0 ? GL_READ_WRITE : GL_WRITE_ONLY, GL_RGBA16F);
   }
   p_glUseProgram(reduce_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   read_four_rgba16f_mips(read4_prog, ssbo, tex_rg32f, got4);
   CHECK(alias_vec4_close(got4[0], 2.0f, 3.0f, 4.0f, 5.0f) &&
         alias_vec4_close(got4[1], 3.0f, 5.0f, 7.0f, 9.0f) &&
         alias_vec4_close(got4[2], 4.5f, 7.5f, 10.5f, 13.5f) &&
         alias_vec4_close(got4[3], 6.0f, 10.0f, 14.0f, 18.0f),
         "multimip alias pass 2: m0=(%g,%g,%g,%g) m1=(%g,%g,%g,%g) m2=(%g,%g,%g,%g) m3=(%g,%g,%g,%g)",
         got4[0][0], got4[0][1], got4[0][2], got4[0][3],
         got4[1][0], got4[1][1], got4[1][2], got4[1][3],
         got4[2][0], got4[2][1], got4[2][2], got4[2][3],
         got4[3][0], got4[3][1], got4[3][2], got4[3][3]);

   /* 2. Disjoint array layers of the same GL_RG32F texture bound as GL_RGBA16F. */
   p_glGenTextures(1, &tex_arr);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, tex_arr);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RG32F, 16, 16, 2);
   p_glBindImageTexture(0, tex_arr, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_arr, 0, GL_FALSE, 1, GL_WRITE_ONLY, GL_RGBA16F);
   p_glUseProgram(layers_write_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);

   float got2[2][4] = {{0}};
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glBindImageTexture(0, tex_arr, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_arr, 0, GL_FALSE, 1, GL_READ_ONLY, GL_RGBA16F);
   p_glUseProgram(layers_read_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 8 * sizeof(float), got2);
   CHECK(alias_vec4_close(got2[0], 1.0f, 2.0f, 3.0f, 4.0f) &&
         alias_vec4_close(got2[1], 4.0f, 3.0f, 2.0f, 1.0f),
         "disjoint layer aliases: l0=(%g,%g,%g,%g) l1=(%g,%g,%g,%g)",
         got2[0][0], got2[0][1], got2[0][2], got2[0][3],
         got2[1][0], got2[1][1], got2[1][2], got2[1][3]);

   /* 3. Read-only + write-only alias on the same subresource in one dispatch. */
   p_glBindImageTexture(0, tex_rg32f, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_rg32f, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glUseProgram(ro_rw_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   read_four_rgba16f_mips(read4_prog, ssbo, tex_rg32f, got4);
   CHECK(alias_vec4_close(got4[0], 3.0f, 4.0f, 5.0f, 6.0f),
         "ro+rw same-subresource alias: got (%g,%g,%g,%g) want (3,4,5,6)",
         got4[0][0], got4[0][1], got4[0][2], got4[0][3]);

   /* 4. Fragment multi-mip aliases (mips 1 and 2) flushed on render pass end. */
   p_glBindImageTexture(0, tex_rg32f, 1, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_rg32f, 2, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(frag_multi_prog);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   read_four_rgba16f_mips(read4_prog, ssbo, tex_rg32f, got4);
   CHECK(alias_vec4_close(got4[1], 6.0f, 5.0f, 4.0f, 3.0f) &&
         alias_vec4_close(got4[2], 3.0f, 4.0f, 5.0f, 6.0f),
         "fragment multimip aliases: m1=(%g,%g,%g,%g) m2=(%g,%g,%g,%g)",
         got4[1][0], got4[1][1], got4[1][2], got4[1][3],
         got4[2][0], got4[2][1], got4[2][2], got4[2][3]);

   /* 5. Same-format GL_RGBA16F sampled + multi-mip writable (image_also_sampled). */
   p_glGenTextures(1, &tex_rgba16f);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, tex_rgba16f);
   p_glTexStorage2D(GL_TEXTURE_2D, 3, GL_RGBA16F, 64, 64);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_HALF_FLOAT, init_h);
   p_glBindImageTexture(0, tex_rgba16f, 1, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_rgba16f, 2, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
   p_glUseProgram(sampled_multi_prog);
   p_glUniform1i(p_glGetUniformLocation(sampled_multi_prog, "src_tex"), 0);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glBindImageTexture(0, tex_rgba16f, 1, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glBindImageTexture(1, tex_rgba16f, 2, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glUseProgram(layers_read_prog);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
   memset(got2, 0, sizeof(got2));
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 8 * sizeof(float), got2);
   CHECK(alias_vec4_close(got2[0], 2.0f, 4.0f, 6.0f, 8.0f) &&
         alias_vec4_close(got2[1], 3.0f, 6.0f, 9.0f, 12.0f),
         "sampled + multimip writable aliases: m1=(%g,%g,%g,%g) m2=(%g,%g,%g,%g)",
         got2[0][0], got2[0][1], got2[0][2], got2[0][3],
         got2[1][0], got2[1][1], got2[1][2], got2[1][3]);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "multimip_image_aliases: err=0x%x lost=%d",
         p_glGetError(), wink_device_lost());

   for (unsigned i = 0; i < 4; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glDeleteProgram(reduce_prog);
   p_glDeleteProgram(read4_prog);
   p_glDeleteProgram(layers_write_prog);
   p_glDeleteProgram(layers_read_prog);
   p_glDeleteProgram(ro_rw_prog);
   p_glDeleteProgram(sampled_multi_prog);
   p_glDeleteProgram(frag_multi_prog);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex_rg32f);
   p_glDeleteTextures(1, &tex_arr);
   p_glDeleteTextures(1, &tex_rgba16f);
}

static void
view_follows_writes(GLenum format, GLuint word, int red, int green)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *write = "#version 330 core\n"
      "uniform vec4 value; layout(location=0) out vec4 color;\n"
      "void main() { color=value; }\n";
   const char *show = "#version 330 core\n"
      "uniform sampler2D tex; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec2(1,1),0).rg,0,1); }\n";
   const char *store = "#version 430 core\n"
      "layout(local_size_x=4,local_size_y=4) in;\n"
      "layout(r32f, binding=0) writeonly uniform image2D image; uniform vec4 value;\n"
      "void main() { imageStore(image, ivec2(gl_GlobalInvocationID.xy), value); }\n";
   const char *fstore = "#version 430 core\n"
      "layout(r32f, binding=0) writeonly uniform image2D image; uniform vec4 value;\n"
      "out vec4 color;\n"
      "void main() { color=vec4(0); imageStore(image, ivec2(gl_FragCoord.xy), value); }\n";
   const char *vstore = "#version 430 core\n"
      "layout(r32f, binding=0) writeonly uniform image2D image; uniform vec4 value;\n"
      "void main() { gl_Position=vec4(0,0,0,1); imageStore(image, ivec2(1), value); }\n";
   const char *discard = "#version 430 core\nvoid main() { }\n";
   enum { DRAW, VERTEX_STORE, DISPATCH, FRAGMENT_STORE, WAYS };
   const GLuint programs[WAYS] = {
      link_program(vs, write, "view draw"),
      link_program(vstore, discard, "view vertex store"), view_compute_program(store),
      link_program(vs, fstore, "view fragment store"),
   };
   const char *const ways[WAYS] = {"draw", "vertex store", "compute store", "fragment store"};
   const GLuint shown = link_program(vs, show, "sample converted view");
   GLuint vao, fbo, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 4, 4);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], format, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "view follows writes: incomplete framebuffer");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   for (int turn = 0; turn < 2 * WAYS; ++turn) {
      const uint64_t before = gex_wgpu_view_conversions;
      const int way = turn % WAYS;
      const int scale = 1 + (turn & 1);
      const uint32_t bits = word * scale;
      float value;
      memcpy(&value, &bits, sizeof(value));
      p_glUseProgram(programs[way]);
      p_glUniform4f(p_glGetUniformLocation(programs[way], "value"), value, 0, 0, 0);
      p_glViewport(0, 0, 4, 4);
      if (way == DRAW) {
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         for (int i = 0; i < 20; ++i)
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      } else {
         p_glBindImageTexture(0, textures[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
         if (way == VERTEX_STORE)
            store_without_rasterization();
         if (way == DISPATCH)
            p_glDispatchCompute(1, 1, 1);
         if (way == FRAGMENT_STORE)
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
         p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
      }
      p_glViewport(0, 0, W, H);
      p_glUseProgram(shown);
      for (int i = 0; i < 20; ++i)
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, red * scale, green * scale, 0),
            "view 0x%x after %s read %u,%u, wanted %d,%d",
            format, ways[way], px[0], px[1], red * scale, green * scale);
      const unsigned copies = (unsigned)(gex_wgpu_view_conversions - before);
      CHECK(copies == 1, "view 0x%x after %s: %u conversions, wanted 1", format, ways[way], copies);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "view writes: context failed");
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
   for (int i = 0; i < WAYS; ++i)
      p_glDeleteProgram(programs[i]);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
}

/* Direct MSAA color resolves write a single-sample destination through
 * WebGPU's resolveTarget rather than a normal draw. A reinterpreting view of
 * that destination must refresh after each resolve, and stay cached across
 * repeated draws without another write. */
static void
view_follows_msaa_resolve(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *show = "#version 150 core\n"
      "uniform usampler2D tex; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec2(1,1),0))/255.0; }\n";
   const GLuint shown = link_program(vs, show, "sample resolved view");
   GLuint vao = 0, fbos[2] = {0, 0}, textures[3] = {0, 0, 0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glActiveTexture(GL_TEXTURE0);
   p_glGenTextures(3, textures);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, textures[0]);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 4, 4, GL_TRUE);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
   p_glTextureView(textures[2], GL_TEXTURE_2D, textures[1], GL_RGBA8UI, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[2]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glGenFramebuffers(2, fbos);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D_MULTISAMPLE, textures[0], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "view follows msaa resolve: incomplete msaa framebuffer");
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "view follows msaa resolve: incomplete resolve framebuffer");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);

   static const uint8_t colors[3][3] = {
      {64, 128, 192},
      {192, 64, 128},
      {32, 224, 96},
   };
   for (unsigned turn = 0; turn < 3; ++turn) {
      const uint64_t before = gex_wgpu_view_conversions;
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
      p_glViewport(0, 0, 4, 4);
      p_glClearColor(colors[turn][0] / 255.0f, colors[turn][1] / 255.0f,
                     colors[turn][2] / 255.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[0]);
      p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbos[1]);
      p_glBlitFramebuffer(0, 0, 4, 4, 0, 0, 4, 4, GL_COLOR_BUFFER_BIT, GL_NEAREST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glViewport(0, 0, W, H);
      p_glUseProgram(shown);
      for (int i = 0; i < 4; ++i)
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, colors[turn][0], colors[turn][1], colors[turn][2]),
            "view after msaa resolve turn %u read %u,%u,%u, wanted %u,%u,%u",
            turn, px[0], px[1], px[2],
            colors[turn][0], colors[turn][1], colors[turn][2]);
      const unsigned copies = (unsigned)(gex_wgpu_view_conversions - before);
      CHECK(copies == 1,
            "view after msaa resolve turn %u: %u conversions, wanted 1",
            turn, copies);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "view follows msaa resolve: context failed");
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteFramebuffers(2, fbos);
   p_glDeleteTextures(3, textures);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
}

/* Direct MSAA depth resolves submit their own WebGPU pass rather than drawing
 * through the normal framebuffer path. OpenGL has no cross-class texture view
 * over a depth texture, so sample the resolved depth directly and verify the
 * driver marked the destination written and advanced its write serial once
 * per resolve (staying stable across repeated draws). */
static void
depth_resolve_updates_destination(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2D depth; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(depth,ivec2(1,1),0).r,0,0,1); }\n";
   const GLuint shown = link_program(vs, show, "sample resolved depth");
   GLuint vao = 0, fbos[2] = {0, 0}, textures[2] = {0, 0};
   const GLenum none = GL_NONE;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glActiveTexture(GL_TEXTURE0);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, textures[0]);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4,
                               GL_DEPTH_COMPONENT32F, 4, 4, GL_TRUE);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, 4, 4);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glGenFramebuffers(2, fbos);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_TEXTURE_2D_MULTISAMPLE, textures[0], 0);
   p_glDrawBuffers(1, &none);
   p_glReadBuffer(GL_NONE);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "msaa depth resolve: incomplete msaa framebuffer");
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_TEXTURE_2D, textures[1], 0);
   p_glDrawBuffers(1, &none);
   p_glReadBuffer(GL_NONE);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "msaa depth resolve: incomplete resolve framebuffer");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);

   static const double depths[3] = {0.25, 0.50, 0.75};
   static const uint8_t expected[3] = {64, 128, 191};
   for (unsigned turn = 0; turn < 3; ++turn) {
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
      p_glViewport(0, 0, 4, 4);
      p_glClearDepth(depths[turn]);
      p_glClear(GL_DEPTH_BUFFER_BIT);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[0]);
      p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbos[1]);
      p_glBlitFramebuffer(0, 0, 4, 4, 0, 0, 4, 4, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glViewport(0, 0, W, H);
      p_glUseProgram(shown);
      const uint64_t serial = wink_test_written_serial(textures[1]);
      for (int i = 0; i < 4; ++i)
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      const uint64_t settled = wink_test_written_serial(textures[1]);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, expected[turn], 0, 0),
            "msaa depth resolve turn %u read %u,%u,%u, wanted %u,0,0",
            turn, px[0], px[1], px[2], expected[turn]);
      CHECK(serial == (uint64_t)(turn + 1),
            "msaa depth resolve turn %u: write_serial %llu, wanted %u",
            turn, (unsigned long long)serial, turn + 1);
      CHECK(settled == serial,
            "msaa depth resolve turn %u: repeated draws changed write_serial %llu -> %llu",
            turn, (unsigned long long)serial, (unsigned long long)settled);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "msaa depth resolve: context failed");
   p_glClearDepth(1.0);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteFramebuffers(2, fbos);
   p_glDeleteTextures(2, textures);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
}

static void
check_compute_alpha(GLuint program, GLuint shown, int expected)
{
   p_glUseProgram(program);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glUseProgram(shown);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, expected, expected, 0),
         "compute swizzle: texelFetch and textureLod read %u and %u, wanted %d",
         px[0], px[1], expected);
}

static void
swizzled_compute(void)
{
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *cs = "#version 430 core\n"
      "layout(local_size_x=1) in; layout(rgba32f, binding=0) writeonly uniform image2D image;\n"
      "uniform sampler2D tex;\n"
      "void main() { imageStore(image, ivec2(0),\n"
      " vec4(texelFetch(tex,ivec2(0),0).a,textureLod(tex,vec2(0.5),0).a,0,1)); }\n";
   const char *show = "#version 430 core\n"
      "layout(binding=1) uniform sampler2D result; out vec4 color;\n"
      "void main() { color=texelFetch(result,ivec2(0),0); }\n";
   const GLuint program = view_compute_program(cs);
   const GLuint shown = link_program(vs, show, "compute swizzle");
   GLuint textures[4], vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(4, textures);
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, 1, 1);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glBindImageTexture(0, textures[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   const uint8_t texel[4] = {64, 32, 0, 200};
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   static const struct { GLenum swizzle; int alpha; } cases[] = {
      {GL_ALPHA, 200}, {GL_RED, 64}, {GL_GREEN, 32}, {GL_RED, 64}, {GL_ALPHA, 200},
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, cases[i].swizzle);
      check_compute_alpha(program, shown, cases[i].alpha);
   }
   /* RGB has no alpha. Its view must return one even when the backing
    * texture has a fourth channel for alignment. */
   const uint16_t rgb[4] = {0x3800, 0x3800, 0x3800, 0};
   p_glBindTexture(GL_TEXTURE_2D, textures[2]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB16, 1, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGB, GL_UNSIGNED_SHORT, rgb);
   p_glTextureView(textures[3], GL_TEXTURE_2D, textures[2], GL_RGB16F, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[3]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   check_compute_alpha(program, shown, 255);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "compute swizzle: context failed");
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glActiveTexture(GL_TEXTURE0);
   p_glDeleteTextures(4, textures);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(program);
   p_glDeleteProgram(shown);
   p_glDeleteVertexArrays(1, &vao);
}

static uint8_t
clamp_float_u8(float v)
{
   if (v <= 0.0f)
      return 0;
   if (v >= 1.0f)
      return 255;
   return (uint8_t)(v * 255.0f + 0.5f);
}

static void
check_sss_border_case(GLuint program, GLuint ssbo, GLuint sampler,
                      const char *label, uint32_t want_border)
{
   static const uint32_t sentinel[4] = {0xdeadbeefu, 0xdeadbeefu, 0xdeadbeefu, 0xdeadbeefu};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(sentinel), sentinel);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glBindSampler(0, sampler);
   p_glUseProgram(program);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   uint32_t got[4] = {0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
   CHECK(got[0] == 42u && got[1] == want_border &&
         got[2] == want_border && got[3] == 0x12345678u,
         "integer clamp-to-border %s: read %u,%u,%u,0x%x want 42,%u,%u,0x12345678",
         label, got[0], got[1], got[2], got[3], want_border, want_border);
}

static void
sss_zero_border_compute(void)
{
   const char *cs = "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(binding = 0) uniform usampler2D object_id_tx;\n"
      "layout(std430, binding = 0) writeonly buffer Out { uint vals[4]; };\n"
      "void main() {\n"
      "  vals[0] = texture(object_id_tx, vec2(0.5, 0.5)).r;\n"
      "  vals[1] = texture(object_id_tx, vec2(-0.5, 0.5)).r;\n"
      "  vals[2] = texture(object_id_tx, vec2(1.5, 0.5)).r;\n"
      "  vals[3] = 0x12345678u;\n"
      "}\n";
   const GLuint program = view_compute_program(cs);
   GLuint tex = 0, ssbo = 0, samplers[3] = {0};
   p_glGenTextures(1, &tex);
   p_glGenBuffers(1, &ssbo);
   p_glGenSamplers(3, samplers);

   uint16_t ids[16];
   for (unsigned i = 0; i < 16; ++i)
      ids[i] = 42u;
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R16UI, 4, 4);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ids);

   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, 16, NULL, GL_DYNAMIC_COPY);

   for (unsigned i = 0; i < 3; ++i) {
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_R, GL_CLAMP_TO_BORDER);
   }
   static const GLuint zero_border[4] = {0u, 0u, 0u, 0u};
   static const GLuint nonzero_border[4] = {77u, 0u, 0u, 0u};
   p_glSamplerParameterIuiv(samplers[1], GL_TEXTURE_BORDER_COLOR, zero_border);
   p_glSamplerParameterIuiv(samplers[2], GL_TEXTURE_BORDER_COLOR, nonzero_border);

   /* Default GL border color {0,0,0,0} leaves pipe_sampler_state::border_color_is_integer == 0
    * in Mesa st_atom_sampler.c; explicit {0,0,0,0} does the same. */
   check_sss_border_case(program, ssbo, samplers[0], "default-zero", 0u);
   check_sss_border_case(program, ssbo, samplers[1], "explicit-zero", 0u);
   check_sss_border_case(program, ssbo, samplers[2], "nonzero-77", 77u);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "sss zero border compute: context failed");
   p_glBindSampler(0, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glUseProgram(0);
   p_glDeleteSamplers(3, samplers);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteTextures(1, &tex);
   p_glDeleteProgram(program);
}

static void
fill_rgba8_mip(int level, int size, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
   uint8_t pixels[8 * 8 * 4];
   const unsigned count = (unsigned)(size * size);
   for (unsigned i = 0; i < count; ++i) {
      pixels[4 * i + 0] = r;
      pixels[4 * i + 1] = g;
      pixels[4 * i + 2] = b;
      pixels[4 * i + 3] = a;
   }
   p_glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

static void
check_null_view_compute_case(GLuint program, GLint read_opt_loc, GLuint ssbo,
                             GLuint unit1_tex, GLuint unit1_sampler, int read_opt,
                             const char *label, const uint8_t want[3])
{
   static const float sentinel[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(sentinel), sentinel);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, unit1_tex);
   p_glBindSampler(1, unit1_sampler);
   p_glActiveTexture(GL_TEXTURE0);
   p_glUseProgram(program);
   p_glUniform1i(read_opt_loc, read_opt);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   float got[4] = {0};
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
   uint8_t px[4] = {
      clamp_float_u8(got[0]),
      clamp_float_u8(got[1]),
      clamp_float_u8(got[2]),
      255,
   };
   CHECK(got[3] > 0.5f && near(px, want[0], want[1], want[2]),
         "null-view compute %s: read %.2f,%.2f,%.2f,%.2f (%u,%u,%u) want %u,%u,%u",
         label, got[0], got[1], got[2], got[3], px[0], px[1], px[2],
         want[0], want[1], want[2]);
}

static void
check_null_view_draw_case(GLuint program, GLint read_opt_loc, GLuint unit1_tex,
                          GLuint unit1_sampler, int read_opt,
                          const char *label, const uint8_t want[3])
{
   p_glViewport(0, 0, W, H);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, unit1_tex);
   p_glBindSampler(1, unit1_sampler);
   p_glActiveTexture(GL_TEXTURE0);
   p_glUseProgram(program);
   p_glUniform1i(read_opt_loc, read_opt);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4] = {0};
   read_center(px, W, H);
   CHECK(near(px, want[0], want[1], want[2]),
         "null-view draw %s: read %u,%u,%u want %u,%u,%u",
         label, px[0], px[1], px[2], want[0], want[1], want[2]);
}

static void
null_view_sampler_lowering(void)
{
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
   const char *cs = "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(binding = 0) uniform sampler2D swizzled_tx;\n"
      "layout(binding = 1) uniform sampler2D opt_tx;\n"
      "uniform int read_opt;\n"
      "layout(std430, binding = 0) writeonly buffer Out { vec4 out_val; };\n"
      "void main() {\n"
      "  vec4 a = textureLod(swizzled_tx, vec2(0.5), 0.0);\n"
      "  vec4 b = read_opt != 0 ? textureLod(opt_tx, vec2(0.5), 0.0) : vec4(0.0);\n"
      "  out_val = read_opt != 0 ? b : a;\n"
      "}\n";
   const char *fs = "#version 430 core\n"
      "layout(binding = 0) uniform sampler2D swizzled_tx;\n"
      "layout(binding = 1) uniform sampler2D opt_tx;\n"
      "uniform int read_opt;\n"
      "out vec4 color;\n"
      "void main() {\n"
      "  vec4 a = textureLod(swizzled_tx, vec2(0.5), 0.0);\n"
      "  vec4 b = read_opt != 0 ? textureLod(opt_tx, vec2(0.5), 0.0) : vec4(0.0);\n"
      "  color = vec4((read_opt != 0 ? b : a).rgb, 1.0);\n"
      "}\n";

   const GLuint cs_prog = view_compute_program(cs);
   const GLuint fs_prog = link_program(vs, fs, "null-view lod-bias fs");
   const GLint cs_opt_loc = p_glGetUniformLocation(cs_prog, "read_opt");
   const GLint fs_opt_loc = p_glGetUniformLocation(fs_prog, "read_opt");
   GLuint vao = 0, ssbo = 0, textures[4] = {0}, samplers[3] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &ssbo);
   p_glGenTextures(4, textures);
   p_glGenSamplers(3, samplers);

   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, 16, NULL, GL_DYNAMIC_COPY);

   /* Unit 0: swizzled RGBA8 texture forcing gex_wgpu_lower_texture_variant. */
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2, 2);
   fill_rgba8_mip(0, 2, 64, 192, 32, 255);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_GREEN);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED);

   /* textures[1] -> textures[2]: cross-class compressed view refused by
    * gex_wgpu_create_sampler_view, producing views[1] == NULL with GL_NO_ERROR. */
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, textures[1]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RED_RGTC1, 4, 4);
   p_glTextureView(textures[2], GL_TEXTURE_2D, textures[1],
                   GL_COMPRESSED_SIGNED_RED_RGTC1, 0, 1, 0, 1);

   /* textures[3]: real 4-mip RGBA8 texture with distinct mip colors. */
   p_glBindTexture(GL_TEXTURE_2D, textures[3]);
   p_glTexStorage2D(GL_TEXTURE_2D, 4, GL_RGBA8, 8, 8);
   fill_rgba8_mip(0, 8, 255, 0, 0, 255);
   fill_rgba8_mip(1, 4, 0, 255, 0, 255);
   fill_rgba8_mip(2, 2, 0, 0, 255, 255);
   fill_rgba8_mip(3, 1, 255, 255, 0, 255);

   /* samplers[0]: LOD bias +2.0 (selects mip 2 from textureLod(..., 0.0)). */
   p_glSamplerParameteri(samplers[0], GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glSamplerParameteri(samplers[0], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glSamplerParameterf(samplers[0], GL_TEXTURE_LOD_BIAS, 2.0f);

   /* samplers[1]: LOD bias 0.0 (selects mip 0). */
   p_glSamplerParameteri(samplers[1], GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glSamplerParameteri(samplers[1], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glSamplerParameterf(samplers[1], GL_TEXTURE_LOD_BIAS, 0.0f);

   /* samplers[2]: refused by gex_wgpu_create_sampler_state (a border color that
    * is not finite), producing samplers[1] == NULL. */
   static const float infinite[4] = {INFINITY, 0, 0, 0};
   p_glSamplerParameteri(samplers[2], GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glSamplerParameteri(samplers[2], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glSamplerParameterfv(samplers[2], GL_TEXTURE_BORDER_COLOR, infinite);
   p_glSamplerParameteri(samplers[2], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
   p_glSamplerParameteri(samplers[2], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);

   static const uint8_t swizzled_want[3] = {192, 64, 32};
   static const uint8_t mip0_want[3] = {255, 0, 0};
   static const uint8_t mip2_want[3] = {0, 0, 255};

   check_null_view_compute_case(cs_prog, cs_opt_loc, ssbo, textures[2], samplers[0], 0,
                                "refused-view-with-bias-sampler", swizzled_want);
   check_null_view_compute_case(cs_prog, cs_opt_loc, ssbo, textures[3], samplers[0], 1,
                                "real-view-preserves-lod-bias-2", mip2_want);
   check_null_view_compute_case(cs_prog, cs_opt_loc, ssbo, textures[3], samplers[2], 1,
                                "refused-sampler-no-stale-bias", mip0_want);
   check_null_view_compute_case(cs_prog, cs_opt_loc, ssbo, textures[3], samplers[1], 1,
                                "real-view-lod-bias-0", mip0_want);

   check_null_view_draw_case(fs_prog, fs_opt_loc, textures[2], samplers[0], 0,
                             "refused-view-with-bias-sampler", swizzled_want);
   check_null_view_draw_case(fs_prog, fs_opt_loc, textures[3], samplers[0], 1,
                             "real-view-preserves-lod-bias-2", mip2_want);
   check_null_view_draw_case(fs_prog, fs_opt_loc, textures[3], samplers[2], 1,
                             "refused-sampler-no-stale-bias", mip0_want);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "null view sampler lowering: context failed");
   p_glBindSampler(1, 0);
   p_glActiveTexture(GL_TEXTURE1);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteSamplers(3, samplers);
   p_glDeleteTextures(4, textures);
   p_glDeleteBuffers(1, &ssbo);
   p_glDeleteProgram(cs_prog);
   p_glDeleteProgram(fs_prog);
   p_glDeleteVertexArrays(1, &vao);
}

static void
check_capture_lod_bias_step(GLuint xfb_prog, GLuint xfb_buf, GLuint sampler,
                            const char *label, const uint8_t want[3])
{
   static const float sentinel[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
   p_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, xfb_buf);
   p_glBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(sentinel), sentinel);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, xfb_buf);
   p_glBindSampler(0, sampler);
   p_glUseProgram(xfb_prog);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glBeginTransformFeedback(GL_POINTS);
   p_glDrawArrays(GL_POINTS, 0, 1);
   p_glEndTransformFeedback();
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   float got[4] = {0};
   p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
   uint8_t px[4] = {
      clamp_float_u8(got[0]),
      clamp_float_u8(got[1]),
      clamp_float_u8(got[2]),
      255,
   };
   CHECK(got[3] > 0.5f && near(px, want[0], want[1], want[2]),
         "capture lod-bias %s: read %.2f,%.2f,%.2f,%.2f (%u,%u,%u) want %u,%u,%u",
         label, got[0], got[1], got[2], got[3], px[0], px[1], px[2],
         want[0], want[1], want[2]);
}

static void
check_varying_lod_bias_step(GLuint gs_prog, GLuint sampler,
                            const char *label, const uint8_t want[3])
{
   p_glViewport(0, 0, W, H);
   p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glBindSampler(0, sampler);
   p_glUseProgram(gs_prog);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4] = {0};
   read_center(px, W, H);
   CHECK(near(px, want[0], want[1], want[2]),
         "varying lod-bias %s: read %u,%u,%u want %u,%u,%u",
         label, px[0], px[1], px[2], want[0], want[1], want[2]);
}

/* Capture (XFB) and varying (GS) vertex-stage variants must not reuse a
 * +2.0-biased specialized module after switching back to a 0.0-bias sampler
 * with no other texture slot forcing specialization (+2 -> 0 -> +2). */
static void
capture_and_varying_lod_bias_cache(void)
{
   const char *xfb_vs = "#version 430 core\n"
      "layout(binding = 0) uniform sampler2D tex;\n"
      "out vec4 captured_color;\n"
      "void main() {\n"
      "  captured_color = textureLod(tex, vec2(0.5), 0.0);\n"
      "  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n"
      "}\n";
   const char *gs_vs = "#version 430 core\n"
      "layout(binding = 0) uniform sampler2D tex;\n"
      "out vec4 v_color;\n"
      "void main() {\n"
      "  v_color = textureLod(tex, vec2(0.5), 0.0);\n"
      "  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   const char *gs_src = "#version 430 core\n"
      "layout(triangles) in;\n"
      "layout(triangle_strip, max_vertices = 3) out;\n"
      "in vec4 v_color[];\n"
      "out vec4 g_color;\n"
      "void main() {\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    g_color = v_color[i];\n"
      "    gl_Position = gl_in[i].gl_Position;\n"
      "    EmitVertex();\n"
      "  }\n"
      "  EndPrimitive();\n"
      "}\n";
   const char *gs_fs = "#version 430 core\n"
      "in vec4 g_color;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(g_color.rgb, 1.0); }\n";

   const GLuint xfb_prog = p_glCreateProgram();
   const GLuint xfb_sh = compile(GL_VERTEX_SHADER, xfb_vs);
   const char *varying_name = "captured_color";
   p_glAttachShader(xfb_prog, xfb_sh);
   p_glTransformFeedbackVaryings(xfb_prog, 1, &varying_name, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(xfb_prog);
   p_glDeleteShader(xfb_sh);
   GLint xfb_ok = 0;
   p_glGetProgramiv(xfb_prog, GL_LINK_STATUS, &xfb_ok);
   CHECK(xfb_ok, "capture lod-bias cache: XFB program link failed");

   const GLuint gs_prog = link_gs_program(gs_vs, gs_src, gs_fs, "varying lod-bias cache");

   GLuint vao = 0, tex = 0, xfb_buf = 0, samplers[2] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &tex);
   p_glGenBuffers(1, &xfb_buf);
   p_glGenSamplers(2, samplers);

   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexStorage2D(GL_TEXTURE_2D, 4, GL_RGBA8, 8, 8);
   fill_rgba8_mip(0, 8, 255, 0, 0, 255);
   fill_rgba8_mip(1, 4, 0, 255, 0, 255);
   fill_rgba8_mip(2, 2, 0, 0, 255, 255);
   fill_rgba8_mip(3, 1, 255, 255, 0, 255);

   p_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, xfb_buf);
   p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 16, NULL, GL_DYNAMIC_COPY);

   /* samplers[0]: +2.0 bias -> mip 2; samplers[1]: 0.0 bias (default repeat) -> mip 0. */
   for (unsigned i = 0; i < 2; ++i) {
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_REPEAT);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_REPEAT);
      p_glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_R, GL_REPEAT);
   }
   p_glSamplerParameterf(samplers[0], GL_TEXTURE_LOD_BIAS, 2.0f);
   p_glSamplerParameterf(samplers[1], GL_TEXTURE_LOD_BIAS, 0.0f);

   static const uint8_t mip0_want[3] = {255, 0, 0};
   static const uint8_t mip2_want[3] = {0, 0, 255};

   check_capture_lod_bias_step(xfb_prog, xfb_buf, samplers[0], "step1-bias-2", mip2_want);
   check_capture_lod_bias_step(xfb_prog, xfb_buf, samplers[1], "step2-bias-0", mip0_want);
   check_capture_lod_bias_step(xfb_prog, xfb_buf, samplers[0], "step3-bias-2", mip2_want);

   check_varying_lod_bias_step(gs_prog, samplers[0], "step1-bias-2", mip2_want);
   check_varying_lod_bias_step(gs_prog, samplers[1], "step2-bias-0", mip0_want);
   check_varying_lod_bias_step(gs_prog, samplers[0], "step3-bias-2", mip2_want);

   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "capture/varying lod-bias cache: context failed");
   p_glBindSampler(0, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteSamplers(2, samplers);
   p_glDeleteBuffers(1, &xfb_buf);
   p_glDeleteTextures(1, &tex);
   p_glDeleteProgram(xfb_prog);
   p_glDeleteProgram(gs_prog);
   p_glDeleteVertexArrays(1, &vao);
}

static void
compute_sampler_state_lowering(void)
{
   sss_zero_border_compute();
   null_view_sampler_lowering();
   capture_and_varying_lod_bias_cache();
}

/* A buffer one context mapped persistently and a sharing context deleted. The
 * next flush of the first must not touch it. */
#define SHARED_MAP_BYTES 4096
#define SHARED_MAP_BLOCKS 512

static wink_context *
shared_context_flags(wink_context *original, unsigned flags, const char *label)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   ca.flags = flags;
   ca.share = original;
   int status = 0;
   wink_context *other = wink_context_create(&ca, &status);
   CHECK(other, "%s: context: %s", label, wink_status_string(status));
   return other;
}

static wink_context *
shared_context(wink_context *original, const char *label)
{
   return shared_context_flags(original, 0, label);
}

static void
shared_persistent_map(wink_context *original, wink_surface *surface)
{
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glBufferStorage(GL_COPY_READ_BUFFER, SHARED_MAP_BYTES, NULL,
                     GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT);
   CHECK(p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES,
                            GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT),
         "shared persistent map");
   p_glBindBuffer(GL_COPY_READ_BUFFER, 0);
   p_glFinish();

   wink_context *other = shared_context(original, "shared persistent map");
   if (!other)
      return;
   wink_make_current(other, surface, surface);
   p_glDeleteBuffers(1, &buffer);
   p_glFinish();
   /* Mesa holds the buffer for the context that made it, and lets go of it at
    * that context's next delete. */
   wink_make_current(original, surface, surface);
   buffer = 0;
   p_glDeleteBuffers(1, &buffer);
   /* Whatever that freed is handed out again here, full of ones. */
   void *blocks[SHARED_MAP_BLOCKS];
   for (int i = 0; i < SHARED_MAP_BLOCKS; ++i) {
      const size_t size = 16 * (size_t)(i + 1);
      blocks[i] = malloc(size);
      if (blocks[i])
         memset(blocks[i], 0xff, size);
   }
   p_glClearColor(0, 1, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 0, 255, 0), "shared persistent map: read %u,%u,%u", px[0], px[1], px[2]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "shared persistent map: context failed");
   for (int i = 0; i < SHARED_MAP_BLOCKS; ++i)
      free(blocks[i]);
   wink_context_destroy(other);
}

/* How the other context writes layer 0. The store goes through an image that is
 * packed into a buffer, in a draw to a target of its own that needs a scratch.
 * The shader has to read it too: one that is only written is a texture. */
enum other_write { OTHER_DRAW, OTHER_COPY, OTHER_STORE, OTHER_WRITES };

/* What a turn of view_follows_other_context makes in the other context. */
struct other_writer {
   GLuint vao, fbo, source, target, image;
};

static void
other_context_writes(struct other_writer *w, enum other_write how, GLuint program,
                     GLuint array, float value, const char *label)
{
   float texels[16];
   for (unsigned i = 0; i < 16; ++i)
      texels[i] = value;
   *w = (struct other_writer){0};
   p_glGenTextures(1, &w->source);
   p_glBindTexture(GL_TEXTURE_2D, w->source);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 4, 4);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RED, GL_FLOAT, texels);
   if (how == OTHER_STORE) {
      p_glGenTextures(1, &w->target);
      p_glTextureView(w->target, GL_TEXTURE_2D, w->source, GL_R32UI, 0, 1, 0, 1);
      p_glGenTextures(1, &w->image);
      p_glTextureView(w->image, GL_TEXTURE_2D_ARRAY, array, GL_RG16, 0, 1, 0, 2);
      p_glBindImageTexture(0, w->image, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RG16);
   }
   /* So that only the write is pending. */
   p_glFinish();
   p_glGenVertexArrays(1, &w->vao);
   p_glBindVertexArray(w->vao);
   p_glGenFramebuffers(1, &w->fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, w->fbo);
   if (how == OTHER_STORE)
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, w->target, 0);
   else
      p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0, 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "%s: framebuffer incomplete", label);
   p_glViewport(0, 0, 4, 4);
   p_glUseProgram(program);
   p_glUniform4f(p_glGetUniformLocation(program, "value"), value, 0, 0, 0);
   if (how == OTHER_COPY) {
      p_glCopyImageSubData(w->source, GL_TEXTURE_2D, 0, 0, 0, 0, array,
                           GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 4, 4, 1);
      return;
   }
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   if (how == OTHER_STORE)
      p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
}

static void
other_context_finishes(struct other_writer *w, enum other_write how, const char *label)
{
   p_glFinish();
   CHECK(p_glGetError() == GL_NO_ERROR, "%s: writer failed", label);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &w->fbo);
   p_glDeleteVertexArrays(1, &w->vao);
   if (how == OTHER_STORE) {
      p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
      p_glDeleteTextures(1, &w->image);
      p_glDeleteTextures(1, &w->target);
   }
   p_glDeleteTextures(1, &w->source);
}

/* Read layer 1 while the other context has a write to layer 0 pending.
 * This converts both layers but never samples the one being written until
 * its writer finishes. The next sample must see what was submitted. */
static void
view_follows_other_context(wink_context *original, wink_surface *surface, enum other_write how)
{
   static const char *const labels[OTHER_WRITES] = {
      "view follows another context", "view follows another context's copy",
      "view follows another context's store",
   };
   const char *label = labels[how];
   wink_context *other = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, label);
   if (!other)
      return;
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *write = "#version 150 core\n"
      "uniform vec4 value; out vec4 color; void main() { color=value; }\n";
   const char *store = "#version 430 core\n"
      "layout(rg16,binding=0) uniform image2D stored;\n"
      "uniform vec4 value; out uvec4 color;\n"
      "void main() { color=uvec4(imageLoad(stored,ivec2(0)).x)+1u;\n"
      "imageStore(stored,ivec2(1),vec4(unpackUnorm2x16(floatBitsToUint(value.x)),0,1)); }\n";
   const char *show = "#version 150 core\n"
      "uniform sampler2DArray tex; uniform int layer; out vec4 color;\n"
      "void main() { color=vec4(texelFetch(tex,ivec3(1,1,layer),0).ba,0,1); }\n";
   GLuint vao, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   const GLuint shown = link_program(vs, show, label);
   const GLuint writer = link_program(vs, how == OTHER_STORE ? store : write, label);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, 4, 4, 2);
   const float initial = 1.0f;
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 1, 1, 1, 1, 1, 1, GL_RED, GL_FLOAT, &initial);
   p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], GL_RGBA8, 0, 1, 0, 2);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[1]);
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glUseProgram(shown);
   const GLint layer = p_glGetUniformLocation(shown, "layer");
   p_glViewport(0, 0, W, H);
   p_glFinish();
   for (int turn = 0; turn < 4; ++turn) {
      struct other_writer w;
      wink_make_current(other, surface, surface);
      /* 0x3f800000 or 0x40000000. */
      other_context_writes(&w, how, writer, textures[0], turn & 1 ? 2 : 1, label);
      wink_make_current(original, surface, surface);
      p_glUniform1i(layer, 1);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, 128, 63, 0), "%s: untouched layer reads %u,%u", label, px[0], px[1]);

      wink_make_current(other, surface, surface);
      other_context_finishes(&w, how, label);
      wink_make_current(original, surface, surface);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[1]);
      p_glUniform1i(layer, 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      read_center(px, W, H);
      CHECK(near(px, turn & 1 ? 0 : 128, turn & 1 ? 64 : 63, 0),
            "%s: turn %d reads %u,%u", label, turn, px[0], px[1]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", label);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(2, textures);
   p_glDeleteProgram(shown);
   p_glDeleteProgram(writer);
   wink_context_destroy(other);
}

/* One context's mapping, written while another context's calls can be the ones
 * that mapped, unmapped or draw from the buffer. */
#define SHARED_MAP_WRITES 4

struct shared_map_case {
   const char *label;
   bool maps_first;      /* the original context maps the buffer */
   bool other_maps;      /* the other unmaps that, if made, and maps it */
   bool destroys_other;  /* the other is gone before the writes */
   bool other_draws;     /* the other context draws, not the original */
};

static void
shared_map_writes(wink_context *original, wink_surface *surface,
                  const struct shared_map_case *c)
{
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   GLuint buffer, vao;
   float *mapped = NULL;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_UNIFORM_BUFFER, buffer);
   p_glBufferStorage(GL_UNIFORM_BUFFER, SHARED_MAP_BYTES, NULL, flags);
   GLuint prog = link_program(
      "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n",
      "#version 150 core\n"
      "layout(std140) uniform Block { vec4 value; };\n"
      "out vec4 color; void main() { color=value; }\n", c->label);
   if (c->maps_first)
      mapped = p_glMapBufferRange(GL_UNIFORM_BUFFER, 0, SHARED_MAP_BYTES, flags);
   p_glFinish();
   wink_context *other = shared_context(original, c->label);
   if (!other)
      return;
   wink_make_current(other, surface, surface);
   p_glBindBuffer(GL_UNIFORM_BUFFER, buffer);
   if (c->other_maps) {
      if (c->maps_first)
         p_glUnmapBuffer(GL_UNIFORM_BUFFER);
      mapped = p_glMapBufferRange(GL_UNIFORM_BUFFER, 0, SHARED_MAP_BYTES, flags);
   }
   CHECK(mapped, "%s: map", c->label);
   p_glFinish();
   if (!c->other_draws)
      wink_make_current(original, surface, surface);
   if (c->destroys_other)
      wink_context_destroy(other);
   p_glViewport(0, 0, W, H);
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffer);
   p_glUseProgram(prog);
   int wrong = 0;
   for (int i = 0; mapped && i < SHARED_MAP_WRITES; ++i) {
      uint8_t px[4];
      /* The last write is already with the device: only a new scan finds this. */
      p_glFinish();
      mapped[0] = (40 + 50 * i) / 255.0f;
      mapped[1] = 1;
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      read_center(px, W, H);
      wrong += !near(px, 40 + 50 * i, 255, 0);
   }
   CHECK(wrong == 0, "%s: %d of %d writes were not drawn", c->label, wrong, SHARED_MAP_WRITES);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", c->label);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glBindBufferBase(GL_UNIFORM_BUFFER, 0, 0);
   wink_make_current(original, surface, surface);
   p_glBindBuffer(GL_UNIFORM_BUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteBuffers(1, &buffer);
   if (!c->destroys_other)
      wink_context_destroy(other);
}

/* The other direction: a shader's writes reach a mapping another context made
 * again, at the flush of the context that dispatched. */
static void
shared_map_reads(wink_context *original, wink_surface *surface)
{
   const char *label = "shared map read";
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glBufferStorage(GL_COPY_READ_BUFFER, SHARED_MAP_BYTES, NULL, flags);
   CHECK(p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags), "%s: map", label);
   p_glFinish();
   wink_context *other = shared_context(original, label);
   if (!other)
      return;
   wink_make_current(other, surface, surface);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   const volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: second map", label);
   p_glFinish();
   wink_make_current(original, surface, surface);
   GLuint shader = compile(GL_COMPUTE_SHADER,
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "void main() { values[0] += 17u; }\n");
   GLuint prog = p_glCreateProgram();
   p_glAttachShader(prog, shader);
   p_glLinkProgram(prog);
   p_glUseProgram(prog);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   for (unsigned i = 1; mapped && i <= 2; ++i) {
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
      p_glFinish();
      CHECK(mapped[0] == 17 * i, "%s: dispatch %u left %u", label, i, mapped[0]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", label);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteShader(shader);
   p_glDeleteBuffers(1, &buffer);
   wink_context_destroy(other);
}

/* What a persistent mapping holds when a shader writes the same buffer. The
 * buffer's first words: */
enum { MAP_SHADER_WORD, MAP_APP_WORD, MAP_NEXT_SHADER_WORD, MAP_LAST_WORD, MAP_WORDS };
#define MAP_APP_VALUE 0xabcdu

/* Persistent mappings the driver has read back, all it has read back of any
 * buffer, and its submits (gex_wgpu_screen.c). */
extern uint64_t gex_wgpu_persist_readbacks;
extern uint64_t gex_wgpu_readbacks;
extern uint64_t gex_wgpu_queue_submits;

/* Adds 17 to the shader's words. */
static GLuint
map_writer_program(void)
{
   GLuint shader = compile(GL_COMPUTE_SHADER,
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "void main() { values[0] += 17u; values[2] += 17u; }\n");
   GLuint prog = p_glCreateProgram();
   p_glAttachShader(prog, shader);
   p_glLinkProgram(prog);
   p_glDeleteShader(shader);
   return prog;
}

static void
map_write_by_shader(GLuint prog, GLuint buffer)
{
   p_glUseProgram(prog);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   p_glDispatchCompute(1, 1, 1);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(0);
}

static GLuint
map_storage(GLsizeiptr size, GLbitfield flags)
{
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glBufferStorage(GL_COPY_READ_BUFFER, size, NULL, flags);
   return buffer;
}

static void
map_check_words(const char *label, uint32_t shader, uint32_t app, uint32_t last)
{
   uint32_t words[MAP_WORDS] = {0};
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(words), words);
   CHECK(words[MAP_SHADER_WORD] == shader && words[MAP_NEXT_SHADER_WORD] == shader &&
         words[MAP_APP_WORD] == app && words[MAP_LAST_WORD] == last,
         "%s: the buffer holds %u,%u,%u,%u", label, words[0], words[1], words[2], words[3]);
}

/* A write the application has not flushed yet stays in an explicitly flushed
 * mapping when any context brings it up to date, and arrives when flushed. */
static void
map_keeps_unflushed(wink_context *original, wink_surface *surface, GLuint prog, bool by_other)
{
   const char *label = by_other ? "unflushed map write, another context's barrier"
                                : "unflushed map write, own barrier";
   const GLbitfield storage = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, storage);
   map_write_by_shader(prog, buffer);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES,
                         storage | GL_MAP_FLUSH_EXPLICIT_BIT);
   CHECK(mapped, "%s: map", label);
   wink_context *other = by_other ? shared_context(original, label) : NULL;
   if (!mapped || (by_other && !other))
      return;
   map_write_by_shader(prog, buffer);
   mapped[MAP_APP_WORD] = MAP_APP_VALUE;
   if (other)
      wink_make_current(other, surface, surface);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   if (other)
      wink_make_current(original, surface, surface);
   CHECK(mapped[MAP_APP_WORD] == MAP_APP_VALUE, "%s: left %u", label, mapped[MAP_APP_WORD]);
   CHECK(mapped[MAP_SHADER_WORD] == 34, "%s: the shader's word is %u", label,
         mapped[MAP_SHADER_WORD]);
   p_glFlushMappedBufferRange(GL_COPY_READ_BUFFER, MAP_APP_WORD * 4, 4);
   map_check_words(label, 34, MAP_APP_VALUE, 0);
   /* Flushed, it is the GPU's to change again. */
   uint32_t zero = 0;
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, map_storage(SHARED_MAP_BYTES, GL_DYNAMIC_STORAGE_BIT));
   p_glBufferSubData(GL_COPY_WRITE_BUFFER, 0, 4, &zero);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glCopyBufferSubData(GL_COPY_WRITE_BUFFER, GL_COPY_READ_BUFFER, 0, MAP_APP_WORD * 4, 4);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   CHECK(mapped[MAP_APP_WORD] == 0, "%s: after a copy over it, %u", label, mapped[MAP_APP_WORD]);
   GLint scratch = 0;
   p_glGetIntegerv(GL_COPY_WRITE_BUFFER, &scratch);
   p_glDeleteBuffers(1, (const GLuint *)&scratch);
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   p_glDeleteBuffers(1, &buffer);
   if (other)
      wink_context_destroy(other);
}

/* A flush reads a mapping back only if the GPU may have written it since the
 * last one did, whichever context flushes. */
static void
map_reads_back_once(wink_context *original, wink_surface *surface, GLuint prog, bool writable)
{
   const char *label = writable ? "idle read and write map" : "idle read map";
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT |
                            (writable ? GL_MAP_WRITE_BIT : 0);
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags);
   const volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map", label);
   map_write_by_shader(prog, buffer);
   p_glFinish();
   wink_context *other = shared_context(original, label);
   if (!mapped || !other)
      return;
   wink_make_current(other, surface, surface);
   p_glFinish();
   uint64_t before = gex_wgpu_persist_readbacks;
   for (int i = 0; i < 8; ++i) {
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glFlush();
      p_glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
   }
   CHECK(gex_wgpu_persist_readbacks == before, "%s: read back %u times", label,
         (unsigned)(gex_wgpu_persist_readbacks - before));
   CHECK(mapped[MAP_SHADER_WORD] == 17, "%s: holds %u", label, mapped[MAP_SHADER_WORD]);
   map_write_by_shader(prog, buffer);
   p_glFlush();
   CHECK(gex_wgpu_persist_readbacks == before + 1, "%s: read back %u times after a dispatch",
         label, (unsigned)(gex_wgpu_persist_readbacks - before));
   CHECK(mapped[MAP_SHADER_WORD] == 34, "%s: holds %u after a dispatch", label,
         mapped[MAP_SHADER_WORD]);
   wink_make_current(original, surface, surface);
   p_glDeleteBuffers(1, &buffer);
   wink_context_destroy(other);
}

/* What the application writes goes to the buffer, and nothing around it: the
 * shader's words lie between, and the mapping never saw them. */
static void
map_sends_only_writes(GLuint prog, bool unmaps)
{
   const char *label = unmaps ? "unmap after a shader's writes" : "map writes around a shader's";
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map", label);
   if (!mapped)
      return;
   map_write_by_shader(prog, buffer);
   p_glFinish();
   mapped[MAP_APP_WORD] = MAP_APP_VALUE;
   mapped[MAP_LAST_WORD] = MAP_APP_VALUE;
   if (unmaps)
      p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   map_check_words(label, 17, MAP_APP_VALUE, MAP_APP_VALUE);
   p_glDeleteBuffers(1, &buffer);
}

/* A buffer a shader wrote, mapped to write some of it. */
static void
map_made_after_shader(GLuint prog)
{
   const char *label = "map made after a shader's writes";
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags);
   map_write_by_shader(prog, buffer);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map", label);
   if (!mapped)
      return;
   mapped[MAP_APP_WORD] = MAP_APP_VALUE;
   map_check_words(label, 17, MAP_APP_VALUE, 0);
   p_glDeleteBuffers(1, &buffer);
}

/* A mapping that puts a word back to what it held before a shader changed it:
 * a counter reset between frames. The write has to arrive although nothing
 * about it looks new. */
static void
map_resets(GLuint prog, GLbitfield flags, bool changes_neighbours)
{
   const char *label = changes_neighbours ? "map reset between changed words" : "map reset";
   const GLbitfield storage = flags & ~GL_MAP_FLUSH_EXPLICIT_BIT;
   const bool coherent = flags & GL_MAP_COHERENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, storage);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map 0x%x", label, flags);
   for (uint32_t frame = 1; mapped && frame <= 4; ++frame) {
      const uint32_t app = changes_neighbours ? frame : 0;
      const uint32_t words[MAP_WORDS] = {0, app, 0, app};
      for (unsigned i = 0; i < MAP_WORDS; ++i)
         mapped[i] = words[i];
      if (!coherent)
         p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
      map_write_by_shader(prog, buffer);
      if (!coherent)
         p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
      p_glFinish();
      map_check_words(label, 17, app, app);
   }
   /* And the same at the unmap, and by a mapping made after the shader ran. */
   for (unsigned i = 0; mapped && i < MAP_WORDS; ++i)
      mapped[i] = 0;
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   map_check_words(label, 0, 0, 0);
   map_write_by_shader(prog, buffer);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   for (unsigned i = 0; mapped && i < MAP_WORDS; ++i)
      mapped[i] = 0;
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   map_write_by_shader(prog, buffer);
   map_check_words(label, 17, 0, 0);
   p_glDeleteBuffers(1, &buffer);
}

/* The same through a mapping the application flushes itself. It writes before
 * it has asked to see what the shader did, and asks before it flushes. */
static void
map_resets_flushed(GLuint prog, bool waits_on_fence)
{
   const char *label = waits_on_fence ? "flushed map reset after a fence" : "flushed map reset";
   const GLbitfield storage = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, storage);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES,
                         storage | GL_MAP_FLUSH_EXPLICIT_BIT);
   CHECK(mapped, "%s: map", label);
   for (unsigned frame = 0; mapped && frame < 3; ++frame) {
      for (unsigned i = 0; i < MAP_WORDS; ++i)
         mapped[i] = 0;
      p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
      p_glFlushMappedBufferRange(GL_COPY_READ_BUFFER, 0, MAP_WORDS * 4);
      map_check_words(label, 0, 0, 0);
      map_write_by_shader(prog, buffer);
      if (waits_on_fence) {
         GLsync sync = p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
         p_glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 10000000000ull);
         p_glDeleteSync(sync);
      } else {
         p_glFinish();
      }
   }
   p_glDeleteBuffers(1, &buffer);
}

/* Transform feedback of an indexed draw, whose indices the driver reads to
 * assemble it. A shader wrote them, and then the application may have. */
static void
map_of_captured_indices(void)
{
   const char *number = "#version 150 core\n"
      "flat out uint number;\n"
      "void main() { number=uint(gl_VertexID); gl_Position=vec4(0,0,0,1); }\n";
   const char *varying = "number", *label = "captured indices";
   const GLuint program = p_glCreateProgram(), shader = compile(GL_VERTEX_SHADER, number);
   GLuint fill = compile(GL_COMPUTE_SHADER,
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "void main() { values[0] += 17u; }\n");
   const GLuint writer = p_glCreateProgram();
   p_glAttachShader(writer, fill);
   p_glLinkProgram(writer);
   p_glDeleteShader(fill);
   p_glAttachShader(program, shader);
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   p_glDeleteShader(shader);
   const uint32_t first[4] = {0, 1, 2, 3};
   GLuint vao, captured = map_storage(sizeof(first), GL_MAP_READ_BIT), indices;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &indices);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(first), first, GL_DYNAMIC_DRAW);
   uint32_t want[4] = {0, 1, 2, 3};
   /* As made; a shader's; a shader's, looked at through a map; written
    * through a map that reads too, and one that does not; a shader's again. */
   static const GLbitfield maps[] = {0, 0, GL_MAP_READ_BIT, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT,
                                     GL_MAP_WRITE_BIT, 0};
   for (uint32_t turn = 0; turn < sizeof(maps) / sizeof(maps[0]); ++turn) {
      if (turn) {
         map_write_by_shader(writer, indices);
         p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
         want[0] += 17;
      }
      if (maps[turn]) {
         uint32_t *mapped =
            p_glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(want), maps[turn]);
         CHECK(mapped, "%s: map 0x%x", label, maps[turn]);
         for (uint32_t i = 0; mapped && (maps[turn] & GL_MAP_WRITE_BIT) && i < 4; ++i)
            mapped[i] = want[i] = 10 * turn - i;
         p_glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
      }
      p_glUseProgram(program);
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, captured);
      p_glBeginTransformFeedback(GL_POINTS);
      p_glDrawElements(GL_POINTS, 4, GL_UNSIGNED_INT, NULL);
      p_glEndTransformFeedback();
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
      uint32_t got[4] = {0};
      p_glBindBuffer(GL_COPY_READ_BUFFER, captured);
      p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(got), got);
      CHECK(!memcmp(got, want, sizeof(got)), "%s, turn %u: %u,%u,%u,%u, wanted %u,%u,%u,%u",
            label, turn, got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
   }
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(1, &indices);
   p_glDeleteBuffers(1, &captured);
   p_glDeleteProgram(program);
   p_glDeleteProgram(writer);
}

/* What common ways of writing a buffer cost a frame in submits and in reading
 * the buffer back, when the GPU has written it once and when it never has.
 * Either makes the frame wait, and nothing about the picture shows it. */
enum { COST_BYTES = 256 * 1024, COST_WRITES = 16, COST_WRITE_BYTES = 64, COST_FRAMES = 4 };

enum cost_writer { COST_GPU_NEVER, COST_GPU_COPY, COST_GPU_SHADER, COST_GPU_WRITERS };

struct cost_case {
   const char *label;
   GLbitfield flags;       /* 0 for glBufferSubData */
   bool idle;              /* the mapping stays, and nothing is written */
   unsigned reads_back;    /* in the first frame: the driver keeps no copy of a
                              buffer this large until it is mapped */
};

static void
cost_frame(const struct cost_case *c, unsigned frame)
{
   uint32_t bytes[COST_WRITE_BYTES / 4];
   for (unsigned i = 0; i < COST_WRITE_BYTES / 4; ++i)
      bytes[i] = frame + i;
   for (unsigned i = 0; !c->idle && i < COST_WRITES; ++i) {
      const GLintptr at = (GLintptr)i * (COST_BYTES / COST_WRITES);
      if (!c->flags) {
         p_glBufferSubData(GL_COPY_READ_BUFFER, at, sizeof(bytes), bytes);
         continue;
      }
      void *mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, at, sizeof(bytes), c->flags);
      if (mapped)
         memcpy(mapped, bytes, sizeof(bytes));
      if (c->flags & GL_MAP_FLUSH_EXPLICIT_BIT)
         p_glFlushMappedBufferRange(GL_COPY_READ_BUFFER, 0, sizeof(bytes));
      p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   }
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glFinish();
}

static void
map_cost(const struct cost_case *c, GLuint prog, enum cost_writer writer)
{
   static const char *const written[] = {"never written by the GPU", "after a copy",
                                         "after a dispatch"};
   const GLbitfield storage = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT |
                              GL_MAP_COHERENT_BIT | GL_DYNAMIC_STORAGE_BIT;
   uint32_t *data = calloc(1, COST_BYTES);
   GLuint buffer, from;
   p_glGenBuffers(1, &from);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, from);
   p_glBufferStorage(GL_COPY_WRITE_BUFFER, COST_BYTES, data, 0);
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glBufferStorage(GL_COPY_READ_BUFFER, COST_BYTES, data, storage);
   free(data);
   if (c->idle)
      CHECK(p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, COST_BYTES, c->flags), "%s: map",
            c->label);
   if (writer == COST_GPU_COPY)
      p_glCopyBufferSubData(GL_COPY_WRITE_BUFFER, GL_COPY_READ_BUFFER, 0, 0, COST_BYTES);
   if (writer == COST_GPU_SHADER)
      map_write_by_shader(prog, buffer);
   if (writer != COST_GPU_NEVER && c->idle)
      p_glFinish();
   for (unsigned frame = 0; frame < COST_FRAMES; ++frame) {
      const uint64_t submits = gex_wgpu_queue_submits, reads = gex_wgpu_readbacks;
      cost_frame(c, frame);
      const unsigned submitted = (unsigned)(gex_wgpu_queue_submits - submits);
      const unsigned read = (unsigned)(gex_wgpu_readbacks - reads);
      const unsigned once = frame ? 0 : c->reads_back;
      /* The frame's own, one to read back, and one for a copy before that. */
      const unsigned most = 1 + once + (!frame && writer == COST_GPU_COPY && !c->idle);
      CHECK(read == once && submitted <= most,
            "%s, %s: frame %u took %u submits and %u readbacks, wanted at most %u and %u",
            c->label, written[writer], frame, submitted, read, most, once);
   }
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteBuffers(1, &from);
}

static void
map_costs(GLuint prog)
{
   static const struct cost_case cases[] = {
      {"write maps", GL_MAP_WRITE_BIT, false, 1},
      {"unsynchronized write maps", GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT, false, 1},
      {"flushed write maps",
       GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_FLUSH_EXPLICIT_BIT, false, 1},
      {"invalidating maps", GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT, false, 0},
      {"glBufferSubData", 0, false, 0},
      {"an idle write mapping",
       GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT, true, 0},
      {"an idle read mapping",
       GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT, true, 0},
   };
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
      for (unsigned writer = 0; writer < COST_GPU_WRITERS; ++writer)
         map_cost(&cases[i], prog, writer);
}

/* A copy out of a mapped buffer, and a call that writes the buffer before the
 * copy was submitted. The copy has the old bytes. */
static void
map_copies_before_update(GLuint prog, GLbitfield flags, bool clears)
{
   const char *label = clears ? "copy before a clear of a mapped buffer"
                              : "copy before an update of a mapped buffer";
   const uint32_t hundred = 100;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags | GL_DYNAMIC_STORAGE_BIT);
   GLuint copy = map_storage(SHARED_MAP_BYTES, GL_MAP_READ_BIT);
   map_write_by_shader(prog, copy); /* so the driver reads the copy from the GPU */
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map 0x%x", label, flags);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, copy);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, MAP_WORDS * 4);
   if (clears)
      p_glClearBufferSubData(GL_COPY_READ_BUFFER, GL_R32UI, 0, 4, GL_RED_INTEGER,
                             GL_UNSIGNED_INT, &hundred);
   else
      p_glBufferSubData(GL_COPY_READ_BUFFER, 0, 4, &hundred);
   if (mapped)
      mapped[MAP_WORDS] = MAP_APP_VALUE;
   uint32_t copied = hundred, updated = 0;
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, 4, &copied);
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, 4, &updated);
   CHECK(copied == 0 && updated == hundred, "%s (0x%x): the copy holds %u, the buffer %u",
         label, flags, copied, updated);
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteBuffers(1, &copy);
}

/* OpenGL 4.6 section 6.3 leaves overlapping operations undefined for an
 * unsynchronized map. Wink goes further: writing a different word through
 * the map preserves the order of an earlier draw and update. */
static void
map_over_update(void)
{
   const char *label = "unsynchronized map after a draw and an update";
   /* Too big for the driver to give it new storage for a small update. */
   const GLsizeiptr size = 128 << 10;
   const uint32_t before = 5, after = 100;
   const GLbitfield storage = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_DYNAMIC_STORAGE_BIT;
   GLuint buffer = map_storage(size, storage);
   GLuint copy = map_storage(SHARED_MAP_BYTES, storage);
   GLuint prog = link_program(
      "#version 430 core\n"
      "layout(location=0) in uint value; flat out uint passed;\n"
      "void main() { passed = value; gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 430 core\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "flat in uint passed; void main() { values[0] = passed; }\n", label);
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, copy);
   /* A write that is not of whole words makes the driver keep a copy. */
   p_glBufferSubData(GL_COPY_READ_BUFFER, MAP_LAST_WORD * 4 + 1, 1, &before);
   p_glBufferSubData(GL_COPY_READ_BUFFER, 0, 4, &before);
   p_glFinish();
   p_glUseProgram(prog);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, copy);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
   p_glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, 4, NULL);
   p_glEnableVertexAttribArray(0);
   p_glDrawArrays(GL_POINTS, 0, 1);
   p_glBufferSubData(GL_COPY_READ_BUFFER, 0, 4, &after);
   uint32_t *mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, size,
                                         GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
   CHECK(mapped, "%s: map", label);
   if (mapped)
      mapped[MAP_APP_WORD] = MAP_APP_VALUE;
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   uint32_t read = 0, updated = 0, written = 0;
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, 4, &read);
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, 4, &updated);
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, MAP_APP_WORD * 4, 4, &written);
   CHECK(read == before && updated == after && written == MAP_APP_VALUE,
         "%s: it read %u, and the buffer holds %u and %u", label, read, updated, written);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteBuffers(1, &copy);
}

/* A write of part of a buffer leaves what a shader wrote around it alone,
 * however the part is written. */
static void
map_keeps_neighbours(GLuint prog)
{
   const char *label = "write beside a shader's";
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_DYNAMIC_STORAGE_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags);
   GLuint copy = map_storage(SHARED_MAP_BYTES, flags);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffer);
   /* The first write makes the driver keep a copy of the buffer. */
   uint8_t byte = 1;
   p_glBufferSubData(GL_COPY_READ_BUFFER, MAP_LAST_WORD * 4 + 1, 1, &byte);
   map_write_by_shader(prog, buffer);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   byte = 2;
   p_glBufferSubData(GL_COPY_READ_BUFFER, MAP_SHADER_WORD * 4 + 1, 1, &byte);
   p_glBufferSubData(GL_COPY_READ_BUFFER, MAP_NEXT_SHADER_WORD * 4 + 1, 1, &byte);
   map_check_words(label, 0x211, 0, 0x100);
   uint32_t *mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, MAP_WORDS * 4, GL_MAP_WRITE_BIT);
   CHECK(mapped, "%s: map", label);
   if (mapped)
      mapped[MAP_APP_WORD] = MAP_APP_VALUE;
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   map_check_words(label, 0x211, MAP_APP_VALUE, 0x100);
   uint8_t *bytes = p_glMapBufferRange(GL_COPY_READ_BUFFER, MAP_LAST_WORD * 4 + 1, 2,
                                       GL_MAP_READ_BIT | GL_MAP_WRITE_BIT);
   CHECK(bytes && bytes[0] == 1 && bytes[1] == 0, "%s: an unaligned map", label);
   if (bytes)
      bytes[1] = 3;
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   map_check_words(label, 0x211, MAP_APP_VALUE, 0x30100);
   /* Every byte but the first, through a copy that is not of whole words. */
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, copy);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 1, 1, MAP_WORDS * 4 - 1);
   p_glBindBuffer(GL_COPY_READ_BUFFER, copy);
   uint32_t copied[MAP_WORDS] = {0};
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(copied), copied);
   CHECK(copied[MAP_SHADER_WORD] == 0x200 && copied[MAP_NEXT_SHADER_WORD] == 0x211 &&
         copied[MAP_APP_WORD] == MAP_APP_VALUE && copied[MAP_LAST_WORD] == 0x30100,
         "%s: the copy holds %x,%x,%x,%x", label, copied[0], copied[1], copied[2], copied[3]);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteBuffers(1, &copy);
}

/* glBufferSubData or glClearBufferSubData into a mapped buffer, and a shader's
 * write over it. */
static void
map_after_update(GLuint prog, bool clears)
{
   const char *label = clears ? "map of a buffer cleared by a call"
                              : "map of a buffer updated by a call";
   const GLbitfield storage = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, storage | GL_DYNAMIC_STORAGE_BIT);
   const volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES,
                         storage | GL_MAP_FLUSH_EXPLICIT_BIT);
   CHECK(mapped, "%s: map", label);
   if (!mapped)
      return;
   const uint32_t hundred = 100;
   if (clears)
      p_glClearBufferSubData(GL_COPY_READ_BUFFER, GL_R32UI, 0, MAP_WORDS * 4,
                             GL_RED_INTEGER, GL_UNSIGNED_INT, &hundred);
   else
      p_glBufferSubData(GL_COPY_READ_BUFFER, MAP_SHADER_WORD * 4, 4, &hundred);
   map_write_by_shader(prog, buffer);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   CHECK(mapped[MAP_SHADER_WORD] == 117, "%s: holds %u", label, mapped[MAP_SHADER_WORD]);
   p_glDeleteBuffers(1, &buffer);
}

/* A fragment shader's writes reach the mapping at the flush after the draw. */
static void
map_written_by_draw(void)
{
   const char *label = "map written by a draw";
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags), vao;
   const volatile uint32_t *mapped =
      p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, flags);
   CHECK(mapped, "%s: map", label);
   GLuint prog = link_program(
      "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n",
      "#version 430 core\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "layout(location=0) uniform uint value;\n"
      "out vec4 color; void main() { values[0] = value; color=vec4(0,1,0,1); }\n", label);
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glViewport(0, 0, W, H);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   for (unsigned i = 1; mapped && i <= 3; ++i) {
      p_glUseProgram(prog);
      p_glUniform1ui(0, i);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glFinish();
      CHECK(mapped[0] == i, "%s: draw %u left %u", label, i, mapped[0]);
   }
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(prog);
   p_glDeleteBuffers(1, &buffer);
}

/* A mapping that was written and never flushed leaves its bytes undefined. The
 * next one writes the same value there, and that write has to arrive. */
static void
map_after_unflushed(GLuint prog)
{
   const uint32_t zeros[SHARED_MAP_BYTES / 4] = {0};
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT |
                            GL_MAP_COHERENT_BIT;
   GLuint buffer = map_storage(SHARED_MAP_BYTES, flags | GL_DYNAMIC_STORAGE_BIT);
   p_glBufferSubData(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES, zeros);
   for (unsigned i = 0; i < 2; ++i) {
      volatile uint32_t *mapped =
         p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, SHARED_MAP_BYTES,
                            i ? flags : GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT);
      CHECK(mapped, "map after an unflushed write: map %u", i);
      if (mapped)
         mapped[MAP_APP_WORD] = 5;
      if (i == 0)
         p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   }
   map_write_by_shader(prog, buffer);
   p_glFinish();
   map_check_words("map after an unflushed write", 17, 5, 0);
   p_glDeleteBuffers(1, &buffer);
}

enum { IDLE_DRAWS_FIRST, IDLE_DRAWS_LAST, IDLE_ORDERS };
/* Wink keeps its own copy of small buffers and writes those another way. */
enum { SMALL_BUFFER_BYTES = 4, LARGE_BUFFER_BYTES = 128 << 10 };

/* A red point at the centre, its color from the first texel of `buffer`. */
static void
draw_colored_point(GLuint prog, GLuint vao, GLuint buffer, bool center)
{
   if (center) {
      p_glClearColor(0, 0, 0, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
   }
   p_glViewport(0, 0, center ? W : 8, center ? H : 8);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
   const GLuint color = p_glGetAttribLocation(prog, "color");
   p_glVertexAttribPointer(color, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, NULL);
   p_glEnableVertexAttribArray(color);
   p_glDrawArrays(GL_POINTS, 0, 1);
}

/* Two contexts with work recorded that uses one buffer, neither flushed as the
 * other is made current. One submits; the other's next write to the buffer
 * still comes after its own draw. */
static void
open_batches_share_buffer(wink_context *original, wink_surface *surface)
{
   static const char *const order[IDLE_ORDERS] = {"the other drew first", "the other drew last"};
   static const uint8_t red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255};
   const GLuint prog = link_program(
      "#version 150 core\nin vec4 color; out vec4 shown;\n"
      "void main() { shown = color; gl_Position = vec4(0.001, 0.001, 0, 1); }\n",
      "#version 150 core\nin vec4 shown; out vec4 color; void main() { color = shown; }\n",
      "open batches share a buffer");
   wink_context *contexts[2];
   GLuint vao[2];
   unsigned created = 0;
   uint8_t *bytes = calloc(1, LARGE_BUFFER_BYTES);
   CHECK(bytes, "open batches share a buffer: allocation failed");
   if (!bytes)
      goto cleanup;
   for (; created < 2; ++created) {
      contexts[created] = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE,
                                               "open batches share a buffer");
      if (!contexts[created])
         goto cleanup;
      wink_make_current(contexts[created], surface, surface);
      p_glGenVertexArrays(1, &vao[created]);
   }
   memcpy(bytes, red, sizeof(red));
   for (unsigned i = 0; i < IDLE_ORDERS * 2; ++i) {
      const GLsizeiptr size = i < IDLE_ORDERS ? SMALL_BUFFER_BYTES : LARGE_BUFFER_BYTES;
      GLuint buffer;
      uint8_t px[4];
      const unsigned first = i % IDLE_ORDERS == IDLE_DRAWS_FIRST;
      wink_make_current(contexts[0], surface, surface);
      p_glGenBuffers(1, &buffer);
      p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
      p_glBufferData(GL_ARRAY_BUFFER, size, bytes, GL_STATIC_DRAW);
      p_glFinish();
      for (unsigned turn = 0; turn < 2; ++turn) {
         const unsigned who = turn ^ first;
         wink_make_current(contexts[who], surface, surface);
         draw_colored_point(prog, vao[who], buffer, who == 0);
      }
      wink_make_current(contexts[1], surface, surface);
      p_glFinish();
      wink_make_current(contexts[0], surface, surface);
      p_glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(green), green);
      read_center(px, W, H);
      CHECK(near(px, 255, 0, 0), "open batches share a buffer of %d bytes, %s: drew %u,%u,%u, wanted 255,0,0",
            (int)size, order[i % IDLE_ORDERS], px[0], px[1], px[2]);
      p_glDeleteBuffers(1, &buffer);
   }
cleanup:
   for (unsigned i = 0; i < created; ++i) {
      wink_make_current(contexts[i], surface, surface);
      p_glDeleteVertexArrays(1, &vao[i]);
      CHECK(p_glGetError() == GL_NO_ERROR, "open batches share a buffer: GL error");
   }
   wink_make_current(original, surface, surface);
   for (unsigned i = 0; i < created; ++i)
      wink_context_destroy(contexts[i]);
   p_glDeleteProgram(prog);
   free(bytes);
}

static void
map_shared_with_shader(wink_context *original, wink_surface *surface)
{
   GLuint prog = map_writer_program();
   map_keeps_unflushed(original, surface, prog, false);
   map_keeps_unflushed(original, surface, prog, true);
   map_reads_back_once(original, surface, prog, false);
   map_reads_back_once(original, surface, prog, true);
   map_sends_only_writes(prog, false);
   map_sends_only_writes(prog, true);
   map_made_after_shader(prog);
   map_after_update(prog, false);
   map_after_update(prog, true);
   for (unsigned i = 0; i < 2; ++i) {
      const GLbitfield written = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
      map_resets(prog, written | GL_MAP_COHERENT_BIT, i);
      map_resets(prog, written | GL_MAP_READ_BIT, i);
   }
   const GLbitfield coherent = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   for (unsigned clears = 0; clears < 2; ++clears) {
      map_copies_before_update(prog, coherent, clears);
      map_copies_before_update(prog, coherent | GL_MAP_READ_BIT, clears);
   }
   map_resets_flushed(prog, false);
   map_resets_flushed(prog, true);
   map_after_unflushed(prog);
   map_over_update();
   map_keeps_neighbours(prog);
   map_of_captured_indices();
   map_written_by_draw();
   map_costs(prog);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "map shared with a shader: context failed");
   p_glDeleteProgram(prog);
}

#include "wink_map_model.h"

static void
map_model(wink_context *first, wink_context *other, wink_surface *surface, bool holds_batches)
{
   static struct model_run run;
   run = (struct model_run){.surface = surface, .holds_batches = holds_batches};
   wink_make_current(other, surface, surface);
   run.contexts[1] = model_context(other);
   wink_make_current(first, surface, surface);
   run.contexts[0] = model_context(first);
   model_held_writes(&run);
   model_both_write(&run);
   model_seeds(&run);
   wink_make_current(other, surface, surface);
   model_context_end(&run.contexts[1]);
   wink_make_current(first, surface, surface);
   model_context_end(&run.contexts[0]);
}

static void
shared_map_coherence(wink_context *original, wink_surface *surface)
{
   static const struct shared_map_case cases[] = {
      { "shared map made again", true, true, false, false },
      { "shared map made again by a destroyed context", true, true, true, false },
      { "shared map made by another context", false, true, false, false },
      { "shared map drawn by another context", true, false, false, true },
   };
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
      shared_map_writes(original, surface, &cases[i]);
   GLint major = 0, minor = 0;
   p_glGetIntegerv(GL_MAJOR_VERSION, &major);
   p_glGetIntegerv(GL_MINOR_VERSION, &minor);
   if (major * 10 + minor < 43)
      return;
   shared_map_reads(original, surface);
   map_shared_with_shader(original, surface);
   /* Once with a flush each time another context is made current, and once
    * with what each has recorded left waiting. */
   static const unsigned release[] = {0, WINK_CONTEXT_RELEASE_NONE};
   for (unsigned i = 0; i < sizeof(release) / sizeof(release[0]); ++i) {
      wink_context *first = shared_context_flags(original, release[i], "map model");
      wink_context *other = shared_context_flags(original, release[i], "map model");
      if (first && other)
         map_model(first, other, surface, release[i] == WINK_CONTEXT_RELEASE_NONE);
      wink_make_current(original, surface, surface);
      wink_context_destroy(first);
      wink_context_destroy(other);
   }
}

static void
external_image(wink_context *original, wink_surface *surface)
{
   const GLenum external = 0x8D65; /* GL_TEXTURE_EXTERNAL_OES */
   typedef void (*Import)(GLenum, void *);
   Import import = (Import)wink_get_proc_address("glEGLImageTargetTexture2DOES");
   CHECK(import != NULL, "external image import entry point");
   if (!import)
      return;
   int status;
   CHECK(!wink_image_create_texture_2d(0, &status) && status == WINK_ERROR_BAD_ATTRIBUTE,
         "external image rejects missing texture");
   GLuint source, fbo;
   p_glGenTextures(1, &source);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, source);
   const uint8_t red[] = {255, 0, 0, 255}, blue[] = {0, 0, 255, 255};
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, red);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   wink_image *image = wink_image_create_texture_2d(source, &status);
   CHECK(image && status == WINK_OK, "external image export: %d", status);
   if (!image) {
      p_glDeleteTextures(1, &source);
      return;
   }
   /* A GPU write after export must be visible to the imported sibling. */
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
   p_glClearColor(0, 1, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   /* Redefinition and deletion must not change or free the exported storage. */
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, blue);
   p_glDeleteTextures(1, &source);

   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_ES;
   ca.major = 3;
   ca.minor = 0;
   wink_context *other = wink_context_create(&ca, &status);
   CHECK(other && status == WINK_OK, "external image independent context: %d", status);
   if (!other) {
      wink_image_destroy(image);
      return;
   }
   CHECK(wink_make_current(other, surface, surface) == WINK_OK,
         "external image make independent context current");
   GLuint texture, vao;
   p_glGenTextures(1, &texture);
   p_glBindTexture(external, texture);
   import(external, image);
   /* No GL readback between import and destroy: in remote mode the import
    * may still be queued on glthread when the handle is released. */
   wink_image_destroy(image);
   CHECK(p_glGetError() == GL_NO_ERROR, "external image import");
   /* Destroying the handle releases only its ownership, not the sibling's. */
   import(external, image);
   CHECK(p_glGetError() == GL_INVALID_VALUE, "external image rejects destroyed handle");
   wink_image_destroy(image);
   const char *vs = "#version 300 es\n"
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);}";
   const char *fs = "#version 300 es\n"
      "#extension GL_OES_EGL_image_external_essl3 : require\n"
      "precision highp float; uniform samplerExternalOES image; out vec4 color;"
      "void main(){color=texture(image,vec2(0.5));}";
   GLuint prog = link_program(vs, fs, "external image");
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 0, 255, 0), "external image retained GPU write: %u,%u,%u,%u",
         px[0], px[1], px[2], px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "external image context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &texture);
   p_glDeleteVertexArrays(1, &vao);
   CHECK(wink_make_current(original, surface, surface) == WINK_OK,
         "external image restore context");
   wink_context_destroy(other);
}

static void
buffer_read_sources(void)
{
   const uint32_t original[4] = {3, 11, 29, 47};
   uint32_t data[4] = {0};
   GLuint buffers[3];
   p_glGenBuffers(3, buffers);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[0]);
   p_glBufferData(GL_COPY_READ_BUFFER, sizeof(original), original, GL_STATIC_DRAW);
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(data), data);
   CHECK(memcmp(data, original, sizeof(data)) == 0, "CPU-authored buffer read");

   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[1]);
   p_glBufferData(GL_COPY_WRITE_BUFFER, sizeof(data), NULL, GL_STATIC_DRAW);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof(data));
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(data), data);
   CHECK(memcmp(data, original, sizeof(data)) == 0, "GPU-copied buffer read");
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[1]);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 12, 4);
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(data), data);
   CHECK(data[0] == 3 && data[1] == 11 && data[2] == 29 && data[3] == 3,
         "CPU-authored self-copy preserved other bytes");
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[0]);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof(data));
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[2]);
   p_glBufferData(GL_COPY_WRITE_BUFFER, sizeof(data), original, GL_STATIC_DRAW);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 12, 4);
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(data), data);
   CHECK(data[0] == 3 && data[1] == 11 && data[2] == 29 && data[3] == 3,
         "partial copy preserved an unread destination");
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[1]);

   static const char *cs =
      "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) buffer Data { uint values[]; };\n"
      "void main() { values[gl_GlobalInvocationID.x] += 17u; }\n";
   GLuint shader = compile(GL_COMPUTE_SHADER, cs), prog = p_glCreateProgram();
   p_glAttachShader(prog, shader);
   p_glLinkProgram(prog);
   GLint linked = 0;
   p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   CHECK(linked, "buffer read compute program linked");
   p_glUseProgram(prog);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffers[1]);
   p_glDispatchCompute(4, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(data), data);
   for (unsigned i = 0; i < 4; ++i)
      CHECK(data[i] == original[i] + 17, "GPU-written buffer read %u: %u", i, data[i]);

   GLuint persistent;
   p_glGenBuffers(1, &persistent);
   p_glBindBuffer(GL_COPY_READ_BUFFER, persistent);
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT |
                            GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   p_glBufferStorage(GL_COPY_READ_BUFFER, sizeof(data), original, flags);
   uint32_t *mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, sizeof(data), flags);
   CHECK(mapped && memcmp(mapped, original, sizeof(data)) == 0, "CPU-authored persistent read");
   if (mapped) {
      p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[1]);
      p_glBindBuffer(GL_COPY_WRITE_BUFFER, persistent);
      p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof(data));
      p_glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
      p_glFinish();
      for (unsigned i = 0; i < 4; ++i)
         CHECK(mapped[i] == original[i] + 17, "GPU-copied persistent read %u: %u", i, mapped[i]);
      mapped[0] = 123;
      p_glFinish();
      p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(data), data);
      CHECK(data[0] == 123 && data[3] == original[3] + 17,
            "persistent CPU write preserved GPU data: %u, %u", data[0], data[3]);
      p_glUnmapBuffer(GL_COPY_WRITE_BUFFER);
   }
   p_glDeleteBuffers(1, &persistent);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "buffer reads: context failed");
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteShader(shader);
   p_glDeleteBuffers(3, buffers);
}

/* The indices of a geometry shader's draw, written in every way an application
 * can write them. Pixel p shows the vertices that primitive p was given, so a
 * single wrong index shows. The driver assembles a table of them: it copies a
 * plain list of 32-bit indices on the GPU, and reads any other on the CPU,
 * which makes the frame wait for a buffer the GPU wrote. The picture cannot
 * tell the two apart, so its counters have to. */
extern uint64_t gex_wgpu_gs_tables_built, gex_wgpu_gs_tables_copied;
extern uint64_t gex_wgpu_staged_in_batch;

enum {
   GS_INDICES_W = 128,
   GS_INDICES_H = 256,
   GS_INDICES_PRIMS = GS_INDICES_W * GS_INDICES_H,
   GS_INDICES_COUNT = GS_INDICES_PRIMS * 3,
   /* The shader's outputs fill the driver's buffers at 13,107 primitives: two
    * full slices, and a short one. Each has its table. */
   GS_INDICES_SLICES = 3,
   GS_INDICES_FEW = 500,
   GS_INDICES_FEW_COUNT = GS_INDICES_FEW * 3,
   GS_INDICES_FEW_BYTES = GS_INDICES_FEW_COUNT * 4,
   GS_INDICES_BYTES = GS_INDICES_COUNT * 4,
};
/* Index i of round r: another order of all the vertices each round. */
#define GS_INDICES_WORD "(uint(i) * 7919u + uint(r) * 1000u) % COUNT"

/* How the driver took the draws whose geometry shader writes gl_ViewportIndex,
 * by name, up to one without. */
struct gex_wgpu_route_count {
   const char *name;
   uint64_t draws;
};
extern struct gex_wgpu_route_count gex_wgpu_routes[];
enum { GS_ROUTES = 32 };
static const char GS_PULLED[] = "pulled", GS_SORTED[] = "occlusion";
static uint64_t gs_routes_before[GS_ROUTES];

static void
gs_routes_begin(void)
{
   p_glFinish();
   for (unsigned i = 0; i < GS_ROUTES && gex_wgpu_routes[i].name; ++i)
      gs_routes_before[i] = gex_wgpu_routes[i].draws;
}

/* `reason` happened to `draws` draws since, and no other. */
static void
gs_routes_expect(const char *label, const char *reason, unsigned draws)
{
   bool known = false;
   p_glFinish();
   for (unsigned i = 0; i < GS_ROUTES && gex_wgpu_routes[i].name; ++i) {
      const bool wanted = !strcmp(gex_wgpu_routes[i].name, reason);
      const unsigned happened = (unsigned)(gex_wgpu_routes[i].draws - gs_routes_before[i]);
      known |= wanted;
      CHECK(happened == (wanted ? draws : 0), "gs routes, %s: %u draws \"%s\", wanted %u \"%s\"",
            label, happened, gex_wgpu_routes[i].name, draws, reason);
   }
   CHECK(known, "gs routes, %s: no reason \"%s\"", label, reason);
}

struct gs_indices {
   GLuint prog, vao, vertices, indices, fbo, color;
   GLint first_pixel;
   bool refused;                      /* the context copies nothing */
   uint32_t words[GS_INDICES_COUNT];
   uint32_t want[GS_INDICES_COUNT];   /* by primitive, for the next check */
   uint32_t pixels[GS_INDICES_PRIMS][4];
   uint64_t copied, built, readbacks; /* the driver's, as the case began */
};

static const uint32_t *
gs_indices_words(struct gs_indices *t, uint32_t round)
{
   for (uint32_t i = 0; i < GS_INDICES_COUNT; ++i)
      t->words[i] = (i * 7919u + round * 1000u) % GS_INDICES_COUNT;
   memcpy(t->want, t->words, sizeof(t->want));
   return t->words;
}

/* The driver may run on another thread, which has counted once it is idle. */
static void
gs_indices_begin(struct gs_indices *t)
{
   static const GLuint none[4] = {0};
   p_glClearBufferuiv(GL_COLOR, 0, none);
   p_glFinish();
   t->copied = gex_wgpu_gs_tables_copied;
   t->built = gex_wgpu_gs_tables_built;
   t->readbacks = gex_wgpu_readbacks;
}

static void
gs_indices_draw(const struct gs_indices *t, unsigned first_pixel, unsigned prims,
                GLintptr first_index)
{
   p_glUniform1i(t->first_pixel, (GLint)first_pixel);
   p_glDrawElements(GL_TRIANGLES, (GLsizei)prims * 3, GL_UNSIGNED_INT,
                    (const void *)(first_index * (GLintptr)sizeof(uint32_t)));
}

static void
gs_indices_check_tables(struct gs_indices *t, const char *label, unsigned copied, unsigned built)
{
   p_glFinish();
   const unsigned were_copied = (unsigned)(gex_wgpu_gs_tables_copied - t->copied);
   const unsigned were_built = (unsigned)(gex_wgpu_gs_tables_built - t->built);
   const int read = (int)(gex_wgpu_readbacks - t->readbacks);
   CHECK(were_copied == copied && were_built == built,
         "gs indices, %s: %u tables copied and %u built, wanted %u and %u", label, were_copied,
         were_built, copied, built);
   /* A table is built from what the CPU has, or reads back. */
   CHECK(built || !read, "gs indices, %s: %d more buffers read back than expected", label, read);
}

static void
gs_indices_check_pixels(struct gs_indices *t, const char *label, unsigned prims)
{
   p_glReadPixels(0, 0, GS_INDICES_W, GS_INDICES_H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, t->pixels);
   unsigned wrong = 0, at = 0;
   for (unsigned p = 0; p < prims; ++p) {
      const uint32_t *want = t->want + p * 3, *got = t->pixels[p];
      const bool same = got[3] && got[0] == want[0] && got[1] == want[1] && got[2] == want[2];
      if (!same && !wrong++)
         at = p;
   }
   CHECK(!wrong, "gs indices, %s: %u of %u primitives wrong, the first %u: %u,%u,%u, wanted %u,%u,%u",
         label, wrong, prims, at, t->pixels[at][0], t->pixels[at][1], t->pixels[at][2],
         t->want[at * 3], t->want[at * 3 + 1], t->want[at * 3 + 2]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "gs indices, %s: context failed", label);
}

/* `tables` were copied, unless the context refuses to. */
static void
gs_indices_copied(struct gs_indices *t, const char *label, unsigned prims, unsigned tables)
{
   gs_indices_check_tables(t, label, t->refused ? 0 : tables, t->refused ? tables : 0);
   gs_indices_check_pixels(t, label, prims);
}

static void
gs_indices_built(struct gs_indices *t, const char *label, unsigned prims)
{
   gs_indices_check_tables(t, label, 0, 1);
   gs_indices_check_pixels(t, label, prims);
}

/* `head` is the version and what else has to come first. */
static GLuint
gs_indices_compile(GLenum type, const char *head, const char *body)
{
   char source[2048];
   snprintf(source, sizeof(source), "%s"
            "const uint COUNT = %uu; const int WIDTH = %d, HEIGHT = %d;\n%s",
            head, GS_INDICES_COUNT, GS_INDICES_W, GS_INDICES_H, body);
   return compile(type, source);
}

/* `input` is the primitive, and the stores are what the stages also do. */
static GLuint
gs_indices_program(const char *head, const char *input, const char *vs_store, const char *gs_store)
{
   char vs[1024], gs[2048];
   snprintf(vs, sizeof(vs),
            "in uint number; flat out uint id;\n"
            "void main() { id = number; gl_Position = vec4(0, 0, 0, 1); %s }\n", vs_store);
   snprintf(gs, sizeof(gs),
            "layout(%s) in; layout(points, max_vertices=16) out;\n"
            "flat in uint id[]; flat out uvec4 ids; flat out uvec4 pad[8]; uniform int first_pixel;\n"
            "void main() {\n"
            "  int pixel = first_pixel + gl_PrimitiveIDIn;\n"
            "  ids = uvec4(id[0], id[1], id[2], 1);\n"
            "  for (int i = 0; i < 8; ++i) pad[i] = ids * uint(i + 2);\n"
            "  vec2 at = vec2(pixel %% WIDTH, pixel / WIDTH) + 0.5;\n"
            "  gl_Position = vec4(at * 2.0 / vec2(WIDTH, HEIGHT) - 1.0, 0, 1); gl_PointSize = 1.0; %s\n"
            "  EmitVertex(); EndPrimitive();\n"
            "}\n", input, gs_store);
   return link_gs_shaders(gs_indices_compile(GL_VERTEX_SHADER, head, vs),
      gs_indices_compile(GL_GEOMETRY_SHADER, head, gs), compile(GL_FRAGMENT_SHADER,
      "#version 150\nflat in uvec4 ids; flat in uvec4 pad[8]; out uvec4 color;\n"
      "void main() {\n"
      "  bool whole = true;\n"
      "  for (int i = 0; i < 8; ++i) whole = whole && pad[i] == ids * uint(i + 2);\n"
      "  color = whole ? ids : uvec4(0);\n"
      "}\n"), "gs indices");
}

static void
gs_indices_use(struct gs_indices *t, GLuint prog)
{
   p_glUseProgram(prog);
   t->first_pixel = p_glGetUniformLocation(prog, "first_pixel");
   const GLint number = p_glGetAttribLocation(prog, "number");
   CHECK(number >= 0, "gs indices: no vertex number");
   p_glBindBuffer(GL_ARRAY_BUFFER, t->vertices);
   p_glEnableVertexAttribArray((GLuint)number);
   p_glVertexAttribIPointer((GLuint)number, 1, GL_UNSIGNED_INT, 0, NULL);
}

static struct gs_indices *
gs_indices_new(void)
{
   struct gs_indices *t = calloc(1, sizeof(*t));
   CHECK(t, "gs indices: allocation");
   if (!t)
      return NULL;
   p_glGenVertexArrays(1, &t->vao);
   p_glBindVertexArray(t->vao);
   p_glGenBuffers(1, &t->vertices);
   p_glBindBuffer(GL_ARRAY_BUFFER, t->vertices);
   for (uint32_t i = 0; i < GS_INDICES_COUNT; ++i)
      t->words[i] = i;
   p_glBufferData(GL_ARRAY_BUFFER, GS_INDICES_BYTES, t->words, GL_STATIC_DRAW);
   p_glGenBuffers(1, &t->indices);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->indices);
   p_glGenTextures(1, &t->color);
   p_glBindTexture(GL_TEXTURE_2D, t->color);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, GS_INDICES_W, GS_INDICES_H, 0,
                  GL_RGBA_INTEGER, GL_UNSIGNED_INT, NULL);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glGenFramebuffers(1, &t->fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
   p_glViewport(0, 0, GS_INDICES_W, GS_INDICES_H);
   t->prog = gs_indices_program("#version 150\n", "triangles", "", "");
   gs_indices_use(t, t->prog);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
         p_glGetError() == GL_NO_ERROR, "gs indices: setup");
   return t;
}

static void
gs_indices_free(struct gs_indices *t)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &t->fbo);
   p_glDeleteTextures(1, &t->color);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &t->vao);
   p_glDeleteBuffers(1, &t->vertices);
   p_glDeleteBuffers(1, &t->indices);
   p_glUseProgram(0);
   p_glDeleteProgram(t->prog);
   p_glViewport(0, 0, W, H);
   free(t);
}

/* Every slice, of indices from the CPU, from transform feedback and from a
 * compute shader. */
static void
gs_indices_by_writer(struct gs_indices *t)
{
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_BYTES, gs_indices_words(t, 0), GL_DYNAMIC_DRAW);
   gs_indices_begin(t);
   gs_indices_draw(t, 0, GS_INDICES_PRIMS, 0);
   gs_indices_copied(t, "from the CPU", GS_INDICES_PRIMS, GS_INDICES_SLICES);

   const char *varying = "word";
   const GLuint feedback = p_glCreateProgram(), shader = gs_indices_compile(GL_VERTEX_SHADER, "#version 150\n",
      "flat out uint word;\n"
      "void main() { int i = gl_VertexID, r = 1; word = " GS_INDICES_WORD "; gl_Position = vec4(0); }\n");
   p_glAttachShader(feedback, shader);
   p_glTransformFeedbackVaryings(feedback, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(feedback);
   p_glDeleteShader(shader);
   gs_indices_words(t, 1);
   gs_indices_begin(t);
   p_glUseProgram(feedback);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, t->indices);
   p_glBeginTransformFeedback(GL_POINTS);
   p_glDrawArrays(GL_POINTS, 0, GS_INDICES_COUNT);
   p_glEndTransformFeedback();
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glUseProgram(t->prog);
   gs_indices_draw(t, 0, GS_INDICES_PRIMS, 0);
   gs_indices_copied(t, "from transform feedback", GS_INDICES_PRIMS, GS_INDICES_SLICES);
   p_glDeleteProgram(feedback);

   if (!offers_shader_images())
      return;
   const GLuint compute = p_glCreateProgram(), kernel = gs_indices_compile(GL_COMPUTE_SHADER, "#version 430 core\n",
      "layout(local_size_x=64) in;\n"
      "layout(std430, binding=0) buffer Data { uint words[]; };\n"
      "void main() { uint i = gl_GlobalInvocationID.x, r = 2; words[i] = " GS_INDICES_WORD "; }\n");
   p_glAttachShader(compute, kernel);
   p_glLinkProgram(compute);
   p_glDeleteShader(kernel);
   gs_indices_words(t, 2);
   gs_indices_begin(t);
   p_glUseProgram(compute);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, t->indices);
   p_glDispatchCompute(GS_INDICES_COUNT / 64, 1, 1);
   p_glMemoryBarrier(GL_ELEMENT_ARRAY_BARRIER_BIT);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glUseProgram(t->prog);
   gs_indices_draw(t, 0, GS_INDICES_PRIMS, 0);
   gs_indices_copied(t, "from a compute shader", GS_INDICES_PRIMS, GS_INDICES_SLICES);
   p_glDeleteProgram(compute);
}

/* Two draws with a write between them, each of what the buffer held then. */
static void
gs_indices_between_draws(struct gs_indices *t)
{
   uint32_t after[GS_INDICES_FEW_COUNT];
   memcpy(after, gs_indices_words(t, 4), sizeof(after));
   GLuint source;
   p_glGenBuffers(1, &source);
   p_glBindBuffer(GL_COPY_READ_BUFFER, source);
   p_glBufferData(GL_COPY_READ_BUFFER, sizeof(after), after, GL_STATIC_DRAW);
   for (unsigned copy = 0; copy < 2; ++copy) {
      p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(after), gs_indices_words(t, 3));
      memcpy(t->want + GS_INDICES_FEW_COUNT, after, sizeof(after));
      gs_indices_begin(t);
      gs_indices_draw(t, 0, GS_INDICES_FEW, 0);
      if (copy)
         p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_ELEMENT_ARRAY_BUFFER, 0, 0, sizeof(after));
      else
         p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(after), after);
      gs_indices_draw(t, GS_INDICES_FEW, GS_INDICES_FEW, 0);
      gs_indices_copied(t, copy ? "copied over between draws" : "updated between draws",
                        GS_INDICES_FEW * 2, 2);
   }
   p_glDeleteBuffers(1, &source);
}

/* A draw still recorded reads the old indices, so the update is recorded
 * behind it (gex_wgpu_subdata_in_batch), and the table's copy behind that. */
static void
gs_indices_staged(struct gs_indices *t)
{
   const GLuint plain = link_program(
      "#version 150\nvoid main() { gl_Position = vec4(2, 2, 2, 1); }\n",
      "#version 150\nout uvec4 color; void main() { color = uvec4(0); }\n", "gs indices, staged");
   p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GS_INDICES_FEW_BYTES, gs_indices_words(t, 5));
   gs_indices_begin(t);
   const uint64_t staged = gex_wgpu_staged_in_batch;
   p_glUseProgram(plain);
   p_glDrawElements(GL_TRIANGLES, GS_INDICES_FEW_COUNT, GL_UNSIGNED_INT, NULL);
   p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GS_INDICES_FEW_BYTES, gs_indices_words(t, 6));
   p_glUseProgram(t->prog);
   gs_indices_draw(t, 0, GS_INDICES_FEW, 0);
   gs_indices_copied(t, "staged into the batch", GS_INDICES_FEW, 1);
   CHECK(gex_wgpu_staged_in_batch > staged, "gs indices: the update was not staged");
   p_glDeleteProgram(plain);
}

/* Written through a coherent mapping that stays, and through one that says
 * what it wrote. */
static void
gs_indices_mapped(struct gs_indices *t, bool coherent)
{
   const char *label = coherent ? "through a coherent mapping" : "through a flushed mapping";
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT |
                            (coherent ? GL_MAP_COHERENT_BIT : 0);
   GLuint buffer = map_storage(GS_INDICES_FEW_BYTES, flags);
   uint32_t *mapped = p_glMapBufferRange(GL_COPY_READ_BUFFER, 0, GS_INDICES_FEW_BYTES,
                                         flags | (coherent ? 0 : GL_MAP_FLUSH_EXPLICIT_BIT));
   CHECK(mapped, "gs indices, %s: map", label);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
   for (uint32_t round = 7; mapped && round < 9; ++round) {
      gs_indices_begin(t);
      memcpy(mapped, gs_indices_words(t, round), GS_INDICES_FEW_BYTES);
      if (!coherent)
         p_glFlushMappedBufferRange(GL_COPY_READ_BUFFER, 0, GS_INDICES_FEW_BYTES);
      gs_indices_draw(t, 0, GS_INDICES_FEW, 0);
      gs_indices_copied(t, label, GS_INDICES_FEW, 1);
   }
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->indices);
   p_glDeleteBuffers(1, &buffer);
}

/* Vertices, then indices, in one buffer. The first index drawn is not the
 * buffer's first word, nor the first of its indices. */
static void
gs_indices_with_vertices(struct gs_indices *t)
{
   enum { SKIPPED = 30 };
   GLuint both;
   p_glGenBuffers(1, &both);
   p_glBindBuffer(GL_ARRAY_BUFFER, both);
   p_glBufferData(GL_ARRAY_BUFFER, GS_INDICES_BYTES * 2, NULL, GL_STATIC_DRAW);
   p_glBufferSubData(GL_ARRAY_BUFFER, GS_INDICES_BYTES, GS_INDICES_BYTES, gs_indices_words(t, 9));
   p_glBindBuffer(GL_COPY_READ_BUFFER, t->vertices);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_ARRAY_BUFFER, 0, 0, GS_INDICES_BYTES);
   const GLuint number = (GLuint)p_glGetAttribLocation(t->prog, "number");
   p_glVertexAttribIPointer(number, 1, GL_UNSIGNED_INT, 0, NULL);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, both);
   memmove(t->want, t->want + SKIPPED, GS_INDICES_FEW_BYTES);
   gs_indices_begin(t);
   gs_indices_draw(t, 0, GS_INDICES_FEW, GS_INDICES_COUNT + SKIPPED);
   gs_indices_copied(t, "in one buffer with the vertices", GS_INDICES_FEW, 1);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->indices);
   gs_indices_use(t, t->prog);
   p_glDeleteBuffers(1, &both);
}

/* Two indices more than whole triangles take, which end the buffer. */
static void
gs_indices_with_tail(struct gs_indices *t)
{
   enum { TAIL = 2 };
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_FEW_BYTES + TAIL * 4,
                  gs_indices_words(t, 16), GL_STATIC_DRAW);
   p_glUniform1i(t->first_pixel, 0);
   gs_indices_begin(t);
   p_glDrawElements(GL_TRIANGLES, GS_INDICES_FEW_COUNT + TAIL, GL_UNSIGNED_INT, NULL);
   gs_indices_copied(t, "with an unfinished triangle", GS_INDICES_FEW, 1);
   CHECK(!t->pixels[GS_INDICES_FEW][3], "gs indices: an unfinished triangle was drawn");
}

/* Another context's copy into the indices: recorded and not flushed, into a
 * buffer the GPU wrote and into one whose bytes the CPU knows; and published
 * with a fence. */
enum gs_indices_other { GS_OTHER_PENDING, GS_OTHER_PENDING_KNOWN, GS_OTHER_FENCED, GS_OTHERS };

static void
gs_indices_by_other_context(struct gs_indices *t, wink_context *original, wink_surface *surface)
{
   static const char *const labels[GS_OTHERS] = {
      "from another context", "from another context, known", "from another context, fenced"};
   wink_context *other = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "gs indices");
   if (!other)
      return;
   GLuint source, known;
   p_glGenBuffers(1, &source);
   p_glGenBuffers(1, &known);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, known);
   p_glBufferData(GL_COPY_WRITE_BUFFER, GS_INDICES_FEW_BYTES, gs_indices_words(t, 10), GL_STATIC_DRAW);
   for (unsigned i = 0; i < GS_OTHERS; ++i) {
      const GLuint indices = i == GS_OTHER_PENDING_KNOWN ? known : t->indices;
      GLsync fence = NULL;
      p_glBindBuffer(GL_COPY_READ_BUFFER, source);
      p_glBufferData(GL_COPY_READ_BUFFER, GS_INDICES_FEW_BYTES, gs_indices_words(t, 11 + i), GL_STATIC_DRAW);
      gs_indices_begin(t);
      wink_make_current(other, surface, surface);
      p_glBindBuffer(GL_COPY_READ_BUFFER, source);
      p_glBindBuffer(GL_COPY_WRITE_BUFFER, indices);
      p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, GS_INDICES_FEW_BYTES);
      if (i == GS_OTHER_FENCED) {
         fence = p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
         p_glFlush();
      }
      wink_make_current(original, surface, surface);
      if (fence) {
         p_glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
         p_glDeleteSync(fence);
      }
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
      gs_indices_draw(t, 0, GS_INDICES_FEW, 0);
      gs_indices_copied(t, labels[i], GS_INDICES_FEW, 1);
   }
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->indices);
   p_glDeleteBuffers(1, &source);
   p_glDeleteBuffers(1, &known);
   wink_context_destroy(other);
}

/* Draws whose table is not a copy of the index buffer. */
static void
gs_indices_assembled(struct gs_indices *t)
{
   enum { BIAS = 40 };
   /* Twice what the draw takes, so that as many whole words are there too. */
   uint16_t halves[GS_INDICES_FEW_COUNT * 2];
   for (unsigned i = 0; i < GS_INDICES_FEW_COUNT * 2; ++i)
      t->want[i] = halves[i] = (uint16_t)(i * 7919u);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(halves), halves, GL_STATIC_DRAW);
   p_glUniform1i(t->first_pixel, 0);
   gs_indices_begin(t);
   p_glDrawElements(GL_TRIANGLES, GS_INDICES_FEW_COUNT, GL_UNSIGNED_SHORT, NULL);
   gs_indices_built(t, "16 bits wide", GS_INDICES_FEW);

   for (unsigned i = 0; i < GS_INDICES_FEW_COUNT; ++i) {
      t->words[i] = (i * 7919u) % (GS_INDICES_COUNT - BIAS);
      t->want[i] = t->words[i] + BIAS;
   }
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_FEW_BYTES, t->words, GL_STATIC_DRAW);
   gs_indices_begin(t);
   p_glDrawElementsBaseVertex(GL_TRIANGLES, GS_INDICES_FEW_COUNT, GL_UNSIGNED_INT, NULL, BIAS);
   gs_indices_built(t, "with a base vertex", GS_INDICES_FEW);

   for (unsigned p = 0; p < GS_INDICES_FEW; ++p) {
      const unsigned odd = p & 1;   /* swaps the first two, and keeps the winding */
      t->want[p * 3] = t->words[p + odd];
      t->want[p * 3 + 1] = t->words[p + 1 - odd];
      t->want[p * 3 + 2] = t->words[p + 2];
   }
   gs_indices_begin(t);
   p_glDrawElements(GL_TRIANGLE_STRIP, GS_INDICES_FEW + 2, GL_UNSIGNED_INT, NULL);
   gs_indices_built(t, "of a strip", GS_INDICES_FEW);

   /* A list, but the driver takes this mode before it splits a draw. */
   enum { LINES = GS_INDICES_FEW_COUNT / 4 };
   const GLuint adjacency = gs_indices_program("#version 150\n", "lines_adjacency", "", "");
   gs_indices_use(t, adjacency);
   for (unsigned p = 0; p < LINES; ++p)
      memcpy(t->want + p * 3, t->words + p * 4, 3 * sizeof(uint32_t));
   p_glUniform1i(t->first_pixel, 0);
   gs_indices_begin(t);
   p_glDrawElements(GL_LINES_ADJACENCY, LINES * 4, GL_UNSIGNED_INT, NULL);
   gs_indices_built(t, "of lines with adjacency", LINES);
   gs_indices_use(t, t->prog);
   p_glDeleteProgram(adjacency);
}

/* A shader of the draw adds to the buffer the draw takes its indices from,
 * behind them, so a pass that runs twice shows. The geometry shader does in
 * every slice. A vertex shader's stores run ahead of the draw, in a pass that
 * reads the indices back. */
static void
gs_indices_beside_stores(struct gs_indices *t, GLenum stage)
{
   const bool by_vertex = stage == GL_VERTEX_SHADER;
   const char *label = by_vertex ? "beside a vertex shader's stores" : "beside a geometry shader's stores";
   GLint blocks = 0;
   p_glGetIntegerv(by_vertex ? GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS : GL_MAX_GEOMETRY_SHADER_STORAGE_BLOCKS,
                   &blocks);
   if (!blocks) {
      note("gs indices, %s: no storage blocks", label);
      return;
   }
   const GLuint prog = gs_indices_program(
      "#version 430\nlayout(std430, binding=0) buffer Data { uint words[]; };\n", "triangles",
      by_vertex ? "words[COUNT + number] += number * 3u + 1u;" : "",
      by_vertex ? "" : "words[COUNT + uint(gl_PrimitiveIDIn)] += id[0] * 3u + 1u;");
   memset(t->words, 0, sizeof(t->words));
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_BYTES * 2, NULL, GL_DYNAMIC_DRAW);
   p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_BYTES, GS_INDICES_BYTES, t->words);
   p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GS_INDICES_BYTES, gs_indices_words(t, 14));
   gs_indices_use(t, prog);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, t->indices);
   gs_indices_begin(t);
   t->readbacks += by_vertex;
   gs_indices_draw(t, 0, GS_INDICES_PRIMS, 0);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   gs_indices_copied(t, label, GS_INDICES_PRIMS, GS_INDICES_SLICES);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GS_INDICES_BYTES, t->words);
   CHECK(!memcmp(t->words, t->want, sizeof(t->want)), "gs indices, %s: the indices changed", label);
   p_glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_BYTES, GS_INDICES_BYTES, t->words);
   unsigned wrong = 0;
   for (unsigned i = 0; i < (by_vertex ? GS_INDICES_COUNT : GS_INDICES_PRIMS); ++i)
      wrong += t->words[i] != (by_vertex ? i : t->want[i * 3]) * 3u + 1u;
   CHECK(!wrong, "gs indices, %s: %u stores wrong", label, wrong);
   gs_indices_use(t, t->prog);
   p_glDeleteProgram(prog);
}

/* What the geometry shader emits goes to transform feedback as well, once. */
static void
gs_indices_with_feedback(struct gs_indices *t)
{
   enum { ROOM = GS_INDICES_FEW * 2, UNTOUCHED = 0x55555555 };
   const char *varying = "ids";
   uint32_t records[ROOM][4];
   GLuint buffer, queries[2], counts[2] = {0};
   static const GLenum counted[2] = {GL_PRIMITIVES_GENERATED, GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN};
   const GLuint prog = gs_indices_program("#version 150\n", "triangles", "", "");
   p_glTransformFeedbackVaryings(prog, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(prog);
   gs_indices_use(t, prog);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, GS_INDICES_FEW_BYTES, gs_indices_words(t, 17), GL_STATIC_DRAW);
   memset(records, UNTOUCHED & 0xff, sizeof(records));
   p_glGenBuffers(1, &buffer);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
   p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(records), records, GL_STATIC_DRAW);
   p_glGenQueries(2, queries);
   gs_indices_begin(t);
   for (unsigned i = 0; i < 2; ++i)
      p_glBeginQuery(counted[i], queries[i]);
   p_glBeginTransformFeedback(GL_POINTS);
   gs_indices_draw(t, 0, GS_INDICES_FEW, 0);
   p_glEndTransformFeedback();
   for (unsigned i = 0; i < 2; ++i)
      p_glEndQuery(counted[i]);
   /* The driver reads the count of what was emitted. */
   t->readbacks = gex_wgpu_readbacks;
   gs_indices_copied(t, "with feedback", GS_INDICES_FEW, 1);
   for (unsigned i = 0; i < 2; ++i)
      p_glGetQueryObjectuiv(queries[i], GL_QUERY_RESULT, &counts[i]);
   CHECK(counts[0] == GS_INDICES_FEW && counts[1] == GS_INDICES_FEW,
         "gs indices, with feedback: %u primitives and %u recorded, wanted %u", counts[0], counts[1],
         GS_INDICES_FEW);
   p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(records), records);
   unsigned wrong = 0;
   for (unsigned p = 0; p < ROOM; ++p) {
      const uint32_t *ids = t->want + p * 3;
      const uint32_t recorded[4] = {ids[0], ids[1], ids[2], 1};
      const uint32_t untouched[4] = {UNTOUCHED, UNTOUCHED, UNTOUCHED, UNTOUCHED};
      wrong += memcmp(records[p], p < GS_INDICES_FEW ? recorded : untouched, sizeof(untouched)) != 0;
   }
   CHECK(!wrong, "gs indices, with feedback: %u records wrong", wrong);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteQueries(2, queries);
   gs_indices_use(t, t->prog);
   p_glDeleteProgram(prog);
}

/* Two instances of two lines with a restart between them, past the first
 * index: a table for what comes before the restart, and one for the rest. */
static void
gs_indices_instanced(struct gs_indices *t)
{
   static const uint32_t indices[] = {9, 2, 3, UINT32_MAX, 4, 5};
   static const uint32_t want[] = {2, 3, 0, 4, 5, 0, 2, 3, 1, 4, 5, 1};
   const GLuint prog = link_gs_shaders(
      gs_indices_compile(GL_VERTEX_SHADER, "#version 150\n",
         "in uint number; flat out uvec2 id;\n"
         "void main() { id = uvec2(number, gl_InstanceID); gl_Position = vec4(0, 0, 0, 1); }\n"),
      gs_indices_compile(GL_GEOMETRY_SHADER, "#version 150\n",
         "layout(lines) in; layout(points, max_vertices=1) out;\n"
         "flat in uvec2 id[]; flat out uvec4 ids;\n"
         "void main() {\n"
         "  ids = uvec4(id[0].x, id[1].x, id[0].y, id[0].y == id[1].y);\n"
         "  vec2 at = vec2(int(id[0].y) * 2 + gl_PrimitiveIDIn, 0) + 0.5;\n"
         "  gl_Position = vec4(at * 2.0 / vec2(WIDTH, HEIGHT) - 1.0, 0, 1); gl_PointSize = 1.0;\n"
         "  EmitVertex(); EndPrimitive();\n"
         "}\n"),
      compile(GL_FRAGMENT_SHADER,
         "#version 150\nflat in uvec4 ids; out uvec4 color; void main() { color = ids; }\n"),
      "gs indices, instanced");
   gs_indices_use(t, prog);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
   memcpy(t->want, want, sizeof(want));
   p_glEnable(GL_PRIMITIVE_RESTART);
   p_glPrimitiveRestartIndex(UINT32_MAX);
   gs_indices_begin(t);
   p_glDrawElementsInstanced(GL_LINES, 5, GL_UNSIGNED_INT, (const void *)sizeof(uint32_t), 2);
   p_glDisable(GL_PRIMITIVE_RESTART);
   gs_indices_copied(t, "of two instances with a restart", 4, 2);
   gs_indices_use(t, t->prog);
   p_glDeleteProgram(prog);
}

/* A target whose view reads its bytes as another format is drawn through a
 * scratch texture. A draw that emits nothing has to leave what was uploaded
 * before it, with such a target and with an ordinary one, and neither may make
 * the CPU read indices or triangles. */
static void
gs_indices_scratch_target(void)
{
   enum { SIDE = 4, TEXELS = SIDE * SIDE };
   static const struct {
      const char *label;
      GLenum texture, view;
      uint32_t word;
   } targets[] = {
      {"ordinary target", GL_RGBA8, GL_RGBA8, 0xffffffff},
      {"scratch target", GL_R32UI, GL_RGBA8, 0xffffffff},
      /* Both halves are -1, and so is 0x8001. */
      {"scratch target, signed", GL_R32UI, GL_RG16_SNORM, 0x80008000},
   };
   static const uint32_t indices[2] = {0, 1};
   uint32_t sent[TEXELS], got[TEXELS];
   const GLuint prog = link_gs_program(
      "#version 150\nflat out int id; void main() { id = gl_VertexID; gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 410\nlayout(points) in; layout(triangle_strip, max_vertices=3) out; flat in int id[];\n"
      "void main() {\n"
      "  if (id[0] == 0) return;\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_ViewportIndex = 0;\n"
      "    gl_Position = vec4(vec2((i << 1) & 2, i & 2) * 2.0 - 1.0, 0, 1); EmitVertex();\n"
      "  }\n"
      "  EndPrimitive();\n"
      "}\n",
      "#version 150\nout vec4 color; void main() { color = vec4(0); }\n", "gs indices, scratch");
   GLuint vao, ebo, textures[2], fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &ebo);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, SIDE, SIDE);
   p_glUseProgram(prog);
   for (unsigned k = 0; k < sizeof(targets) / sizeof(targets[0]); ++k) {
      const char *label = targets[k].label;
      const bool words = targets[k].texture == GL_R32UI;
      for (unsigned i = 0; i < TEXELS; ++i)
         sent[i] = targets[k].word;
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, targets[k].texture, SIDE, SIDE);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], targets[k].view, 0, 1, 0, 1);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
      p_glDrawArrays(GL_POINTS, 1, 1);
      p_glFinish();
      const GLenum format = words ? GL_RED_INTEGER : GL_RGBA;
      const GLenum type = words ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE;
      gs_routes_begin();
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, format, type, sent);
      const uint64_t copied = gex_wgpu_gs_tables_copied, built = gex_wgpu_gs_tables_built;
      p_glDrawElements(GL_POINTS, 1, GL_UNSIGNED_INT, NULL);
      gs_routes_expect(label, GS_PULLED, 1);
      const unsigned were_copied = (unsigned)(gex_wgpu_gs_tables_copied - copied);
      const unsigned were_built = (unsigned)(gex_wgpu_gs_tables_built - built);
      CHECK(were_copied == 1 && !were_built,
            "gs indices, %s: %u tables copied and %u built", label, were_copied, were_built);
      p_glGetTexImage(GL_TEXTURE_2D, 0, format, type, got);
      CHECK(!memcmp(got, sent, sizeof(got)), "gs indices, %s: an empty draw left 0x%08x", label, got[0]);
      p_glDrawElements(GL_POINTS, 1, GL_UNSIGNED_INT, (const void *)sizeof(uint32_t));
      p_glGetTexImage(GL_TEXTURE_2D, 0, format, type, got);
      CHECK(!got[0] && !got[TEXELS - 1], "gs indices, %s: a draw left 0x%08x", label, got[0]);

      /* Nor does a draw without indices, which has no table. */
      gs_routes_begin();
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, format, type, sent);
      p_glDrawArrays(GL_POINTS, 0, 1);
      gs_routes_expect(label, GS_PULLED, 1);
      p_glGetTexImage(GL_TEXTURE_2D, 0, format, type, got);
      CHECK(!memcmp(got, sent, sizeof(got)), "gs routes, %s: an empty draw left 0x%08x", label, got[0]);
      p_glDrawArrays(GL_POINTS, 1, 1);
      p_glGetTexImage(GL_TEXTURE_2D, 0, format, type, got);
      CHECK(!got[0] && !got[TEXELS - 1], "gs routes, %s: a draw left 0x%08x", label, got[0]);
      CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "gs indices, %s: context failed", label);
      p_glDeleteTextures(2, textures);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(1, &ebo);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glViewport(0, 0, W, H);
}

/* A context that never copies inside a batch: the driver builds the tables. */
static void
gs_indices_refused(wink_context *original, wink_surface *surface)
{
   wink_setenv("GEX_WGPU_NO_COPY_INBATCH", "1");
   wink_context *other = shared_context_flags(original, 0, "gs indices, refused");
   wink_setenv("GEX_WGPU_NO_COPY_INBATCH", NULL);
   if (!other)
      return;
   wink_make_current(other, surface, surface);
   struct gs_indices *t = gs_indices_new();
   if (t) {
      t->refused = true;
      gs_indices_by_writer(t);
      gs_indices_with_vertices(t);
      gs_indices_with_tail(t);
      gs_indices_instanced(t);
      gs_indices_with_feedback(t);
      if (offers_shader_images())
         gs_indices_beside_stores(t, GL_GEOMETRY_SHADER);
      gs_indices_free(t);
   }
   wink_make_current(original, surface, surface);
   wink_context_destroy(other);
}

static void
gs_indices(wink_context *ctx, wink_surface *surface)
{
   struct gs_indices *t = gs_indices_new();
   if (!t)
      return;
   gs_indices_by_writer(t);
   gs_indices_between_draws(t);
   gs_indices_staged(t);
   gs_indices_mapped(t, true);
   gs_indices_mapped(t, false);
   gs_indices_with_vertices(t);
   /* While the GPU wrote the indices last. */
   gs_indices_by_other_context(t, ctx, surface);
   gs_indices_with_tail(t);
   gs_indices_instanced(t);
   gs_indices_with_feedback(t);
   gs_indices_assembled(t);
   if (offers_shader_images()) {
      gs_indices_beside_stores(t, GL_VERTEX_SHADER);
      gs_indices_beside_stores(t, GL_GEOMETRY_SHADER);
   }
   gs_indices_free(t);
   if (offers_shader_images())
      gs_indices_scratch_target();
   gs_indices_refused(ctx, surface);
}

/* A geometry shader sends each triangle to one of sixteen viewports. The
 * driver has two ways to do that, and both have to paint the same picture: the
 * vertex shader picks each viewport's triangles out of the list, or the CPU
 * reads the list back and sorts it. An occlusion query makes it sort. */
enum {
   GS_VIEWPORTS = 16,
   GS_VIEWPORTS_SIDE = 256,
   GS_VIEWPORTS_TEXELS = GS_VIEWPORTS_SIDE * GS_VIEWPORTS_SIDE,
   GS_VIEWPORTS_POINTS = 600,
};
struct gs_viewports_point {
   float box[4];
   GLuint viewport, corners;
};

struct gs_viewports {
   GLuint prog, vao, points, fbo, color, depth;
   uint32_t pixels[2][GS_VIEWPORTS_TEXELS];
};

/* What a program does besides. */
struct gs_viewports_source {
   const char *gs_declares, *gs_corner, *fs_declares, *fs_color, *fs_begin, *fs_end;
};

struct gs_viewports_text {
   const char *vs;
   char gs[3072], fs[2048];
};

static void
gs_viewports_write(struct gs_viewports_text *text, const char *input, struct gs_viewports_source s)
{
   text->vs = "#version 450 core\n"
      "layout(location=0) in vec4 box; layout(location=1) in uvec2 what;\n"
      "out gl_PerVertex { vec4 gl_Position; }; out vec4 sides; flat out uvec2 plan;\n"
      "void main() { sides = box; plan = what; gl_Position = vec4(0, 0, 0, 1); }\n";
   snprintf(text->gs, sizeof(text->gs), "#version 450 core\n"
            "layout(%s) in; layout(triangle_strip, max_vertices=6) out;\n"
            "in vec4 sides[]; flat in uvec2 plan[]; flat out vec4 tone; out vec4 ramp;\n%s\n"
            "void corner(int i, uint viewport) {\n"
            "  vec2 at = mix(sides[0].xy, sides[0].zw, vec2(i & 1, i >> 1));\n"
            "  gl_Position = vec4(at, 0.3 * float(i) - 0.4, 1) * (1.0 + 0.25 * float(i));\n"
            "  tone = 0.5 * vec4(i == 0, i == 1, i == 2, 1) +\n"
            "         0.5 * fract(float(gl_PrimitiveIDIn) * vec4(0.37, 0.61, 0.83, 0.29));\n"
            "  ramp = vec4(at * 0.5 + 0.5, 0.25 * float(i), 0.3 * float(i));\n"
            "  gl_ViewportIndex = int(viewport);\n  %s\n  EmitVertex();\n"
            "}\n"
            "void main() {\n"
            "  for (int i = 0; i < int(plan[0].y); ++i) corner(i, plan[0].x);\n"
            "  EndPrimitive();\n"
            "  for (int i = 0; plan[0].y == 3u && i < 3; ++i) corner(3 - i, plan[0].x + 5u);\n"
            "  EndPrimitive();\n"
            "}\n", input, s.gs_declares ? s.gs_declares : "", s.gs_corner ? s.gs_corner : "");
   snprintf(text->fs, sizeof(text->fs), "#version 450 core\n%s\n"
            "flat in vec4 tone; in vec4 ramp; layout(location=0) %s vec4 color;\n"
            "void main() {\n  %s\n"
            "  vec3 c = tone.rgb * (0.5 + 0.5 * ramp.rgb);\n"
            "  if (!gl_FrontFacing) c = c.gbr;\n"
            "  color = vec4(c + 0.2 * fract(gl_FragCoord.xyz / vec3(16, 16, 1)), 0.25 + 0.5 * ramp.a);\n  %s\n"
            "}\n", s.fs_declares ? s.fs_declares : "",
            s.fs_color ? s.fs_color : "out", s.fs_begin ? s.fs_begin : "",
            s.fs_end ? s.fs_end : "");
}

static GLuint
gs_viewports_program(const char *input, struct gs_viewports_source s)
{
   struct gs_viewports_text text;
   gs_viewports_write(&text, input, s);
   return link_gs_program(text.vs, text.gs, text.fs, "gs viewports");
}

/* Of a hundred points, ten emit nothing, ten a line's corners, which make no
 * triangle, twenty one triangle here and one elsewhere, and the rest a box. */
static GLuint
gs_viewports_corners(float share)
{
   if (share < 0.1f)
      return 0;
   if (share < 0.2f)
      return 2;
   return share < 0.4f ? 3 : 4;
}

/* Boxes of every size. Most draw two triangles, some one here and one in
 * another viewport, some nothing, and some name a viewport there is not. */
static void
gs_viewports_scatter(int only)
{
   struct gs_viewports_point points[GS_VIEWPORTS_POINTS];
   uint32_t seed = 7;
   for (unsigned i = 0; i < GS_VIEWPORTS_POINTS; ++i) {
      float next[6];
      for (unsigned k = 0; k < 6; ++k) {
         seed = seed * 1664525u + 1013904223u;
         next[k] = (float)(seed >> 8) / 16777216.0f;
      }
      const float x = next[0] * 2 - 1, y = next[1] * 2 - 1;
      points[i] = (struct gs_viewports_point){
         {x, y, x + next[2] - 0.5f, y + next[3] - 0.5f},
         only < 0 ? (GLuint)(next[4] * (GS_VIEWPORTS + 2)) : (GLuint)only,
         gs_viewports_corners(next[5])};
   }
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(points), points, GL_STATIC_DRAW);
}

/* Each of another shape, inside the target, over its neighbours. */
static void
gs_viewports_place(void)
{
   GLfloat rects[GS_VIEWPORTS][4];
   for (unsigned v = 0; v < GS_VIEWPORTS; ++v) {
      const GLfloat rect[4] = {(GLfloat)(v % 4 * 56), (GLfloat)(v / 4 * 56),
                               40.0f + 3 * v, 88.0f - 3 * v};
      memcpy(rects[v], rect, sizeof(rect));
   }
   p_glViewportArrayv(0, GS_VIEWPORTS, rects[0]);
}

static struct gs_viewports *
gs_viewports_new(void)
{
   struct gs_viewports *t = calloc(1, sizeof(*t));
   CHECK(t != NULL, "gs viewports: no memory");
   if (!t)
      return NULL;
   t->prog = gs_viewports_program("points", (struct gs_viewports_source){0});
   p_glGenVertexArrays(1, &t->vao);
   p_glBindVertexArray(t->vao);
   p_glGenBuffers(1, &t->points);
   p_glBindBuffer(GL_ARRAY_BUFFER, t->points);
   gs_viewports_scatter(-1);
   p_glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(struct gs_viewports_point), NULL);
   p_glVertexAttribIPointer(1, 2, GL_UNSIGNED_INT, sizeof(struct gs_viewports_point),
                            (const void *)offsetof(struct gs_viewports_point, viewport));
   p_glEnableVertexAttribArray(0);
   p_glEnableVertexAttribArray(1);
   p_glGenTextures(1, &t->color);
   p_glBindTexture(GL_TEXTURE_2D, t->color);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE);
   p_glGenTextures(1, &t->depth);
   p_glBindTexture(GL_TEXTURE_2D, t->depth);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH24_STENCIL8, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glGenFramebuffers(1, &t->fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t->depth, 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "gs viewports: framebuffer incomplete");
   p_glClearColor(0, 0, 0, 0);
   gs_viewports_place();
   p_glUseProgram(t->prog);
   return t;
}

static void
gs_viewports_free(struct gs_viewports *t)
{
   p_glUseProgram(0);
   p_glDeleteProgram(t->prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &t->vao);
   p_glBindBuffer(GL_ARRAY_BUFFER, 0);
   p_glDeleteBuffers(1, &t->points);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &t->fbo);
   p_glDeleteTextures(1, &t->color);
   p_glDeleteTextures(1, &t->depth);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "gs viewports: context failed");
   free(t);
}

static void
gs_viewports_begin(void)
{
   const GLboolean scissored = p_glIsEnabled(GL_SCISSOR_TEST);
   p_glDisable(GL_SCISSOR_TEST);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   if (scissored)
      p_glEnable(GL_SCISSOR_TEST);
   gs_routes_begin();
}

static void
gs_viewports_read(uint32_t *pixels)
{
   p_glReadPixels(0, 0, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

static void
gs_viewports_same(struct gs_viewports *t, const char *label)
{
   unsigned different = 0, painted = 0, at = 0;
   for (unsigned i = 0; i < GS_VIEWPORTS_TEXELS; ++i) {
      painted += t->pixels[1][i] != 0;
      if (t->pixels[0][i] != t->pixels[1][i] && !different++)
         at = i;
   }
   CHECK(!different, "gs viewports, %s: %u pixels differ, the first at %u,%u: 0x%08x, sorted 0x%08x",
         label, different, at % GS_VIEWPORTS_SIDE, at / GS_VIEWPORTS_SIDE, t->pixels[0][at],
         t->pixels[1][at]);
   CHECK(painted > 1000, "gs viewports, %s: only %u pixels painted", label, painted);
}

/* Draws both ways into the bound framebuffer and compares. */
static void
gs_viewports_compare(struct gs_viewports *t, const char *label)
{
   GLuint query;
   p_glGenQueries(1, &query);
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, query);
      p_glDrawArrays(GL_POINTS, 0, GS_VIEWPORTS_POINTS);
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      gs_routes_expect(label, sorted ? GS_SORTED : GS_PULLED, 1);
      gs_viewports_read(t->pixels[sorted]);
   }
   gs_viewports_same(t, label);
   p_glDeleteQueries(1, &query);
}

/* The colour a flat input takes depends on which corner is the first one. Both
 * conventions in turn, with every pipeline built already the second time. */
static void
gs_viewports_provoking(struct gs_viewports *t)
{
   static const GLenum conventions[] = {GL_LAST_VERTEX_CONVENTION, GL_FIRST_VERTEX_CONVENTION};
   const GLuint prog = link_gs_program("#version 450 core\nvoid main() { gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 450 core\nlayout(points) in; layout(triangle_strip, max_vertices=3) out;\n"
      "flat out vec4 tone;\n"
      "void main() {\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_Position = vec4(vec2((i << 1) & 2, i & 2) * 2.0 - 1.0, 0, 1);\n"
      "    tone = vec4(i == 0, i == 1, i == 2, 1); gl_ViewportIndex = 3; EmitVertex();\n"
      "  }\n"
      "  EndPrimitive();\n"
      "}\n",
      "#version 450 core\nflat in vec4 tone; out vec4 color; void main() { color = tone; }\n",
      "gs viewports, corners");
   const GLuint plain = link_program("#version 450 core\nflat out vec4 tone;\n"
      "void main() {\n"
      "  gl_Position = vec4(vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0, 0, 1);\n"
      "  tone = vec4(gl_VertexID == 0, gl_VertexID == 1, gl_VertexID == 2, 1);\n"
      "}\n",
      "#version 450 core\nflat in vec4 tone; out vec4 color; void main() { color = tone; }\n",
      "gs viewports, plain corners");
   GLuint query;
   p_glGenQueries(1, &query);
   for (unsigned i = 0; i < 8; ++i) {
      const bool first = i & 1, sorted = i & 2;
      uint8_t px[4];
      p_glProvokingVertex(conventions[first]);
      p_glUseProgram(prog);
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, query);
      p_glDrawArrays(GL_POINTS, 0, 1);
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      gs_routes_expect("corners", sorted ? GS_SORTED : GS_PULLED, 1);
      p_glReadPixels(190, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(near(px, first ? 255 : 0, 0, first ? 0 : 255),
            "gs viewports, corners: %s convention, %s: %u,%u,%u", first ? "first" : "last",
            sorted ? "sorted" : "pulled", px[0], px[1], px[2]);
      /* The draw after it has its own corners turned. */
      p_glUseProgram(plain);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(near(px, first ? 255 : 0, 0, first ? 0 : 255),
            "gs viewports, corners: a plain draw in the %s convention: %u,%u,%u",
            first ? "first" : "last", px[0], px[1], px[2]);
   }
   p_glProvokingVertex(GL_LAST_VERTEX_CONVENTION);
   p_glDeleteQueries(1, &query);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
   p_glDeleteProgram(plain);
}

static void
gs_viewports_scissors(struct gs_viewports *t)
{
   GLint boxes[GS_VIEWPORTS][4];
   for (int v = 0; v < GS_VIEWPORTS; ++v) {
      /* Some cut their viewport, some reach past the target, some are empty. */
      const GLint box[4] = {v % 4 * 56 + 7, v / 4 * 56 + 5, v % 5 == 1 ? 0 : 30 + 2 * v, v % 3 ? 40 : 400};
      memcpy(boxes[v], box, sizeof(box));
   }
   p_glScissorArrayv(0, GS_VIEWPORTS, boxes[0]);
   p_glEnable(GL_SCISSOR_TEST);
   gs_viewports_compare(t, "scissors");
   p_glDisable(GL_SCISSOR_TEST);
}

static void
gs_viewports_depths(struct gs_viewports *t)
{
   GLdouble ranges[GS_VIEWPORTS][2];
   for (int v = 0; v < GS_VIEWPORTS; ++v) {
      ranges[v][0] = v % 4 * 0.1;
      ranges[v][1] = v == 9 ? 0.1 : 1.0 - v * 0.03;
   }
   p_glEnable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LEQUAL);
   p_glDepthRangeArrayv(0, GS_VIEWPORTS, ranges[0]);
   gs_viewports_compare(t, "depth ranges");
   p_glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
   gs_viewports_compare(t, "depth from zero to one");
   p_glClipControl(GL_UPPER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
   gs_viewports_compare(t, "from the upper left");
   p_glClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
   p_glDepthFunc(GL_LESS);
   p_glDisable(GL_DEPTH_TEST);
   p_glDepthRange(0, 1);
}

/* The state is just past what the vertex shader can serve. */
static void
gs_viewports_refuses(const char *reason)
{
   gs_viewports_begin();
   p_glDrawArrays(GL_POINTS, 0, GS_VIEWPORTS_POINTS);
   gs_routes_expect(reason, reason, 1);
}

static void
gs_viewports_faces(struct gs_viewports *t)
{
   p_glEnable(GL_CULL_FACE);
   gs_viewports_compare(t, "without back faces");
   p_glCullFace(GL_FRONT);
   gs_viewports_compare(t, "without front faces");
   p_glCullFace(GL_FRONT_AND_BACK);
   gs_viewports_refuses("culled");
   p_glCullFace(GL_BACK);
   p_glDisable(GL_CULL_FACE);
   p_glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
   gs_viewports_refuses("unfilled");
   p_glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

   p_glEnable(GL_STENCIL_TEST);
   p_glStencilFunc(GL_EQUAL, 0, 0xff);
   p_glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR);
   p_glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_KEEP);
   gs_viewports_compare(t, "stencil operations by face");
   p_glStencilFuncSeparate(GL_BACK, GL_EQUAL, 0, 0x7f);
   gs_viewports_refuses("stencil faces");
   p_glStencilFunc(GL_ALWAYS, 0, ~0u);
   p_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
   p_glDisable(GL_STENCIL_TEST);
}

static void
gs_viewports_targets(struct gs_viewports *t)
{
   p_glEnable(GL_BLEND);
   p_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   gs_viewports_compare(t, "blending");
   p_glDisable(GL_BLEND);
   p_glEnable(GL_COLOR_LOGIC_OP);
   gs_viewports_compare(t, "logic operation copy");
   p_glLogicOp(GL_XOR);
   gs_viewports_refuses("logic op");
   p_glLogicOp(GL_COPY);
   p_glDisable(GL_COLOR_LOGIC_OP);
   p_glEnable(GL_RASTERIZER_DISCARD);
   gs_viewports_refuses("discard");
   p_glDisable(GL_RASTERIZER_DISCARD);

   GLuint texture, fbo;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, texture);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE, GL_TRUE);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, texture, 0);
   GLuint query;
   p_glGenQueries(1, &query);
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_ANY_SAMPLES_PASSED, query);
      p_glDrawArrays(GL_POINTS, 0, GS_VIEWPORTS_POINTS);
      if (sorted)
         p_glEndQuery(GL_ANY_SAMPLES_PASSED);
      gs_routes_expect("four samples", sorted ? GS_SORTED : GS_PULLED, 1);
      p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
      p_glBlitFramebuffer(0, 0, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE, 0, 0, GS_VIEWPORTS_SIDE,
                          GS_VIEWPORTS_SIDE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
      gs_viewports_read(t->pixels[sorted]);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   }
   gs_viewports_same(t, "four samples");
   p_glDeleteQueries(1, &query);
   p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &texture);
}

/* A viewport the shader never picks counts as well: only the GPU knows. */
static void
gs_viewports_rects(struct gs_viewports *t)
{
   gs_viewports_scatter(15);
   gs_viewports_compare(t, "only the last viewport");
   gs_viewports_scatter(2);
   p_glViewportIndexedf(15, 0, 0, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE);
   gs_viewports_compare(t, "a viewport of the target's size");
   p_glViewportIndexedf(15, 1, 0, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE);
   gs_viewports_refuses("viewport outside");
   p_glViewportIndexedf(15, -40, 0, 0, GS_VIEWPORTS_SIDE);
   gs_viewports_compare(t, "an empty viewport outside");
   gs_viewports_place();
   p_glDepthRangeIndexed(15, 0.5, 0.5);
   gs_viewports_compare(t, "a depth range of nothing");
   p_glDepthRangeIndexed(15, 0.5, 0.4);
   gs_viewports_refuses("depth reversed");
   p_glDepthRange(0, 1);
   gs_viewports_scatter(-1);
}

static void
gs_viewports_with(struct gs_viewports *t, struct gs_viewports_source source, const char *label,
                  const char *reason)
{
   const GLuint prog = gs_viewports_program("points", source);
   p_glUseProgram(prog);
   if (reason)
      gs_viewports_refuses(reason);
   else
      gs_viewports_compare(t, label);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
}

/* The stages in a program each, which keeps an input that none of them writes. */
static void
gs_viewports_separate(struct gs_viewports *t, struct gs_viewports_source source, const char *reason)
{
   static const GLenum types[3] = {GL_VERTEX_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
   static const GLbitfield bits[3] = {GL_VERTEX_SHADER_BIT, GL_GEOMETRY_SHADER_BIT, GL_FRAGMENT_SHADER_BIT};
   struct gs_viewports_text text;
   gs_viewports_write(&text, "points", source);
   const char *const sources[3] = {text.vs, text.gs, text.fs};
   GLuint pipeline, programs[3];
   p_glGenProgramPipelines(1, &pipeline);
   for (unsigned i = 0; i < 3; ++i) {
      GLint linked = 0;
      programs[i] = p_glCreateShaderProgramv(types[i], 1, &sources[i]);
      p_glGetProgramiv(programs[i], GL_LINK_STATUS, &linked);
      CHECK(linked, "gs viewports, separate stages: stage %u", i);
      p_glUseProgramStages(pipeline, bits[i], programs[i]);
   }
   p_glUseProgram(0);
   p_glBindProgramPipeline(pipeline);
   gs_viewports_refuses(reason);
   p_glBindProgramPipeline(0);
   p_glDeleteProgramPipelines(1, &pipeline);
   for (unsigned i = 0; i < 3; ++i)
      p_glDeleteProgram(programs[i]);
   p_glUseProgram(t->prog);
}

static void
gs_viewports_shaders(struct gs_viewports *t)
{
   p_glEnable(GL_CLIP_DISTANCE0);
   p_glEnable(GL_CLIP_DISTANCE0 + 5);
   gs_viewports_with(t, (struct gs_viewports_source){
      .gs_declares = "out float gl_ClipDistance[6];",
      .gs_corner = "for (int d = 0; d < 6; ++d) gl_ClipDistance[d] = d < 5 ? 0.6 - at.x : at.y + 0.5;"},
      "clip distances", NULL);
   p_glDisable(GL_CLIP_DISTANCE0);
   p_glDisable(GL_CLIP_DISTANCE0 + 5);
   gs_viewports_with(t, (struct gs_viewports_source){
      .gs_declares = "out float gl_CullDistance[1];", .gs_corner = "gl_CullDistance[0] = at.x;"},
      NULL, "cull distance");
   /* The corner the geometry shader emitted first decides, in both conventions. */
   const struct gs_viewports_source corners = {
      .gs_corner = "gl_ViewportIndex = int(viewport) + i & 15;"};
   gs_viewports_with(t, corners, "a viewport for each corner", NULL);
   p_glProvokingVertex(GL_FIRST_VERTEX_CONVENTION);
   gs_viewports_with(t, corners, "a viewport for each corner, first convention", NULL);
   p_glProvokingVertex(GL_LAST_VERTEX_CONVENTION);
   gs_viewports_with(t, (struct gs_viewports_source){.gs_corner = "gl_Layer = 1;"},
                     "a layer without layers", NULL);
   gs_viewports_with(t, (struct gs_viewports_source){.gs_corner = "gl_PrimitiveID = gl_PrimitiveIDIn;"},
                     "a primitive number nobody reads", NULL);
   const struct gs_viewports_source number = {
      .gs_corner = "gl_PrimitiveID = gl_PrimitiveIDIn;",
      .fs_end = "color.r += float(gl_PrimitiveID & 7) / 16.0;"};
   gs_viewports_with(t, number, "a primitive number", NULL);
   gs_viewports_separate(t, (struct gs_viewports_source){.fs_end = number.fs_end}, "primitive id");

   GLuint other;
   p_glGenTextures(1, &other);
   p_glBindTexture(GL_TEXTURE_2D, other);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GS_VIEWPORTS_SIDE, GS_VIEWPORTS_SIDE);
   const struct gs_viewports_source samples = {
      .fs_declares = "layout(binding=0) uniform sampler2D picture;",
      .fs_end = "color += texelFetch(picture, ivec2(gl_FragCoord.xy), 0);"};
   gs_viewports_with(t, samples, "a texture that is no target", NULL);
   p_glBindTexture(GL_TEXTURE_2D, t->color);
   gs_viewports_with(t, samples, NULL, "sampled target");
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(1, &other);

   struct gs_viewports_source fetches = {
      .fs_declares = "#extension GL_EXT_shader_framebuffer_fetch : require", .fs_color = "inout"};
   gs_viewports_with(t, fetches, "a target nobody fetches", NULL);
   fetches.fs_begin = "vec4 before = color;";
   fetches.fs_end = "color += 0.5 * before;";
   gs_viewports_with(t, fetches, NULL, "fetch");

   /* The stores count what the depth test let through. */
   GLuint counter;
   const uint32_t zero = 0;
   p_glGenBuffers(1, &counter);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, counter);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero), &zero, GL_STATIC_DRAW);
   const struct gs_viewports_source early = {
      .fs_declares = "layout(early_fragment_tests) in;\n"
                     "layout(std430, binding=0) buffer Data { uint passed; };",
      .fs_end = "atomicAdd(passed, 1u);"};
   gs_viewports_with(t, early, "early tests without a test", NULL);
   p_glEnable(GL_DEPTH_TEST);
   gs_viewports_with(t, early, NULL, "early tests");
   p_glDisable(GL_DEPTH_TEST);
   p_glDeleteBuffers(1, &counter);
}

/* A pass keeps its viewport from one draw to the next, and a plain draw takes
 * viewport 0. */
static void
gs_viewports_between(struct gs_viewports *t, const char *label)
{
   const GLuint plain = link_program(
      "#version 450 core\nuniform int at;\n"
      "void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
      "  gl_Position = vec4((p + vec2(at % 16, at / 16)) / vec2(8, 16) - 1.0, 0, 1); }\n",
      "#version 450 core\nuniform int at; out vec4 color;\n"
      "void main() { color = vec4(at & 7, at >> 3 & 7, at >> 6, 7) / 7.0; }\n", "gs viewports, plain");
   GLuint query;
   p_glGenQueries(1, &query);
   const GLint at = p_glGetUniformLocation(plain, "at");
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, query);
      for (int i = 0; i < 260; ++i) {
         p_glUseProgram(plain);
         p_glUniform1i(at, i & 255);
         p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
         if (i % 86 != 85)
            continue;
         p_glUseProgram(t->prog);
         p_glDrawArrays(GL_POINTS, i, 40);
      }
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      gs_routes_expect(label, sorted ? GS_SORTED : GS_PULLED, 3);
      gs_viewports_read(t->pixels[sorted]);
   }
   gs_viewports_same(t, label);
   p_glDeleteProgram(plain);
   p_glDeleteQueries(1, &query);
}

/* The other ways to call for a draw. */
static void
gs_viewports_draws(struct gs_viewports *t)
{
   uint32_t order[GS_VIEWPORTS_POINTS * 2];
   for (unsigned i = 0; i < GS_VIEWPORTS_POINTS * 2; ++i)
      order[i] = i * 7 % GS_VIEWPORTS_POINTS;
   GLuint indices, query;
   p_glGenBuffers(1, &indices);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(order), order, GL_STATIC_DRAW);
   p_glGenQueries(1, &query);
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, query);
      p_glDrawElementsInstanced(GL_POINTS, 300, GL_UNSIGNED_INT, (const void *)400, 3);
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      gs_routes_expect("indexed instances", sorted ? GS_SORTED : GS_PULLED, 1);
      gs_viewports_read(t->pixels[sorted]);
   }
   gs_viewports_same(t, "indexed instances");
   p_glDeleteQueries(1, &query);

   gs_viewports_between(t, "between plain draws");
   p_glViewportIndexedf(0, 0, 0, 0, 0);
   gs_viewports_between(t, "between plain draws that show nothing");
   gs_viewports_place();

   /* Adjacency reaches the geometry shader before a draw is split up. */
   const GLuint adjacent = gs_viewports_program("lines_adjacency", (struct gs_viewports_source){0});
   p_glUseProgram(adjacent);
   gs_viewports_begin();
   p_glDrawArrays(GL_LINES_ADJACENCY, 0, GS_VIEWPORTS_POINTS);
   gs_routes_expect("unresolved", "unresolved", 1);
   const GLuint lines = gs_viewports_program("lines", (struct gs_viewports_source){0});
   p_glUseProgram(lines);
   gs_viewports_begin();
   p_glDrawArrays(GL_LINE_STRIP, 0, GS_VIEWPORTS_POINTS);
   gs_routes_expect("a strip of lines", GS_PULLED, 1);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(adjacent);
   p_glDeleteProgram(lines);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   p_glDeleteBuffers(1, &indices);
}

/* The passes ahead of the choice run once, whichever way the triangles go:
 * the stores, the feedback and the count of the primitives. */
static void
gs_viewports_feedback(struct gs_viewports *t)
{
   static const char *const varying = "place";
   enum { VERTICES = GS_VIEWPORTS_POINTS * 12, STRIDE = 16 };
   const uint32_t zero = 0;
   const GLuint prog = gs_viewports_program("points", (struct gs_viewports_source){
      .gs_declares = "layout(std430, binding=0) buffer Data { uint emitted; }; out vec4 place;",
      .gs_corner = "atomicAdd(emitted, 1u); place = vec4(at, i, viewport);"});
   p_glTransformFeedbackVaryings(prog, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(prog);
   GLuint buffers[2], queries[2];
   uint32_t emitted[2];
   GLuint generated[2];
   uint8_t *places[2] = {malloc(VERTICES * STRIDE), malloc(VERTICES * STRIDE)};
   p_glGenBuffers(2, buffers);
   p_glGenQueries(2, queries);
   p_glUseProgram(prog);
   for (unsigned sorted = 0; places[0] && places[1] && sorted < 2; ++sorted) {
      memset(places[sorted], 0xcd, VERTICES * STRIDE);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffers[0]);
      p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero), &zero, GL_STATIC_DRAW);
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
      p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, VERTICES * STRIDE, places[sorted], GL_STATIC_READ);
      gs_viewports_begin();
      p_glBeginQuery(GL_PRIMITIVES_GENERATED, queries[0]);
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, queries[1]);
      p_glBeginTransformFeedback(GL_TRIANGLES);
      p_glDrawArrays(GL_POINTS, 0, GS_VIEWPORTS_POINTS / 2);
      p_glDrawArrays(GL_POINTS, GS_VIEWPORTS_POINTS / 2, GS_VIEWPORTS_POINTS / 2);
      p_glEndTransformFeedback();
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      p_glEndQuery(GL_PRIMITIVES_GENERATED);
      gs_routes_expect("feedback", sorted ? GS_SORTED : GS_PULLED, 2);
      p_glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated[sorted]);
      p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, VERTICES * STRIDE, places[sorted]);
      p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(uint32_t), &emitted[sorted]);
      /* A plain draw after it finds the state as it was. */
      p_glUseProgram(t->prog);
      p_glDrawArrays(GL_POINTS, 0, 20);
      p_glUseProgram(prog);
      gs_viewports_read(t->pixels[sorted]);
   }
   /* What the points ask for, as gs_viewports_scatter makes them. */
   unsigned corners = 0, triangles = 0;
   struct gs_viewports_point points[GS_VIEWPORTS_POINTS];
   p_glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(points), points);
   for (unsigned i = 0; i < GS_VIEWPORTS_POINTS; ++i) {
      const unsigned c = points[i].corners;
      corners += c == 3 ? 6 : c;
      triangles += c == 0 || c == 2 ? 0 : 2;
   }
   for (unsigned sorted = 0; sorted < 2; ++sorted)
      CHECK(emitted[sorted] == corners && generated[sorted] == triangles,
            "gs viewports, feedback, %s: %u corners and %u triangles, wanted %u and %u",
            sorted ? "sorted" : "pulled", emitted[sorted], generated[sorted], corners, triangles);
   CHECK(places[0] && places[1] && !memcmp(places[0], places[1], VERTICES * STRIDE),
         "gs viewports, feedback: other vertices");
   gs_viewports_same(t, "feedback");
   p_glDeleteQueries(2, queries);
   p_glDeleteBuffers(2, buffers);
   free(places[0]);
   free(places[1]);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
}

/* A draw too long for one geometry pass. Its second half shows nothing, or its
 * first, and what the fragment shader stored has to survive that. */
static void
gs_viewports_slices(struct gs_viewports *t)
{
   enum { COUNT = 16384, SIDE = GS_VIEWPORTS_SIDE };
   static uint16_t stored[2][GS_VIEWPORTS_TEXELS];
   const GLuint prog = link_gs_program(
      "#version 450 core\nflat out int id; void main() { id = gl_VertexID; gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 450 core\nlayout(points) in; layout(triangle_strip, max_vertices=32) out;\n"
      "flat in int id[]; flat out vec4 tone[8]; uniform int half_shown;\n"
      "void main() {\n"
      "  if ((id[0] >= 8192) != (half_shown == 1) || id[0] % 32 != 5) return;\n"
      "  uvec2 at = uvec2(id[0] * 7, id[0] * 13) >> 5u & 63u;\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_Position = vec4((vec2(at) + vec2(i & 1, i >> 1) * 9.0) / 32.0 - 1.0, 0, 1);\n"
      "    for (int k = 0; k < 8; ++k) tone[k] = vec4(at, k, 63) / 63.0;\n"
      "    gl_ViewportIndex = id[0] / 32 & 15; EmitVertex();\n"
      "  }\n"
      "}\n",
      "#version 450 core\nflat in vec4 tone[8]; out vec4 color; layout(rg8, binding=0) uniform image2D marks;\n"
      "void main() {\n"
      "  color = vec4(tone[7].xyz, 1) + tone[0] * 0.1;\n"
      "  ivec2 at = ivec2(gl_FragCoord.xy);\n"
      "  imageStore(marks, at, max(imageLoad(marks, at), vec4(1, 0.5, 0, 0)));\n"
      "}\n",
      "gs viewports, slices");
   GLuint image, query;
   p_glGenQueries(1, &query);
   p_glGenTextures(1, &image);
   p_glBindTexture(GL_TEXTURE_2D, image);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG8, SIDE, SIDE);
   p_glBindImageTexture(0, image, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RG8);
   p_glUseProgram(prog);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
   for (int shown = 0; shown < 2; ++shown) {
      const char *label = shown ? "the second slice shows" : "the first slice shows";
      p_glUniform1i(p_glGetUniformLocation(prog, "half_shown"), shown);
      for (unsigned sorted = 0; sorted < 2; ++sorted) {
         memset(stored[sorted], 0x37, sizeof(stored[sorted]));
         p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, GL_RG, GL_UNSIGNED_BYTE, stored[sorted]);
         gs_viewports_begin();
         if (sorted)
            p_glBeginQuery(GL_SAMPLES_PASSED, query);
         p_glDrawArrays(GL_POINTS, 0, COUNT);
         if (sorted)
            p_glEndQuery(GL_SAMPLES_PASSED);
         gs_routes_expect(label, sorted ? GS_SORTED : GS_PULLED, 1);
         gs_viewports_read(t->pixels[sorted]);
         p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
         p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_UNSIGNED_BYTE, stored[sorted]);
      }
      gs_viewports_same(t, label);
      unsigned kept = 0, wrong = 0;
      for (unsigned i = 0; i < GS_VIEWPORTS_TEXELS; ++i) {
         kept += stored[0][i] == 0x3737;
         wrong += (stored[0][i] == 0x3737) != !t->pixels[0][i];
      }
      CHECK(kept && !wrong, "gs viewports, %s: %u stores do not match the pixels, %u kept", label,
            wrong, kept);
      CHECK(!memcmp(stored[0], stored[1], sizeof(stored[0])), "gs viewports, %s: other stores", label);
   }
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(1, &image);
   p_glDeleteQueries(1, &query);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
}

/* The pixels both ways, against what they have to be. */
static void
gs_viewports_exactly(struct gs_viewports *t, const char *label, const uint32_t *want, int slack)
{
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      const uint8_t *got = (const uint8_t *)t->pixels[sorted], *wanted = (const uint8_t *)want;
      unsigned wrong = 0, at = 0;
      for (unsigned i = 0; i < GS_VIEWPORTS_TEXELS * 4; ++i)
         if (abs(got[i] - wanted[i]) > slack && !wrong++)
            at = i / 4;
      CHECK(!wrong, "gs viewports, %s, %s: %u bytes wrong, the first at %u,%u: 0x%08x, wanted 0x%08x",
            label, sorted ? "sorted" : "pulled", wrong, at % GS_VIEWPORTS_SIDE,
            at / GS_VIEWPORTS_SIDE, t->pixels[sorted][at], want[at]);
   }
}

/* Two triangles in the same place in each of two viewports, and the viewports
 * overlap. Each has a channel of its own and hides half of what lies below, so
 * the four shares tell the order, and a lost triangle leaves its channel empty. */
static void
gs_viewports_order(struct gs_viewports *t)
{
   static uint32_t want[GS_VIEWPORTS_TEXELS];
   static const char label[] = "triangles over each other";
   const GLuint prog = link_gs_program(
      "#version 450 core\nflat out int id; void main() { id = gl_VertexID; gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 450 core\nlayout(points) in; layout(triangle_strip, max_vertices=3) out;\n"
      "flat in int id[]; flat out vec4 tone;\n"
      "void main() {\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_Position = vec4(vec2((i << 1) & 2, i & 2) * 2.0 - 1.0, 0, 1);\n"
      "    tone = vec4(equal(ivec4(id[0]), ivec4(0, 1, 2, 3)));\n"
      "    gl_ViewportIndex = id[0] >> 1; EmitVertex();\n"
      "  }\n"
      "}\n",
      "#version 450 core\nflat in vec4 tone; out vec4 color; void main() { color = tone; }\n",
      "gs viewports, order");
   for (unsigned i = 0; i < GS_VIEWPORTS_TEXELS; ++i) {
      const unsigned x = i % GS_VIEWPORTS_SIDE, y = i / GS_VIEWPORTS_SIDE;
      const bool first = x < 128, second = x >= 64 && x < 192;
      if (y >= 64 || (!first && !second))
         want[i] = 0;
      else if (!second)
         want[i] = 0x00008040;
      else
         want[i] = first ? 0x80402010 : 0x80400000;
   }
   GLuint query;
   p_glGenQueries(1, &query);
   p_glUseProgram(prog);
   p_glViewportIndexedf(0, 0, 0, 128, 64);
   p_glViewportIndexedf(1, 64, 0, 128, 64);
   p_glEnable(GL_BLEND);
   p_glBlendColor(0, 0, 0, 0.5f);
   p_glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
   for (unsigned sorted = 0; sorted < 2; ++sorted) {
      gs_viewports_begin();
      if (sorted)
         p_glBeginQuery(GL_SAMPLES_PASSED, query);
      p_glDrawArrays(GL_POINTS, 0, 4);
      if (sorted)
         p_glEndQuery(GL_SAMPLES_PASSED);
      gs_routes_expect(label, sorted ? GS_SORTED : GS_PULLED, 1);
      gs_viewports_read(t->pixels[sorted]);
   }
   gs_viewports_exactly(t, label, want, 2);
   p_glDisable(GL_BLEND);
   p_glBlendFunc(GL_ONE, GL_ZERO);
   gs_viewports_place();
   p_glDeleteQueries(1, &query);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
}

/* A triangle for each pixel of the target, which it adds its own number to. A
 * triangle that is lost, moved or drawn twice leaves another number there. */
struct gs_viewports_count {
   const char *label;
   GLsizei points, instances;
   GLsizei restart;                    /* before this index, or none */
   bool indexed;
};

static void
gs_viewports_draw_count(const struct gs_viewports_count *c)
{
   if (!c->indexed) {
      p_glDrawArraysInstanced(GL_POINTS, 0, c->points, c->instances);
      return;
   }
   uint32_t order[4096 + 1];
   GLsizei count = 0;
   for (GLsizei i = 0; i < c->points; ++i) {
      if (c->restart && i == c->restart)
         order[count++] = UINT32_MAX;
      order[count++] = i * 7 % c->points;
   }
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, count * sizeof(order[0]), order, GL_STATIC_DRAW);
   if (c->restart)
      p_glEnable(GL_PRIMITIVE_RESTART);
   p_glPrimitiveRestartIndex(UINT32_MAX);
   p_glDrawElementsInstanced(GL_POINTS, count, GL_UNSIGNED_INT, NULL, c->instances);
   p_glDisable(GL_PRIMITIVE_RESTART);
}

static void
gs_viewports_each(struct gs_viewports *t)
{
   static const struct gs_viewports_count counts[] = {
      {"a pixel each", GS_VIEWPORTS_TEXELS, 1},
      {"a pixel each, instances", 4096, 16},
      {"a pixel each, instances of one point", 1, GS_VIEWPORTS_TEXELS},
      {"a pixel each, indexed instances", 4096, 16, .indexed = true},
      {"a pixel each, instances with a restart", 4096, 16, .indexed = true, .restart = 1000},
   };
   enum { CELL = GS_VIEWPORTS_SIDE / 4 };
   static uint32_t want[GS_VIEWPORTS_TEXELS];
   const GLuint prog = link_gs_program(
      "#version 450 core\nuniform int points; flat out int id;\n"
      "void main() { id = gl_InstanceID * points + gl_VertexID; gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 450 core\nlayout(points) in; layout(triangle_strip, max_vertices=3) out;\n"
      "flat in int id[]; flat out vec4 tone;\n"
      "void main() {\n"
      "  vec2 pixel = vec2(id[0] >> 4 & 63, id[0] >> 10) + 0.1;\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_Position = vec4((pixel + vec2(i & 1, i >> 1) * 1.2) / 32.0 - 1.0, 0, 1);\n"
      "    tone = unpackUnorm4x8(uint(id[0]) + 1u);\n"
      "    gl_ViewportIndex = id[0] & 15; EmitVertex();\n"
      "  }\n"
      "}\n",
      "#version 450 core\nflat in vec4 tone; out vec4 color; void main() { color = tone; }\n",
      "gs viewports, a pixel each");
   for (unsigned v = 0; v < GS_VIEWPORTS; ++v)
      p_glViewportIndexedf(v, v % 4 * CELL, v / 4 * CELL, CELL, CELL);
   for (unsigned id = 0; id < GS_VIEWPORTS_TEXELS; ++id) {
      const unsigned v = id % GS_VIEWPORTS, cell = id / GS_VIEWPORTS;
      const unsigned x = v % 4 * CELL + cell % CELL, y = v / 4 * CELL + cell / CELL;
      want[y * GS_VIEWPORTS_SIDE + x] = id + 1;
   }
   GLuint indices, query;
   p_glGenBuffers(1, &indices);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
   p_glGenQueries(1, &query);
   p_glUseProgram(prog);
   p_glEnable(GL_BLEND);
   p_glBlendFunc(GL_ONE, GL_ONE);
   for (unsigned i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
      const struct gs_viewports_count *c = &counts[i];
      p_glUniform1i(p_glGetUniformLocation(prog, "points"), c->points);
      for (unsigned sorted = 0; sorted < 2; ++sorted) {
         gs_viewports_begin();
         if (sorted)
            p_glBeginQuery(GL_SAMPLES_PASSED, query);
         gs_viewports_draw_count(c);
         if (sorted)
            p_glEndQuery(GL_SAMPLES_PASSED);
         gs_routes_expect(c->label, sorted ? GS_SORTED : GS_PULLED, c->restart ? 2 : 1);
         gs_viewports_read(t->pixels[sorted]);
      }
      gs_viewports_exactly(t, c->label, want, 0);
   }
   p_glDisable(GL_BLEND);
   p_glBlendFunc(GL_ONE, GL_ZERO);
   gs_viewports_place();
   p_glDeleteQueries(1, &query);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   p_glDeleteBuffers(1, &indices);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
}

/* A draw that shows nothing writes nothing: not to the target, and not to an
 * image its fragment shader would have stored to. One that shows writes the
 * texels it stores to and no others. The driver keeps an image in one of three
 * ways, and copies two of them back whole after the pass. */
struct gs_viewports_image {
   const char *label;
   GLenum texture, image;
   const char *declares, *stores;      /* the fragment shader's */
};

/* How the bytes of a texture are moved. */
static GLenum
gs_viewports_channels(GLenum texture)
{
   if (texture == GL_RG8)
      return GL_RG;
   return texture == GL_R32F || texture == GL_R16 ? GL_RED : GL_RGBA;
}

static GLenum
gs_viewports_component(GLenum texture)
{
   if (texture == GL_R16)
      return GL_UNSIGNED_SHORT;
   return texture == GL_R32F ? GL_FLOAT : GL_UNSIGNED_BYTE;
}

static unsigned
gs_viewports_texel_bytes(GLenum texture)
{
   return texture == GL_RG8 || texture == GL_R16 ? 2 : 4;
}

enum { GS_UNSEEN_SIDE = 4, GS_UNSEEN_BYTES = GS_UNSEEN_SIDE * GS_UNSEEN_SIDE * 4 };

/* The bytes of the image that are not what its even and odd columns hold. */
static unsigned
gs_viewports_image_wrong(GLenum texture, uint8_t even, uint8_t odd)
{
   const unsigned texel = gs_viewports_texel_bytes(texture), size = GS_UNSEEN_SIDE * GS_UNSEEN_SIDE * texel;
   uint8_t want[GS_UNSEEN_BYTES], got[GS_UNSEEN_BYTES];
   unsigned wrong = 0;
   for (unsigned i = 0; i < size; ++i) {
      want[i] = i / texel % 2 ? odd : even;
      /* A read that writes nothing has to show. */
      got[i] = (uint8_t)~want[i];
   }
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glGetTexImage(GL_TEXTURE_2D, 0, gs_viewports_channels(texture), gs_viewports_component(texture), got);
   for (unsigned i = 0; i < size; ++i)
      wrong += got[i] != want[i];
   return wrong;
}

static void
gs_viewports_image_upload(GLenum texture)
{
   uint8_t upload[GS_UNSEEN_BYTES];
   memset(upload, 0x37, sizeof(upload));
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GS_UNSEEN_SIDE, GS_UNSEEN_SIDE,
                     gs_viewports_channels(texture), gs_viewports_component(texture), upload);
}

/* One point becomes a triangle over the viewport in the first uniform, or
 * nothing if that is negative. */
static GLuint
gs_viewports_image_program(const struct gs_viewports_image *image)
{
   char fs[700];
   snprintf(fs, sizeof(fs), "#version 450 core\n%s\nout vec4 color;\n"
            "layout(location=1) uniform int skipped;\n"
            "void main() {\n"
            "  ivec2 at = ivec2(gl_FragCoord.xy) & 3;\n"
            "  if ((at.x & skipped) == 0) %s\n"
            "  color = vec4(1);\n"
            "}\n",
            image->declares, image->stores);
   return link_gs_program(
      "#version 450 core\nvoid main() { gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 450 core\nlayout(points) in; layout(triangle_strip, max_vertices=3) out;\n"
      "layout(location=0) uniform int viewport;\n"
      "void main() {\n"
      "  if (viewport < 0) return;\n"
      "  for (int i = 0; i < 3; ++i) {\n"
      "    gl_Position = vec4(vec2((i << 1) & 2, i & 2) * 2.0 - 1.0, 0, 1);\n"
      "    gl_ViewportIndex = viewport; EmitVertex();\n"
      "  }\n"
      "}\n", fs, image->label);
}

static void
gs_viewports_unseen_draw(struct gs_viewports *t, const struct gs_viewports_image *image,
                         const char *how, GLint viewport)
{
   gs_viewports_image_upload(image->texture);
   gs_viewports_begin();
   p_glUniform1i(0, viewport);
   p_glDrawArrays(GL_POINTS, 0, 1);
   gs_routes_expect(image->label, GS_PULLED, 1);
   gs_viewports_read(t->pixels[0]);
   const unsigned wrong = gs_viewports_image_wrong(image->texture, 0x37, 0x37);
   unsigned painted = 0;
   for (unsigned i = 0; i < GS_VIEWPORTS_TEXELS; ++i)
      painted += t->pixels[0][i] != 0x80808080;
   CHECK(!wrong, "gs viewports, %s, %s: %u bytes of the image changed", image->label, how, wrong);
   CHECK(!painted, "gs viewports, %s, %s: %u pixels changed", image->label, how, painted);
}

static void
gs_viewports_unseen(struct gs_viewports *t)
{
   static const struct gs_viewports_image images[] = {
      {"stores to a packed image", GL_RG8, GL_RG8, "layout(rg8, binding=0) writeonly uniform image2D marks;",
       "imageStore(marks, at, vec4(1));"},
      {"reads a packed image as well", GL_RG8, GL_RG8, "layout(rg8, binding=0) uniform image2D marks;",
       "imageStore(marks, at, imageLoad(marks, at) + vec4(1));"},
      {"stores to an image", GL_RGBA8, GL_RGBA8, "layout(rgba8, binding=0) writeonly uniform image2D marks;",
       "imageStore(marks, at, vec4(1));"},
      {"stores to an image of another format", GL_R32F, GL_R32UI,
       "layout(r32ui, binding=0) writeonly uniform uimage2D marks;",
       "imageStore(marks, at, uvec4(0x40404040u));"},
   };
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
   p_glClearColor(0.502f, 0.502f, 0.502f, 0.502f);
   for (unsigned i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
      const struct gs_viewports_image *image = &images[i];
      const uint8_t stored = image->texture == GL_R32F ? 0x40 : 0xff;
      const GLuint prog = gs_viewports_image_program(image);
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D, texture);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, image->texture, GS_UNSEEN_SIDE, GS_UNSEEN_SIDE);
      p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, image->image);
      p_glUseProgram(prog);
      p_glViewportIndexedf(3, 0, 0, 0, 0);
      /* The second time the driver has a used buffer for the image. */
      for (unsigned round = 0; round < 2; ++round) {
         gs_viewports_unseen_draw(t, image, "nothing emitted", -1);
         gs_viewports_unseen_draw(t, image, "an empty viewport", 3);
         p_glUniform1i(0, 2);
         p_glDrawArrays(GL_POINTS, 0, 1);
         CHECK(!gs_viewports_image_wrong(image->texture, stored, stored),
               "gs viewports, %s: a draw that shows stored nothing", image->label);
         gs_viewports_image_upload(image->texture);
         p_glUniform1i(1, 1);
         p_glDrawArrays(GL_POINTS, 0, 1);
         p_glUniform1i(1, 0);
         const unsigned wrong = gs_viewports_image_wrong(image->texture, stored, 0x37);
         CHECK(!wrong, "gs viewports, %s: %u bytes wrong after storing to the even columns", image->label, wrong);
      }
      p_glDeleteTextures(1, &texture);
      p_glUseProgram(t->prog);
      p_glDeleteProgram(prog);
   }
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
   p_glClearColor(0, 0, 0, 0);
   gs_viewports_place();
}

#ifdef __wasi__
/* A draw with two images, views of textures in another format. The driver
 * converts both before the pass, one that is refused again as the draw binds
 * it, and each back when its texture is read. */
struct gs_viewports_refusal {
   const char *how;
   uint64_t passes;                    /* WebGPU refuses, the lowest bit first */
   bool copied[2];                     /* back to the texture */
};

static void
gs_viewports_refused_draw(const struct gs_viewports_image *image, const struct gs_viewports_refusal *refusal,
                          const GLuint textures[2], GLint viewport)
{
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      gs_viewports_image_upload(image->texture);
   }
   gs_viewports_begin();
   p_glUniform1i(0, viewport);
   refused_conversions = refusal->passes;
   p_glDrawArrays(GL_POINTS, 0, 1);
   gs_routes_expect(image->label, GS_PULLED, 1);
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      const uint8_t want = refusal->copied[i] && viewport >= 0 ? 0xff : 0x37;
      const unsigned wrong = gs_viewports_image_wrong(image->texture, want, want);
      CHECK(!wrong, "gs viewports, %s, %s, viewport %d: %u bytes of image %d are not %02x",
            image->label, refusal->how, viewport, wrong, i, want);
   }
   CHECK(!refused_conversions, "gs viewports, %s, %s: not all conversions were asked for", image->label, refusal->how);
   refused_conversions = 0;
}

/* Without a conversion before the pass the draw is lost, and without one after
 * it what the draw stored to that image. The rest goes on: the other image,
 * the texels both had, and the draws that follow. */
static void
gs_viewports_refused(struct gs_viewports *t)
{
   static const struct gs_viewports_image images[] = {
      {"stores to two converted images", GL_R16, GL_RG8,
       "layout(rg8, binding=0) writeonly uniform image2D marks;"
       " layout(rg8, binding=1) writeonly uniform image2D others;",
       "{ imageStore(marks, at, vec4(1)); imageStore(others, at, vec4(1)); }"},
      {"reads two converted images as well", GL_R16, GL_RG8,
       "layout(rg8, binding=0) uniform image2D marks; layout(rg8, binding=1) uniform image2D others;",
       "{ imageStore(marks, at, imageLoad(marks, at) + vec4(1));"
       " imageStore(others, at, imageLoad(others, at) + vec4(1)); }"},
   };
   static const struct gs_viewports_refusal refusals[] = {
      {"nothing refused", 0, {true, true}},
      {"the first loaded as it is bound", 1, {true, true}},
      {"the first not loaded", 5, {false, false}},
      {"the second not loaded", 6, {false, false}},
      {"the first not copied back", 4, {false, true}},
      {"the second not copied back", 8, {true, false}},
      {"neither copied back", 12, {false, false}},
   };
   const GLuint plain = storing_program(&storing_stages[STORING_FRAGMENT], "", "");
   for (unsigned i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
      const struct gs_viewports_image *image = &images[i];
      const GLuint prog = gs_viewports_image_program(image);
      GLuint textures[2], views[2];
      p_glGenTextures(2, textures);
      p_glGenTextures(2, views);
      for (unsigned n = 0; n < 2; ++n) {
         p_glBindTexture(GL_TEXTURE_2D, textures[n]);
         p_glTexStorage2D(GL_TEXTURE_2D, 1, image->texture, GS_UNSEEN_SIDE, GS_UNSEEN_SIDE);
         p_glTextureView(views[n], GL_TEXTURE_2D, textures[n], image->image, 0, 1, 0, 1);
         p_glBindImageTexture(n, views[n], 0, GL_FALSE, 0, GL_READ_WRITE, image->image);
      }
      /* Nothing emitted, and then a triangle. */
      for (unsigned n = 0; n < 2 * sizeof(refusals) / sizeof(refusals[0]); ++n) {
         p_glUseProgram(prog);
         gs_viewports_refused_draw(image, &refusals[n / 2], textures, n % 2 ? 2 : -1);
         plain_draw_shows(plain, "routed");
      }
      p_glDeleteTextures(2, views);
      p_glDeleteTextures(2, textures);
      p_glUseProgram(t->prog);
      p_glDeleteProgram(prog);
   }
   p_glDeleteProgram(plain);
}
#endif

/* A polygon mode for each face takes a pass for each. Only a compatibility
 * context has it, and the primitives have to be triangles already. */
static void
gs_viewports_polygon_modes(void)
{
   struct gs_viewports *t = gs_viewports_new();
   if (!t)
      return;
   const GLuint prog = gs_viewports_program("triangles", (struct gs_viewports_source){0});
   p_glUseProgram(prog);
   gs_viewports_begin();
   p_glDrawArrays(GL_TRIANGLES, 0, GS_VIEWPORTS_POINTS);
   gs_routes_expect("both faces filled", GS_PULLED, 1);
   p_glPolygonMode(GL_BACK, GL_LINE);
   gs_viewports_begin();
   p_glDrawArrays(GL_TRIANGLES, 0, GS_VIEWPORTS_POINTS);
   /* The driver splits the faces after it has sorted the triangles. */
   gs_routes_expect("back faces as lines", "unfilled", 1);
   p_glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
   p_glUseProgram(t->prog);
   p_glDeleteProgram(prog);
   gs_viewports_free(t);
}

static void
gs_viewports(void)
{
   struct gs_viewports *t = gs_viewports_new();
   if (!t)
      return;
   gs_viewports_compare(t, "all viewports");
   gs_viewports_provoking(t);
   gs_viewports_rects(t);
   gs_viewports_scissors(t);
   gs_viewports_depths(t);
   gs_viewports_faces(t);
   gs_viewports_targets(t);
   gs_viewports_shaders(t);
   gs_viewports_draws(t);
   gs_viewports_feedback(t);
   gs_viewports_slices(t);
   gs_viewports_order(t);
   gs_viewports_each(t);
   gs_viewports_unseen(t);
#ifdef __wasi__
   gs_viewports_refused(t);
#endif
   gs_viewports_free(t);
}

/* Indices in client memory, which only a compatibility context draws from. */
static void
gs_client_indices(void)
{
   struct gs_indices *t = gs_indices_new();
   if (!t)
      return;
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   gs_indices_words(t, 15);
   gs_indices_begin(t);
   p_glDrawElements(GL_TRIANGLES, GS_INDICES_FEW_COUNT, GL_UNSIGNED_INT, t->words);
   gs_indices_built(t, "in client memory", GS_INDICES_FEW);
   gs_indices_free(t);
}

/* Texture copies and blits among clears, uploads and each other, with nothing
 * read until the end: each has to see what was written before it and nothing
 * written after. Then a depth texture, copied and sampled through a blit. */
extern uint64_t gex_wgpu_copies_in_batch;

static void
batched_copies(void)
{
   enum { N = 16, COUNT = 7 };
   GLuint tex[COUNT], fbo[COUNT], depth[2], depth_fbo[2];
   p_glGenTextures(COUNT, tex);
   p_glGenFramebuffers(COUNT, fbo);
   for (int i = 0; i < COUNT; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, tex[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
   }
   p_glFinish();
   const uint64_t before = gex_wgpu_copies_in_batch;
#define FILL(i, r, g, b)                                                     \
   (p_glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]), p_glClearColor(r, g, b, 1), \
    p_glClear(GL_COLOR_BUFFER_BIT))
#define COPY(from, to)                                                       \
   p_glCopyImageSubData(tex[from], GL_TEXTURE_2D, 0, 0, 0, 0, tex[to],       \
                        GL_TEXTURE_2D, 0, 0, 0, 0, N, N, 1)
#define BLIT(from, to, x1)                                                   \
   (p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo[from]),                     \
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo[to]),                       \
    p_glBlitFramebuffer(0, 0, x1, N, 0, 0, N, N, GL_COLOR_BUFFER_BIT, GL_NEAREST))
   FILL(0, 1, 0, 0);
   COPY(0, 1);                   /* 1 red */
   FILL(0, 0, 1, 0);
   BLIT(0, 2, N);                /* 2 green */
   BLIT(1, 3, N / 2);            /* 3 red, scaled */
   uint8_t blue[N * N * 4];
   for (int i = 0; i < N * N; ++i)
      memcpy(blue + i * 4, (const uint8_t[4]){0, 0, 255, 255}, 4);
   p_glBindTexture(GL_TEXTURE_2D, tex[0]);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, blue);
   COPY(0, 4);                   /* 4 blue */
   COPY(3, 5);                   /* 5 red */
   FILL(1, 1, 1, 0);
   FILL(3, 1, 1, 0);
   COPY(4, 6);
   COPY(5, 6);                   /* 6 red, over blue */
   const uint64_t batched = gex_wgpu_copies_in_batch - before;
   static const int want[COUNT][3] = {
      {0, 0, 255}, {255, 255, 0}, {0, 255, 0}, {255, 255, 0},
      {0, 0, 255}, {255, 0, 0}, {255, 0, 0},
   };
   for (int i = 0; i < COUNT; ++i) {
      uint8_t px[4];
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
      read_center(px, N, N);
      CHECK(near(px, want[i][0], want[i][1], want[i][2]),
            "batched copies: texture %d is %u,%u,%u", i, px[0], px[1], px[2]);
   }
   /* A remote context may not have run them until the reads above. */
   p_glFinish();
   CHECK(batched || gex_wgpu_copies_in_batch > before, "batched copies: none was");
#undef FILL
#undef COPY
#undef BLIT

   p_glGenTextures(2, depth);
   p_glGenFramebuffers(2, depth_fbo);
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, depth[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, N, N, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, depth_fbo[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth[i], 0);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, depth_fbo[0]);
   p_glClearDepth(0.25);
   p_glClear(GL_DEPTH_BUFFER_BIT);
   p_glCopyImageSubData(depth[0], GL_TEXTURE_2D, 0, 0, 0, 0, depth[1],
                        GL_TEXTURE_2D, 0, 0, 0, 0, N, N, 1);
   p_glClearDepth(1.0);
   p_glClear(GL_DEPTH_BUFFER_BIT);
   p_glBindFramebuffer(GL_FRAMEBUFFER, depth_fbo[1]);
   float z = 0;
   p_glReadPixels(N / 2, N / 2, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &z);
   CHECK(fabsf(z - 0.25f) < 0.001f, "batched copies: depth %f", z);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "batched copies: GL error 0x%x", err);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteFramebuffers(COUNT, fbo);
   p_glDeleteFramebuffers(2, depth_fbo);
   p_glDeleteTextures(COUNT, tex);
   p_glDeleteTextures(2, depth);
}

/* GL's provoking vertex is the last of a triangle and WGSL's the first: the
 * driver turns the indices of each draw. Every vertex but the provoking ones
 * is white. Drawn again from the same indices, from an offset that is no
 * multiple of three, and after a write that makes other vertices provoking.
 * Then a varying that is the same at every vertex, which must cost no
 * reordering. */
extern uint64_t gex_wgpu_provoking_draws;

static void
flat_varyings(void)
{
   static const char *vs =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "layout(location = 1) in vec3 tint;\n"
      "flat out vec3 v_tint;\n"
      "void main() { v_tint = tint; gl_Position = vec4(pos, 0.0, 1.0); }\n";
   static const char *fs =
      "#version 330 core\n"
      "flat in vec3 v_tint;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(v_tint, 1.0); }\n";
   static const char *vs_same =
      "#version 330 core\n"
      "layout(location = 0) in vec2 pos;\n"
      "uniform mat3 turn;\n"
      "out vec3 v_tint;\n"
      "void main() {\n"
      "   v_tint = normalize(turn * vec3(0.0, 1.0, 0.0));\n"
      "   gl_Position = vec4(pos, 0.0, 1.0);\n"
      "}\n";
   static const char *fs_same =
      "#version 330 core\n"
      "in vec3 v_tint;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(v_tint, 1.0); }\n";
   static const int rgb[3][3] = { {255, 0, 0}, {0, 255, 0}, {0, 0, 255} };
   static const int white[3][3] = { {255, 255, 255}, {255, 255, 255}, {255, 255, 255} };
   static const int green[3][3] = { {0, 255, 0}, {0, 255, 0}, {0, 255, 0} };
   float v[3 * 4 * 5];
   for (int q = 0; q < 3; ++q) {
      const float x0 = -1.0f + 2.0f * q / 3.0f, x1 = -1.0f + 2.0f * (q + 1) / 3.0f;
      const float xy[8] = { x0, -1.0f, x1, -1.0f, x1, 1.0f, x0, 1.0f };
      for (int i = 0; i < 4; ++i) {
         float *o = v + (q * 4 + i) * 5;
         o[0] = xy[i * 2];
         o[1] = xy[i * 2 + 1];
         for (int c = 0; c < 3; ++c)
            o[2 + c] = i < 2 ? 1.0f : rgb[q][c] / 255.0f;
      }
   }
   /* From 0, and the same from 7; then with vertices 0 and 1 last. */
   static const GLushort idx[13] = { 0, 1, 2, 0, 2, 3, 9, 0, 1, 2, 0, 2, 3 };
   static const GLushort other[13] = { 1, 2, 0, 2, 3, 0, 9, 1, 2, 0, 2, 3, 0 };
   GLuint cmds[2][3 * 5];
   for (int c = 0; c < 2; ++c)
      for (int q = 0; q < 3; ++q) {
         const GLuint cmd[5] = { 6, 1, c ? 7 : 0, q * 4, 0 };
         memcpy(cmds[c] + q * 5, cmd, sizeof(cmd));
      }
   const GLuint flat = link_program(vs, fs, "flat varyings");
   const GLuint same = link_program(vs_same, fs_same, "convergent varying");
   GLuint vao = 0, bufs[3] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(3, bufs);
   p_glBindBuffer(GL_ARRAY_BUFFER, bufs[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
   p_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 20, NULL);
   p_glEnableVertexAttribArray(0);
   p_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 20, (const void *)8);
   p_glEnableVertexAttribArray(1);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bufs[1]);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
   p_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, bufs[2]);
   p_glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(cmds), cmds, GL_STATIC_DRAW);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   p_glUseProgram(flat);
   char name[96];
   for (int i = 0; i < 10; ++i) {
      if (i == 5)
         p_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(other), other);
      for (int c = 0; c < 2; ++c) {
         p_glClear(GL_COLOR_BUFFER_BIT);
         p_glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_SHORT,
                                       (const void *)(uintptr_t)(sizeof(cmds[0]) * c),
                                       3, 0);
         snprintf(name, sizeof(name), "flat varyings draw %d from %d", i, c ? 7 : 0);
         check_thirds(name, i < 5 ? rgb : white);
      }
   }
   const uint64_t before = gex_wgpu_provoking_draws;
   CHECK(before, "flat varyings: no draw reordered");
   static const float identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
   p_glUseProgram(same);
   p_glUniformMatrix3fv(p_glGetUniformLocation(same, "turn"), 1, GL_FALSE, identity);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_SHORT, NULL, 3, 0);
   check_thirds("convergent varying", green);
   CHECK(gex_wgpu_provoking_draws == before, "convergent varying: %d draws reordered",
         (int)(gex_wgpu_provoking_draws - before));
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "flat varyings: GL error 0x%x", err);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteBuffers(3, bufs);
   p_glUseProgram(0);
   p_glDeleteProgram(flat);
   p_glDeleteProgram(same);
}

/* The same draw twice, with other indices written in between by something the
 * CPU has no part in: a copy into a buffer too large to keep in its memory, a
 * shader, a store to a live mapping or, in a compatibility context, one to the
 * application's own memory. Two flat triangles, red and green, cover the same
 * pixels. */
enum index_writer { INDEX_COPY, INDEX_SHADER, INDEX_MAPPING, INDEX_CLIENT };

static void
write_indices(enum index_writer writer, const GLuint buffers[2], GLuint *memory,
              GLuint first)
{
   const GLuint indices[3] = {first, first + 1, first + 2};
   if (writer == INDEX_MAPPING || writer == INDEX_CLIENT) {
      memcpy(memory, indices, sizeof(indices));
      return;
   }
   if (writer == INDEX_SHADER) {
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffers[0]);
      p_glUniform1ui(0, first);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_ELEMENT_ARRAY_BARRIER_BIT);
      return;
   }
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                         first * sizeof(GLuint), 0, sizeof(indices));
}

static void
rewritten_flat_indices(bool compatibility)
{
   static const char *vs =
      "#version 150\n"
      "flat out vec3 tint;\n"
      "void main() {\n"
      "  int corner = gl_VertexID % 3;\n"
      "  tint = corner < 2 ? vec3(1.0) : gl_VertexID < 3 ? vec3(1, 0, 0) : vec3(0, 1, 0);\n"
      "  gl_Position = vec4(vec2(corner == 1 ? 3 : -1, corner == 2 ? 3 : -1), 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 150\n"
      "flat in vec3 tint; out vec4 color;\n"
      "void main() { color = vec4(tint, 1.0); }\n";
   static const char *cs =
      "#version 430 core\n"
      "layout(local_size_x = 1) in;\n"
      "layout(location = 0) uniform uint first;\n"
      "layout(std430, binding = 0) buffer Indices { uint indices[]; };\n"
      "void main() { for (uint i = 0u; i < 3u; ++i) indices[i] = first + i; }\n";
   static const struct {
      const char *name;
      enum index_writer writer;
      GLsizeiptr size;
   } cases[] = {
      {"copied into 4 KiB", INDEX_COPY, 4096},
      {"copied into 255 MiB", INDEX_COPY, 255 << 20},
      {"copied into 257 MiB", INDEX_COPY, 257 << 20},
      {"stored by a shader", INDEX_SHADER, 4096},
      {"written to a mapping", INDEX_MAPPING, 4096},
      {"in client memory", INDEX_CLIENT, 4096},
   };
   const GLbitfield map_flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   const GLuint draw = link_program(vs, fs, "rewritten flat indices");
   GLuint store = 0;
   if (offers_gl(43)) {
      GLuint shader = compile(GL_COMPUTE_SHADER, cs);
      store = p_glCreateProgram();
      p_glAttachShader(store, shader);
      p_glLinkProgram(store);
      p_glDeleteShader(shader);
   }
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glViewport(0, 0, W, H);
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      if ((cases[c].writer == INDEX_CLIENT) != compatibility)
         continue;
      if (cases[c].writer == INDEX_SHADER && !store) {
         note("flat indices %s: skipped (GL 4.3 needed)", cases[c].name);
         continue;
      }
      static const GLuint all[6] = {0, 1, 2, 3, 4, 5};
      GLuint buffers[2];
      p_glGenBuffers(2, buffers);
      p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[1]);
      p_glBufferData(GL_COPY_READ_BUFFER, sizeof(all), all, GL_STATIC_DRAW);
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[0]);
      p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[0]);
      p_glBufferStorage(GL_COPY_WRITE_BUFFER, cases[c].size, NULL,
                        cases[c].writer == INDEX_MAPPING ? map_flags : 0);
      if (p_glGetError() == GL_OUT_OF_MEMORY) {
         note("flat indices %s: skipped (no such buffer)", cases[c].name);
         p_glDeleteBuffers(2, buffers);
         continue;
      }
      GLuint client[3], *memory = NULL;
      if (cases[c].writer == INDEX_MAPPING)
         memory = p_glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, cases[c].size, map_flags);
      if (cases[c].writer == INDEX_CLIENT) {
         p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
         memory = client;
      }
      for (int green = 0; green < 2; ++green) {
         p_glUseProgram(store);
         write_indices(cases[c].writer, buffers, memory, green ? 3 : 0);
         p_glUseProgram(draw);
         p_glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, compatibility ? client : NULL);
         uint8_t px[4];
         read_center(px, W, H);
         CHECK(near(px, green ? 0 : 255, green ? 255 : 0, 0),
               "flat indices %s: draw %d is %u,%u,%u", cases[c].name, green, px[0], px[1], px[2]);
      }
      if (cases[c].writer == INDEX_MAPPING)
         p_glUnmapBuffer(GL_COPY_WRITE_BUFFER);
      p_glDeleteBuffers(2, buffers);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "rewritten flat indices: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(draw);
   p_glDeleteProgram(store);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A buffer no device takes is GL_OUT_OF_MEMORY, and larger than what GL says a
 * storage block can be. */
static void
refused_buffer(GLsizeiptr size, GLint largest_block)
{
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
   p_glBufferStorage(GL_COPY_WRITE_BUFFER, size, NULL, 0);
   const GLenum error = p_glGetError();
   CHECK(error == GL_OUT_OF_MEMORY, "a buffer of %u bytes: error 0x%x", (unsigned)size, error);
   CHECK(largest_block < size, "a storage block of %d bytes, and no buffer of %u", largest_block,
         (unsigned)size);
   p_glDeleteBuffers(1, &buffer);
}

/* A buffer past WebGPU's default maxBufferSize of 256 MiB, which Sodium's
 * vertex arenas are with a shader pack, takes copies at its far end, and
 * the context is as it was after buffers no device takes. The big one is read
 * through a small one: a read of it would copy it whole. */
static void
large_buffers(void)
{
   const GLsizeiptr size = 440611920;
   GLint most = 0;
   p_glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &most);
   refused_buffer(0x40000010, most);
   refused_buffer(0x7ffffff8, most);
   if (most < size) {
      note("large buffers: the device binds %d bytes, skipped", most);
      return;
   }
   const uint32_t original[4] = {5, 13, 31, 53};
   uint32_t data[4] = {0};
   GLuint buffers[2];
   p_glGenBuffers(2, buffers);
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[0]);
   p_glBufferData(GL_COPY_READ_BUFFER, sizeof(original), original, GL_STATIC_DRAW);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[1]);
   p_glBufferStorage(GL_COPY_WRITE_BUFFER, size, NULL, 0);
   GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "large buffer: error 0x%x", error);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, size - 16, 16);
   p_glBufferData(GL_COPY_READ_BUFFER, sizeof(original), NULL, GL_STATIC_DRAW);
   p_glCopyBufferSubData(GL_COPY_WRITE_BUFFER, GL_COPY_READ_BUFFER, size - 16, 0, 16);
   p_glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(data), data);
   CHECK(memcmp(data, original, sizeof(data)) == 0, "large buffer copy: %u %u %u %u",
         data[0], data[1], data[2], data[3]);

   p_glDeleteBuffers(2, buffers);
   p_glFinish();
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "large buffers: context failed");
}

/* Repeated triangles in a single draw must read earlier primitives' writes.
 * Three increments distinguish coherent fetch from a once-per-draw snapshot. */
static void
norm16_readback(void)
{
   GLuint fbo, textures[2];
   p_glGenFramebuffers(1, &fbo);
   p_glGenTextures(2, textures);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   for (unsigned i = 0; i < 2; ++i) {
      const GLenum type = i ? GL_SHORT : GL_UNSIGNED_SHORT;
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_RG16_SNORM : GL_RG16,
                    1, 1, 0, GL_RG, type, NULL);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "RG16 read framebuffer, signed=%u", i);
      GLint format = 0, read_type = 0;
      p_glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &format);
      p_glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
      CHECK(format == GL_RG && (GLenum)read_type == type,
            "RG16 preferred read pair, signed=%u: %x/%x", i, format, read_type);
      p_glClearColor(0.25f, 0.75f, 0.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      uint16_t pixel[2] = { 0, 0 };
      p_glReadPixels(0, 0, 1, 1, GL_RG, type, pixel);
      const int max = i ? 32767 : 65535;
      CHECK(abs((int)pixel[0] - (int)lroundf(0.25f * max)) <= 1 &&
            abs((int)pixel[1] - (int)lroundf(0.75f * max)) <= 1,
            "RG16 read values, signed=%u: %u/%u", i, pixel[0], pixel[1]);
      CHECK(p_glGetError() == GL_NO_ERROR, "RG16 read GL error, signed=%u", i);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
}

/* Two textures are uploaded and the first one is read before anything else
 * runs. The memory of textures deleted in an earlier round is reused, so a
 * copy that misses the upload returns an earlier round's texels. */
static void
first_texture_readback(void)
{
   enum { ROUNDS = 16, WIDTH = 5, HEIGHT = 3 };
   unsigned wrong = 0;
   for (unsigned round = 1; round <= ROUNDS; ++round) {
      GLuint textures[2];
      p_glGenTextures(2, textures);
      for (unsigned i = 0; i < 2; ++i) {
         float texels[WIDTH * HEIGHT];
         for (unsigned t = 0; t < WIDTH * HEIGHT; ++t)
            texels[t] = i ? 0.0f : (float)(round * 100 + t);
         p_glBindTexture(GL_TEXTURE_2D, textures[i]);
         p_glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, WIDTH, HEIGHT, 0, GL_RED,
                        GL_FLOAT, texels);
      }
      float read[WIDTH * HEIGHT] = {0};
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, read);
      bool same = true;
      for (unsigned t = 0; t < WIDTH * HEIGHT; ++t)
         same &= read[t] == (float)(round * 100 + t);
      wrong += !same;
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glDeleteTextures(2, textures);
   }
   CHECK(wrong == 0, "first texture readback: %u of %u reads missed the upload",
         wrong, (unsigned)ROUNDS);
   CHECK(p_glGetError() == GL_NO_ERROR, "first texture readback: GL error");
}

static void
mipmap_full_image(void)
{
   const struct {
      unsigned width, height;
      uint8_t level1[4];
      int level2;
   } cases[] = {
      {5, 3, {50, 150}, 100},
      {3, 1, {40}, -1},
      {1, 3, {20}, -1},
      {4, 4, {30, 110, 70, 150}, 90},
   };
   GLuint fbo;
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
   p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   p_glActiveTexture(GL_TEXTURE0);
   for (unsigned c = 0; c < sizeof(cases)/sizeof(cases[0]); ++c) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D, texture);
      uint8_t pixels[5 * 4 * 4];
      for (unsigned y = 0; y < cases[c].height; ++y) {
         for (unsigned x = 0; x < cases[c].width; ++x) {
            const unsigned i = 4 * (y * cases[c].width + x);
            pixels[i] = 40 * x + 20 * y;
            pixels[i+1] = 20; pixels[i+2] = 80; pixels[i+3] = 255;
         }
      }
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cases[c].width, cases[c].height,
                    0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      p_glGenerateMipmap(GL_TEXTURE_2D);
      for (unsigned level = 1; level <= (cases[c].level2 < 0 ? 1u : 2u); ++level) {
         const unsigned count = level == 1
            ? (cases[c].width > 1 ? cases[c].width / 2 : 1) *
              (cases[c].height > 1 ? cases[c].height / 2 : 1) : 1;
         p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                 texture, level);
         CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
               "mipmap full image framebuffer case=%u level=%u", c, level);
         uint8_t result[4 * 4];
         p_glReadPixels(0, 0, level == 1 && cases[c].width >= 4 ? 2 : 1,
                        level == 1 && cases[c].height >= 4 ? 2 : 1,
                        GL_RGBA, GL_UNSIGNED_BYTE, result);
         for (unsigned i = 0; i < count; ++i) {
            const int red = level == 1 ? cases[c].level1[i] : cases[c].level2;
            CHECK(near(result + 4*i, red, 20, 80) && result[4*i+3] == 255,
                  "mipmap full image case=%u level=%u texel=%u: %u,%u,%u,%u",
                  c, level, i, result[4*i], result[4*i+1], result[4*i+2], result[4*i+3]);
         }
      }
      p_glDeleteTextures(1, &texture);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "mipmap full image context failed");
}

/* Anisotropy must still filter within a level when mipmapping is disabled.
 * The phase puts isotropic samples on black stripes; a 16-texel anisotropic
 * footprint averages black and white. A green mip catches accidental mip
 * interpolation when WebGPU's required linear mip filter is enabled. */
static void
base_level_anisotropy(void)
{
   const char *vs = "#version 300 es\nvoid main(){"
      "vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);}";
   GLuint vao, texture;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &texture);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, texture);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
   p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
   p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   for (unsigned axis = 0; axis < 2; ++axis) {
      uint8_t pixels[64 * 32 * 4];
      for (unsigned y = 0; y < 32; ++y) {
         for (unsigned x = 0; x < 64; ++x) {
            unsigned i = 4 * (y * 64 + x);
            pixels[i] = ((axis ? y : x) & 1) * 255;
            pixels[i+1] = 20; pixels[i+2] = 80; pixels[i+3] = 255;
         }
      }
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 32, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      for (unsigned i = 0; i < 32 * 16; ++i) {
         pixels[4*i] = 0; pixels[4*i+1] = 255;
         pixels[4*i+2] = 0; pixels[4*i+3] = 255;
      }
      p_glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 32, 16, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      unsigned width = axis ? 64 : 4, height = axis ? 2 : 32;
      char fs[512];
      snprintf(fs, sizeof(fs), "#version 300 es\nprecision highp float;"
         "uniform sampler2D tex; out vec4 color; void main(){"
         "color=texture(tex,gl_FragCoord.xy/vec2(%u,%u)+vec2(%s));}",
         width, height, axis ? "0.0,0.5/32.0" : "0.5/64.0,0.0");
      GLuint prog = link_program(vs, fs, "base level anisotropy");
      p_glUseProgram(prog);
      p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
      p_glViewport(0, 0, width, height);
      const unsigned anisotropy[] = {1, 16, 1};
      for (unsigned i = 0; i < 3; ++i) {
         p_glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy[i]);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         uint8_t pixel[4]; read_center(pixel, width, height);
         CHECK(abs((int)pixel[0] - (anisotropy[i] > 1 ? 128 : 0)) <= 8 &&
               abs((int)pixel[1] - 20) <= 1 && abs((int)pixel[2] - 80) <= 1 &&
               pixel[3] == 255,
               "base level anisotropy axis=%u aniso=%u: %u,%u,%u,%u",
               axis, anisotropy[i], pixel[0], pixel[1], pixel[2], pixel[3]);
      }
      p_glUseProgram(0);
      p_glDeleteProgram(prog);
   }
   p_glViewport(0, 0, W, H);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &texture);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "base level anisotropy context failed");
}

static void
integer_cube_lod(void)
{
   static const float axes[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
   const char *vs = "#version 320 es\nvoid main(){int i=gl_VertexID%3;"
      "gl_Position=vec4(i==1?3.0:-1.0,i==2?3.0:-1.0,0,1);}";
   const char *samples[] = {
      "texture(tex,dir)", "texture(tex,dir,params.w)",
      "textureGrad(tex,dir,0.5*u,0.5*v)", "textureLod(tex,params.xyz,2.0)"
   };
   for (unsigned sign = 0; sign < 2; ++sign) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glActiveTexture(GL_TEXTURE0);
      p_glBindTexture(GL_TEXTURE_CUBE_MAP, texture);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, 3);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      p_glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
      for (unsigned level = 0; level < 4; ++level) {
         const unsigned size = 8 >> level;
         for (unsigned face = 0; face < 6; ++face) {
            uint8_t pixels[8 * 8 * 4];
            for (unsigned p = 0; p < size * size; ++p) {
               pixels[p * 4] = sign ? -80 + level * 20 + face * 3 : 20 + level * 40 + face * 3;
               pixels[p * 4 + 1] = 7 + face * 19;
               pixels[p * 4 + 2] = 5 + level * 31;
               pixels[p * 4 + 3] = sign ? 127 : 255;
            }
            p_glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, level,
               sign ? GL_RGBA8I : GL_RGBA8UI, size, size, 0, GL_RGBA_INTEGER,
               sign ? GL_BYTE : GL_UNSIGNED_BYTE, pixels);
         }
      }
      for (unsigned mode = 0; mode < 4; ++mode) {
         char fs[1400];
         snprintf(fs, sizeof(fs), "#version 320 es\nprecision highp float; precision highp int;"
            "uniform highp %ssamplerCube tex; uniform vec4 params; layout(location=0) out vec4 color;"
            "void main(){vec3 u=abs(params.x)>0.5?vec3(0,1,0):vec3(1,0,0);"
            "vec3 v=abs(params.z)>0.5?vec3(0,1,0):vec3(0,0,1);"
            "vec2 p=(gl_FragCoord.xy-vec2(32.5,24.5))*0.5;"
            "vec3 dir=params.xyz+p.x*u+p.y*v; %svec4 c=%s;"
            "color=vec4((vec3(c.rgb)+vec3(%u,0,0))/255.0,1);"
            "if(any(notEqual(textureSize(tex,0),ivec2(8)))||"
            "any(notEqual(textureSize(tex,2),ivec2(2)))) color=vec4(1,0,1,1);}",
            sign ? "i" : "u", sign ? "i" : "u", samples[mode], sign ? 128 : 0);
         GLuint prog = link_program(vs, fs, "integer cube LOD");
         p_glUseProgram(prog);
         p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
         GLint params = p_glGetUniformLocation(prog, "params");
         for (unsigned face = 0; face < 6; ++face) {
            p_glUniform4f(params, axes[face][0], axes[face][1], axes[face][2], 1.0f);
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
            uint8_t pixel[4]; read_center(pixel, W, H);
            const unsigned level = mode == 1 || mode == 3 ? 2 : 1;
            const unsigned red = sign ? 48 + level * 20 + face * 3 : 20 + level * 40 + face * 3;
            CHECK(near(pixel, red, 7 + face * 19, 5 + level * 31),
                  "integer cube LOD sign=%u mode=%u face=%u: %u,%u,%u,%u",
                  sign, mode, face, pixel[0], pixel[1], pixel[2], pixel[3]);
         }
         CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "integer cube LOD context failed");
         p_glUseProgram(0);
         p_glDeleteProgram(prog);
      }
      p_glDeleteTextures(1, &texture);
   }
}

static void
integer_texture_offsets(void)
{
   const char *vs = "#version 320 es\n"
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);}";
   const char *samples[] = {
      "textureOffset(tex,p,ivec2(2,-1))",
      "textureLodOffset(tex,p,1.0,ivec2(2,-1))",
      "textureGradOffset(tex,p,vec2(0.25,0),vec2(0,0.25),ivec2(2,-1))",
      "textureProjOffset(tex,vec3(p*2.0,2.0),ivec2(2,-1))",
      "textureProjLodOffset(tex,vec3(p*2.0,2.0),1.0,ivec2(2,-1))",
      "textureProjGradOffset(tex,vec3(p*2.0,2.0),vec2(0.25,0),vec2(0,0.25),ivec2(2,-1))",
   };
   const GLenum wraps[] = {GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER};
   const float coords[][2] = {{0.875f,0.125f}, {1.125f,1.125f}, {-0.125f,0.875f}};
   const unsigned expected[][4] = {{14,3,4,17}, {15,14,16,17}, {10,10,10,10}};
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glActiveTexture(GL_TEXTURE0);
   for (unsigned sign = 0; sign < 2; ++sign) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D, texture);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      const GLint signed_border[] = {-15,0,0,127};
      const GLuint unsigned_border[] = {17,0,0,255};
      if (sign)
         p_glTexParameterIiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, signed_border);
      else
         p_glTexParameterIuiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, unsigned_border);
      for (unsigned level = 0; level < 4; ++level) {
         const unsigned size = 8 >> level;
         uint8_t pixels[8 * 8 * 4];
         for (unsigned p = 0; p < size * size; ++p) {
            pixels[4*p] = (level == 1 ? p + 1 : 0) - (sign ? 32 : 0);
            pixels[4*p+1] = pixels[4*p+2] = 0;
            pixels[4*p+3] = sign ? 127 : 255;
         }
         p_glTexImage2D(GL_TEXTURE_2D, level, sign ? GL_RGBA8I : GL_RGBA8UI,
                       size, size, 0, GL_RGBA_INTEGER, sign ? GL_BYTE : GL_UNSIGNED_BYTE, pixels);
      }
      for (unsigned mode = 0; mode < sizeof(samples)/sizeof(samples[0]); ++mode) {
         char fs[900];
         snprintf(fs, sizeof(fs), "#version 320 es\nprecision highp float; precision highp int;"
            "uniform highp %ssampler2D tex; uniform vec4 coords; out vec4 color;"
            "void main(){vec2 p=coords.xy+(gl_FragCoord.xy-vec2(32.5,24.5))*0.25;"
            "color=vec4(float(%s.r+%s)*10.0/255.0,0,0,1);}",
            sign ? "i" : "u", samples[mode], sign ? "32" : "0u");
         GLuint prog = link_program(vs, fs, "integer texture offset");
         p_glUseProgram(prog);
         p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
         GLint location = p_glGetUniformLocation(prog, "coords");
         for (unsigned wrap = 0; wrap < 4; ++wrap) {
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wraps[wrap]);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wraps[wrap]);
            for (unsigned pos = 0; pos < 3; ++pos) {
               p_glUniform4f(location, coords[pos][0], coords[pos][1], 0, 0);
               p_glDrawArrays(GL_TRIANGLES, 0, 3);
               uint8_t pixel[4]; read_center(pixel, W, H);
               CHECK(near(pixel, expected[pos][wrap]*10, 0, 0),
                     "integer offset sign=%u mode=%u wrap=%u pos=%u: %u,%u,%u,%u",
                     sign, mode, wrap, pos, pixel[0], pixel[1], pixel[2], pixel[3]);
            }
         }
         p_glUseProgram(0);
         p_glDeleteProgram(prog);
      }
      p_glDeleteTextures(1, &texture);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "integer texture offset context failed");
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

static void
integer_mip_view_changes(void)
{
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glActiveTexture(GL_TEXTURE0);
   for (unsigned sign = 0; sign < 2; ++sign) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D, texture);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      for (unsigned level = 0; level < 3; ++level) {
         const unsigned size = 4 >> level;
         uint8_t pixels[4 * 4 * 4];
         for (unsigned p = 0; p < size * size; ++p) {
            pixels[4*p] = (level + 1) * 50 - (sign ? 128 : 0);
            pixels[4*p+1] = pixels[4*p+2] = 0;
            pixels[4*p+3] = sign ? 127 : 255;
         }
         p_glTexImage2D(GL_TEXTURE_2D, level, sign ? GL_RGBA8I : GL_RGBA8UI,
                       size, size, 0, GL_RGBA_INTEGER, sign ? GL_BYTE : GL_UNSIGNED_BYTE, pixels);
      }
      for (unsigned vertex = 0; vertex < 2; ++vertex) {
         char vs[800], fs[800], expression[150];
         snprintf(expression, sizeof(expression), "float(textureLod(tex,vec2(0.5),9.0).r+%s)/255.0",
                  sign ? "128" : "0u");
         const char *header = "#version 320 es\nprecision highp float; precision highp int;";
         snprintf(vs, sizeof(vs), "%s uniform highp %ssampler2D tex; out vec4 sampled;"
            "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
            "gl_Position=vec4(p*2.0-1.0,0,1);sampled=vec4(%s,0,0,1);}",
            header, sign ? "i" : "u", vertex ? expression : "0.0");
         snprintf(fs, sizeof(fs), "%s uniform highp %ssampler2D tex; in vec4 sampled; out vec4 color;"
            "void main(){color=vec4(%s,0,0,1);}", header, sign ? "i" : "u",
            vertex ? "sampled.r" : expression);
         GLuint prog = link_program(vs, fs, "integer mip view changes");
         p_glUseProgram(prog);
         p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
         /* Reuse the program and sampler while both narrowing and expanding
          * the exposed mip range. The first draw exposes only one level. */
         const unsigned ranges[][2] = {{0,0}, {0,2}, {0,1}, {0,2}, {1,2}, {1,1}, {0,2}};
         for (unsigned i = 0; i < sizeof(ranges)/sizeof(ranges[0]); ++i) {
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, ranges[i][0]);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, ranges[i][1]);
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
            uint8_t pixel[4]; read_center(pixel, W, H);
            CHECK(near(pixel, (ranges[i][1] + 1) * 50, 0, 0),
                  "integer mip view sign=%u vertex=%u base=%u max=%u: %u,%u,%u,%u",
                  sign, vertex, ranges[i][0], ranges[i][1], pixel[0], pixel[1], pixel[2], pixel[3]);
         }
         p_glUseProgram(0);
         p_glDeleteProgram(prog);
      }
      p_glDeleteTextures(1, &texture);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "integer mip view context failed");
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

static void
mip_border_filtering_target(unsigned shape)
{
   const GLenum target = shape == 0 ? GL_TEXTURE_2D : shape == 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_3D;
   const char *vs = "#version 320 es\n"
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);}";
   const char *samples_2d[] = {"textureLod(tex,p,params.z)",
      "textureGrad(tex,p,vec2(params.w,0),vec2(0,params.w))", "texture(tex,p)",
      "textureLodOffset(tex,p,params.z,ivec2(1,0))"};
   const char *samples_array[] = {"textureLod(tex,q,params.z)",
      "textureGrad(tex,q,vec2(params.w,0),vec2(0,params.w))", "texture(tex,q)",
      "textureLodOffset(tex,q,params.z,ivec2(1,0))"};
   const char *samples_3d[] = {"textureLod(tex,q,params.z)",
      "textureGrad(tex,q,vec3(params.w,0,0),vec3(0,params.w,0))", "texture(tex,q)",
      "textureLodOffset(tex,q,params.z,ivec3(1,0,0))"};
   const char **samples = shape == 0 ? samples_2d : shape == 1 ? samples_array : samples_3d;
   const struct { float x,y,lod,min_lod,max_lod; unsigned r,g,b,a; } cases[] = {
      {0.125f,0.5f,0.5f,0,2,128,96,0,223},
      {0.125f,0.5f,1.5f,0,2,0,96,80,175},
      {-0.125f,0.5f,0.5f,0,2,0,32,0,32},
      {0.125f,0.125f,0.5f,0,2,128,72,0,199},
      {0.125f,0.5f,0,0.25f,2,191,48,0,239},
      {0.125f,0.5f,2,0,1.25f,0,143,40,183},
      {1e20f,0.5f,0.5f,0,2,0,0,0,0},
      {-1e20f,0.5f,0.5f,0,2,0,0,0,0},
   };
   GLuint vao, texture;
   p_glGenVertexArrays(1, &vao); p_glBindVertexArray(vao);
   p_glGenTextures(1, &texture); p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(target, texture);
   p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
   p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   p_glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
   p_glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
   p_glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_BORDER);
   for (unsigned level = 0; level < 3; ++level) {
      const unsigned size = 4 >> level;
      const unsigned depth = shape == 0 ? 1 : shape == 1 ? 2 : size;
      uint8_t pixels[4*4*4*4];
      for (unsigned p = 0; p < size*size*depth; ++p) {
         for (unsigned c = 0; c < 3; ++c)
            pixels[4*p+c] = c == level && !(shape == 1 && p < size*size) ? 255 : 0;
         pixels[4*p+3] = 255;
      }
      if (shape == 0)
         p_glTexImage2D(target, level, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      else
         p_glTexImage3D(target, level, GL_RGBA8, size, size, depth, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
   }
   for (unsigned mode = 0; mode < 4; ++mode) {
      char fs[650];
      snprintf(fs, sizeof(fs), "#version 320 es\nprecision highp float;"
         "uniform highp sampler%s tex; uniform vec4 params; uniform vec4 extra; out vec4 color;"
         "void main(){vec2 p=params.xy+(gl_FragCoord.xy-vec2(32.5,24.5))*params.w;"
         "vec3 q=vec3(p,extra.x); color=%s;}",
         shape == 0 ? "2D" : shape == 1 ? "2DArray" : "3D", samples[mode]);
      GLuint prog = link_program(vs, fs, "mip border filtering");
      p_glUseProgram(prog);
      p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
      GLint params = p_glGetUniformLocation(prog, "params");
      GLint extra = p_glGetUniformLocation(prog, "extra");
      p_glUniform4f(extra, shape == 1 ? 2.0f : 0.5f, 0, 0, 0);
      for (unsigned c = 0; c < (mode == 3 ? 1u : sizeof(cases)/sizeof(cases[0])); ++c) {
         p_glTexParameterf(target, GL_TEXTURE_MIN_LOD, cases[c].min_lod);
         p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, cases[c].max_lod);
         p_glUniform4f(params, mode == 3 ? -0.125f : cases[c].x, cases[c].y,
                       cases[c].lod, exp2f(cases[c].lod)/4);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         uint8_t pixel[4]; read_center(pixel, W, H);
         const unsigned r = mode == 3 ? 128 : cases[c].r;
         const unsigned g = mode == 3 ? 128 : cases[c].g;
         const unsigned a = mode == 3 ? 255 : cases[c].a;
         CHECK(near(pixel, r, g, cases[c].b) && abs((int)pixel[3]-(int)a) <= 2,
               "mip border shape=%u mode=%u case=%u: %u,%u,%u,%u", shape, mode, c,
               pixel[0], pixel[1], pixel[2], pixel[3]);
      }
      if (mode == 0) {
         p_glTexParameterf(target, GL_TEXTURE_MIN_LOD, 0);
         p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, 2);
         p_glUniform4f(params, 0.5f, 0.5f, 2, 0);
         for (unsigned last = 1; last <= 2; ++last) {
            p_glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, last);
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
            uint8_t pixel[4]; read_center(pixel, W, H);
            CHECK(near(pixel, 0, last == 1 ? 255 : 0, last == 2 ? 255 : 0),
                  "mip border changed view range last=%u: %u,%u,%u,%u",
                  last, pixel[0], pixel[1], pixel[2], pixel[3]);
         }
      }
      if (shape == 2) {
         p_glTexParameterf(target, GL_TEXTURE_MIN_LOD, 0);
         p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, 2);
         p_glUniform4f(extra, 0.125f, 0, 0, 0);
         p_glUniform4f(params, 0.5f, 0.5f, 0.5f, exp2f(0.5f)/4);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         uint8_t pixel[4]; read_center(pixel, W, H);
         /* Offset mode also crosses the x edge of mip one, halving its
          * contribution before interpolation with the z border footprint. */
         CHECK(near(pixel, 128, mode == 3 ? 48 : 96, 0) &&
               abs((int)pixel[3]-(mode == 3 ? 175 : 223)) <= 2,
               "mip border third axis mode=%u: %u,%u,%u,%u", mode,
               pixel[0], pixel[1], pixel[2], pixel[3]);
      }
      if (mode < 3) {
         p_glUniform4f(extra, shape == 1 ? 2.0f : 0.5f, 0, 0, 0);
         p_glTexParameterf(target, GL_TEXTURE_MIN_LOD, 0);
         p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, 2);
         for (unsigned filter = 0; filter < 2; ++filter) {
            p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER,
               filter ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_LINEAR);
            p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, filter ? GL_LINEAR : GL_NEAREST);
            const float lod = filter ? 0.75f : 0.5f;
            p_glUniform4f(params, 0.125f, 0.5f, lod, exp2f(lod)/4);
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
            uint8_t pixel[4]; read_center(pixel, W, H);
            CHECK(near(pixel, filter ? 0 : 128, filter ? 191 : 128, 0) &&
                  abs((int)pixel[3]-(filter ? 191 : 255)) <= 2,
                  "mip border shape=%u mode=%u filter=%u: %u,%u,%u,%u",
                  shape, mode, filter, pixel[0], pixel[1], pixel[2], pixel[3]);
         }
         p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
         p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      }
      p_glUseProgram(0); p_glDeleteProgram(prog);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "mip border context failed");
   p_glDeleteTextures(1, &texture);
   p_glBindVertexArray(0); p_glDeleteVertexArrays(1, &vao);
}

/* Level one has a vertical step. Turning the footprint changes the
 * filtered value there even when both directions choose the same mip. */
static void
border_mip_chain(GLuint name, bool depth)
{
   p_glBindTexture(GL_TEXTURE_2D, name);
   for (unsigned level = 0; level <= 6; ++level) {
      const unsigned size = 64 >> level;
      uint16_t z[64 * 64];
      uint8_t red[64 * 64];
      const uint8_t flat = level == 0 ? 64 : 192;
      for (unsigned i = 0; i < size * size; ++i) {
         const bool right = i % size >= size / 2;
         z[i] = right ? UINT16_MAX : 0;
         const uint8_t step = right ? 255 : 0;
         red[i] = level == 1 ? step : flat;
      }
      if (level == 0) {
         /* At a single bright texel a new, full-weight center tap would
          * cause a visible jump as the aspect ratio crosses two. */
         memset(red, 0, size);
         red[size / 2] = 255;
      }
      if (depth)
         p_glTexImage2D(GL_TEXTURE_2D, level, GL_DEPTH_COMPONENT16, size, size,
                       0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, z);
      else
         p_glTexImage2D(GL_TEXTURE_2D, level, GL_R8, size, size,
                       0, GL_RED, GL_UNSIGNED_BYTE, red);
   }
}

static void
border_footprint(void)
{
   const char *vs = "#version 320 es\n"
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1);}";
   const char *fs = "#version 320 es\nprecision highp float;"
      "uniform highp sampler2D tex; uniform vec4 footprint; out vec4 color;"
      "void main(){vec4 t=footprint/64.0;"
      "color=textureGrad(tex,t.xy,vec2(t.z,0),vec2(0,t.w));}";
   const GLuint prog = link_program(vs, fs, "border footprint");
   GLuint vao, sampler, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
   const GLint footprint = p_glGetUniformLocation(prog, "footprint");
   p_glGenTextures(2, textures);
   p_glActiveTexture(GL_TEXTURE0);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   border_mip_chain(textures[0], false);
   border_mip_chain(textures[1], true);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   p_glGenSamplers(1, &sampler);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   p_glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
   p_glBindSampler(0, sampler);

   const struct { bool depth; float aniso, x, dx, dy; int red; } cases[] = {
      {false, 1, 48, 4, 2, 192}, {false, 2, 48, 4, 2, 255},
      {false, 2, 48, 4, 4, 192}, {false, 2, 31, 4, 2, 64},
      {false, 2, 31, 2, 4, 0},   {false, 2, 64, 4, 2, 128},
      {false, 2, 72, 4, 2, 0},   {true, 2, 32, 0.25f, 0.25f, 128},
      {false, 2, 32, 0.25f, 0.25f, 64}, {true, 2, 32, 0.25f, 0.25f, 128},
      {false, 1, 48, 4, 2, 192},
   };
   for (unsigned i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[cases[i].depth]);
      p_glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, cases[i].aniso);
      p_glUniform4f(footprint, cases[i].x, 32, cases[i].dx, cases[i].dy);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t pixel[4];
      read_center(pixel, W, H);
      CHECK(abs((int)pixel[0] - cases[i].red) <= 2,
            "border footprint case %u: red %u expected %d", i, pixel[0], cases[i].red);
   }
   p_glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4);
   const float widths[] = {2.0f - 1.0f/1024, 2.0f, 2.0f + 1.0f/1024};
   for (unsigned i = 0; i < sizeof(widths)/sizeof(widths[0]); ++i) {
      p_glUniform4f(footprint, 32.5f, 0.5f, widths[i], 1);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t pixel[4];
      read_center(pixel, W, H);
      CHECK(abs((int)pixel[0] - 128) <= 2,
            "border footprint transition %u: red %u", i, pixel[0]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "border footprint context failed");
   p_glBindSampler(0, 0);
   p_glDeleteSamplers(1, &sampler);
   p_glDeleteTextures(2, textures);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

static void
mip_border_filtering(void)
{
   for (unsigned shape = 0; shape < 3; ++shape)
      mip_border_filtering_target(shape);
}

static void
texture_query_variants(void)
{
   const char *vs = "#version 320 es\nprecision highp float; precision highp int;"
      "uniform highp isampler2D integerTex; uniform highp sampler2DShadow depthTex;"
      "uniform highp sampler2D colorTex; flat out vec3 result;"
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); ivec2 a=textureSize(integerTex,1);"
      "result=vec3(vec2(a),float(textureSize(depthTex,0).x)+"
      "textureLod(colorTex,vec2(0.5),0.0).r*4.0);}";
   const char *fs = "#version 320 es\nprecision highp float; precision highp int;"
      "uniform highp isampler2D integerTex; uniform highp sampler2DShadow depthTex;"
      "flat in vec3 result; out vec4 color;"
      "void main(){ivec2 a=textureSize(integerTex,1); ivec2 b=textureSize(depthTex,0);"
      "color=vec4(result/255.0,1); if(any(notEqual(ivec2(result.xy),a))||"
      "abs(result.z-float(b.x)-1.0)>0.01)color=vec4(1,0,1,1);}";
   GLuint prog = link_program(vs, fs, "texture query variants"), vao, textures[3];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glUniform1i(p_glGetUniformLocation(prog, "integerTex"), 0);
   p_glUniform1i(p_glGetUniformLocation(prog, "depthTex"), 1);
   p_glUniform1i(p_glGetUniformLocation(prog, "colorTex"), 2);
   p_glGenTextures(3, textures);
   for (unsigned i = 0; i < 3; ++i) {
      p_glActiveTexture(GL_TEXTURE0+i);
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   }
   const uint8_t color[] = {64,0,0,255};
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, color);
   const unsigned widths[] = {8,16,8};
   for (unsigned draw = 0; draw < 3; ++draw) {
      const unsigned w = widths[draw];
      p_glActiveTexture(GL_TEXTURE0);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8I, w, w/2, 0, GL_RGBA_INTEGER, GL_BYTE, NULL);
      p_glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8I, w/2, w/4, 0, GL_RGBA_INTEGER, GL_BYTE, NULL);
      p_glActiveTexture(GL_TEXTURE1);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, w+2, 3, 0,
                    GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, NULL);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t pixel[4]; read_center(pixel, W, H);
      CHECK(near(pixel, w/2, w/4, w+3),
            "texture query variants draw=%u: %u,%u,%u,%u", draw,
            pixel[0], pixel[1], pixel[2], pixel[3]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "texture query variants context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(3, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glActiveTexture(GL_TEXTURE0);
}

static void
independent_samplers(void)
{
   GLint units = 0;
   p_glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
   CHECK(units >= 16 && units <= 32, "fragment sampler unit count: %d", units);
   if (units < 16 || units > 32)
      return;
   char fs[4096];
   int at = snprintf(fs, sizeof(fs), "#version 320 es\nprecision highp float;"
      "uniform sampler2D tex[%d]; layout(location=0) out vec4 color;"
      "void main(){color=vec4(0);", units);
   for (int i = 0; i < units; ++i)
      at += snprintf(fs + at, sizeof(fs) - at,
         "color+=texture(tex[%d],vec2(0.5))/%d.0;", i, units);
   snprintf(fs + at, sizeof(fs) - at, "}");
   const char *vs = "#version 320 es\nvoid main(){int i=gl_VertexID%3;"
      "gl_Position=vec4(i==1?3.0:-1.0,i==2?3.0:-1.0,0,1);}";
   GLuint prog = link_program(vs, fs, "independent samplers"), textures[32];
   p_glUseProgram(prog);
   p_glGenTextures(units, textures);
   const GLenum wraps[] = { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT };
   int sum[3] = {0};
   for (int i = 0; i < units; ++i) {
      p_glActiveTexture(GL_TEXTURE0 + i);
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      const uint8_t color[] = { 8 + i * 7, 247 - i * 7, i * 5, 255 };
      for (unsigned c = 0; c < 3; ++c) sum[c] += color[c];
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, color);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (i / 9) & 1 ? GL_LINEAR : GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (i / 18) & 1 ? GL_LINEAR : GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wraps[i % 3]);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wraps[(i / 3) % 3]);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, wraps[(i / 9) % 3]);
      char name[24]; snprintf(name, sizeof(name), "tex[%d]", i);
      p_glUniform1i(p_glGetUniformLocation(prog, name), i);
   }
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t px[4]; read_center(px, W, H);
   CHECK(near(px, (sum[0] + units / 2) / units, (sum[1] + units / 2) / units,
              (sum[2] + units / 2) / units),
         "independent samplers (%d): %u,%u,%u,%u", units, px[0], px[1], px[2], px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "independent samplers: context failed");
   p_glDeleteTextures(units, textures);
   p_glActiveTexture(GL_TEXTURE0);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
}

static void
layered_pbo_upload(void)
{
   enum { width = 11, height = 11, layers = 12, slice = width * height * 4 };
   uint8_t source[slice * layers], result[slice];
   const GLenum targets[] = { GL_TEXTURE_3D, GL_TEXTURE_2D_ARRAY, GL_TEXTURE_CUBE_MAP_ARRAY };
   GLuint pbo, fbo, textures[3];
   p_glGenBuffers(1, &pbo);
   p_glGenFramebuffers(1, &fbo);
   p_glGenTextures(3, textures);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   for (unsigned t = 0; t < 3; ++t) {
      p_glBindTexture(targets[t], textures[t]);
      for (unsigned round = 0; round < 2; ++round) {
         for (unsigned z = 0; z < layers; ++z)
            for (unsigned y = 0; y < height; ++y)
               for (unsigned x = 0; x < width; ++x) {
                  uint8_t *p = source + z * slice + (y * width + x) * 4;
                  p[0] = 13 + z * 17;
                  p[1] = 211 - z * 7;
                  p[2] = (x * 19 + y * 11) & 255;
                  p[3] = 255;
                  if (round) { uint8_t tmp = p[0]; p[0] = p[2]; p[2] = tmp; }
               }
         p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
         p_glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof(source), source, GL_STATIC_DRAW);
         if (!round)
            p_glTexImage3D(targets[t], 0, GL_RGBA8, width, height, layers, 0,
                           GL_RGBA, GL_UNSIGNED_BYTE, NULL);
         else
            p_glTexSubImage3D(targets[t], 0, 0, 0, 0, width, height, layers,
                              GL_RGBA, GL_UNSIGNED_BYTE, NULL);
         p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         for (unsigned z = 0; z < layers; ++z) {
            p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, textures[t], 0, z);
            CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                  "PBO layer framebuffer target=%x layer=%u", targets[t], z);
            memset(result, 0, sizeof(result));
            p_glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, result);
            CHECK(memcmp(result, source + z * slice, slice) == 0,
                  "PBO layer data target=%x layer=%u round=%u", targets[t], z, round);
         }
         p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
         CHECK(p_glGetError() == GL_NO_ERROR, "PBO upload GL error target=%x round=%u", targets[t], round);
      }
   }
   p_glDeleteTextures(3, textures);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteBuffers(1, &pbo);
}

/* A one-pixel point: its quad's other lanes are helpers. dFdx/dFdy may be
 * coarse (one row/column of the quad for all four lanes), so which of them
 * sees the live lane depends on where in its quad the pixel lies; the point
 * is drawn at all four quad positions, and the live lane must never read as
 * a helper while some position must see a helper through a derivative.
 */
static void
helper_invocation(void)
{
   const char *fs = "#version 320 es\n"
      "precision highp float; layout(location=0) out vec4 color;"
      "void main(){ float h=gl_HelperInvocation?1.0:0.0;"
      "color=vec4(abs(dFdx(h)),h,abs(dFdy(h)),1); }\n";
   unsigned seen = 0;
   for (int q = 0; q < 4; q++) {
      int x = 32 + (q & 1), y = 24 + (q >> 1);
      char vs[256];
      snprintf(vs, sizeof(vs), "#version 320 es\n"
               "void main(){ gl_Position=vec4(%.9f,%.9f,0,1); gl_PointSize=1.0; }\n",
               (x + 0.5) / 32.0 - 1.0, (y + 0.5) / 24.0 - 1.0);
      GLuint prog = link_program(vs, fs, "helper invocation");
      p_glUseProgram(prog);
      p_glDisable(GL_BLEND);
      p_glClearColor(0, 0, 0, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_POINTS, 0, 1);
      uint8_t px[4] = {0};
      p_glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(px[1] < 8 && px[3] == 255, "helper invocation: live lane at %d,%d reads %u,%u,%u,%u",
            x, y, px[0], px[1], px[2], px[3]);
      seen |= px[0] > 247 || px[2] > 247;
      CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "helper invocation: context failed");
      p_glUseProgram(0);
      p_glDeleteProgram(prog);
   }
   CHECK(seen, "helper invocation derivative: no quad position sees a helper lane");
}

static void
legacy_framebuffer_fetch(void)
{
   const char *vs = "#version 100\nattribute vec2 pos;"
      "void main(){gl_Position=vec4(pos,0,1);}";
   const char *fs = "#version 100\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; void main(){"
      "gl_FragColor=gl_LastFragData[0]+vec4(0.125,0,0,0);}";
   GLuint prog = link_program(vs, fs, "legacy framebuffer fetch"), vao, vbo;
   GLint old_vao = 0, old_vbo = 0;
   p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
   p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &old_vbo);
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &vbo);
   p_glBindBuffer(GL_ARRAY_BUFFER, vbo);
   const float vertices[] = {-1, -1, 3, -1, -1, 3};
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
   GLint pos = p_glGetAttribLocation(prog, "pos");
   CHECK(pos >= 0, "legacy framebuffer fetch position attribute");
   if (pos >= 0) {
      p_glEnableVertexAttribArray(pos);
      p_glVertexAttribPointer(pos, 2, GL_FLOAT, GL_FALSE, 0, NULL);
      p_glUseProgram(prog);
      p_glClearColor(0, 0, 0, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      for (unsigned draw = 0; draw < 3; ++draw)
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4]; read_center(px, W, H);
      CHECK(near(px, 96, 0, 0), "legacy framebuffer fetch: %u,%u,%u,%u", px[0],px[1],px[2],px[3]);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "legacy framebuffer fetch: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(old_vao);
   p_glBindBuffer(GL_ARRAY_BUFFER, old_vbo);
   p_glDeleteBuffers(1, &vbo);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(prog);
}

static void buffer_fetch_beside_framebuffer_fetch(void);

static void
framebuffer_fetch(void)
{
   GLint n = 0;
   bool supported = false;
   p_glGetIntegerv(GL_NUM_EXTENSIONS, &n);
   for (GLint i = 0; i < n; ++i)
      supported |= strcmp((const char *)p_glGetStringi(GL_EXTENSIONS, i),
                          "GL_EXT_shader_framebuffer_fetch") == 0;
   if (!supported) {
      note("coherent framebuffer fetch: unavailable");
      return;
   }
   legacy_framebuffer_fetch();
   if (offers_gl(32))
      buffer_fetch_beside_framebuffer_fetch();
   const char *vs = "#version 300 es\n"
      "void main(){ int i=gl_VertexID%3; vec2 p=vec2(i==1?3.0:-1.0,i==2?3.0:-1.0);"
      "gl_Position=vec4(p,0,1); }\n";
   const char *fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 color;"
      "void main(){ color += vec4(0.125,0.0,0.0,0.0); }\n";
   GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
   GLuint prog = p_glCreateProgram();
   p_glAttachShader(prog, v); p_glAttachShader(prog, f); p_glLinkProgram(prog);
   GLint linked = 0; p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   CHECK(linked, "framebuffer fetch: link failed");
   p_glUseProgram(prog);
   p_glClearColor(0, 0, 0, 1); p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_TRIANGLES, 0, 9);
   uint8_t px[4]; read_center(px, W, H);
   CHECK(near(px, 96, 0, 0), "coherent framebuffer fetch: %u,%u,%u,%u", px[0],px[1],px[2],px[3]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "framebuffer fetch: context failed");
   p_glDeleteProgram(prog); p_glDeleteShader(f);
   const char *mrt = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 c0;"
      "layout(location=1) inout vec4 c1;"
      "void main(){ c0+=vec4(0.125,0,0,0); c1+=vec4(0,0.25,0,0); }\n";
   f = compile(GL_FRAGMENT_SHADER, mrt);
   prog = p_glCreateProgram(); p_glAttachShader(prog,v); p_glAttachShader(prog,f); p_glLinkProgram(prog);
   p_glGetProgramiv(prog,GL_LINK_STATUS,&linked); CHECK(linked,"MRT fetch: link failed");
   p_glUseProgram(prog);
   const char *array_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 c[2];"
      "void main(){ int i=int(gl_FragCoord.x)&1; c[i]+=i==0?vec4(0.125,0,0,0):vec4(0,0.25,0,0); }";
   GLuint array_prog=link_program(vs,array_fs,"array fetch");
   const char *sample_vs = "#version 320 es\n"
      "void main(){ int i=gl_VertexID%3; gl_Position=vec4(i==1?3.0:-1.0,i==2?3.0:-1.0,0,1); }";
   const char *sample_fs = "#version 320 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 c;"
      "void main(){ c.r+=float(gl_SampleID+1)*0.125; }";
   GLuint sample_prog=link_program(sample_vs,sample_fs,"per-sample fetch");
   const char *readonly_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 source;"
      "layout(location=1) out vec4 destination; void main(){ destination=source+vec4(0.125,0,0,0); }";
   GLuint readonly_prog=link_program(vs,readonly_fs,"readonly fetch");
   const GLenum buffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
   GLuint fb[2], tex[3]; p_glGenFramebuffers(2,fb); p_glGenTextures(3,tex);
   p_glBindFramebuffer(GL_FRAMEBUFFER,fb[1]);
   p_glBindTexture(GL_TEXTURE_2D,tex[2]);
   /* Resolve into level zero of a mipmapped texture, not a default view of
    * all its levels. Pixel checks below also catch a discarded invalid pass. */
   unsigned levels = 1;
   for (unsigned size = W > H ? W : H; size > 1; size >>= 1) ++levels;
   p_glTexStorage2D(GL_TEXTURE_2D,levels,GL_RGBA8,W,H);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex[2],0);
   for (unsigned samples = 1; samples <= 4; samples += 3) {
      const GLenum target = samples == 1 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE;
      p_glBindFramebuffer(GL_FRAMEBUFFER,fb[0]);
      for (unsigned i=0;i<2;++i) {
         p_glBindTexture(target,tex[i]);
         if (samples == 1)
            p_glTexImage2D(target,0,GL_RGBA8,W,H,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
         else
            p_glTexStorage2DMultisample(target,4,GL_RGBA8,W,H,GL_TRUE);
         p_glFramebufferTexture2D(GL_FRAMEBUFFER,buffers[i],target,tex[i],0);
      }
      p_glDrawBuffers(2,buffers);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"MRT fetch framebuffer");
      p_glClear(GL_COLOR_BUFFER_BIT); p_glDrawArrays(GL_TRIANGLES,0,9);
      for (unsigned i=0;i<2;++i) {
         p_glReadBuffer(buffers[i]);
         if (samples == 4) {
            p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb[1]);
            p_glBlitFramebuffer(0,0,W,H,0,0,W,H,GL_COLOR_BUFFER_BIT,GL_NEAREST);
            p_glBindFramebuffer(GL_READ_FRAMEBUFFER,fb[1]);
         }
         read_center(px,W,H);
         CHECK(near(px,i==0?96:0,i==1?192:0,0),"MRT fetch %ux RT%u: %u,%u,%u,%u",
               samples,i,px[0],px[1],px[2],px[3]);
         p_glBindFramebuffer(GL_FRAMEBUFFER,fb[0]);
      }
      if (samples==1) {
         p_glUseProgram(readonly_prog); p_glClearColor(0.25,0,0,1); p_glClear(GL_COLOR_BUFFER_BIT);
         p_glDrawArrays(GL_TRIANGLES,0,9);
         for (unsigned i=0;i<2;++i) {
            p_glReadBuffer(buffers[i]); read_center(px,W,H);
            CHECK(near(px,i==0?64:96,0,0),"readonly fetch RT%u: %u,%u,%u,%u",
                  i,px[0],px[1],px[2],px[3]);
         }
         p_glClearColor(0,0,0,1);
         p_glUseProgram(array_prog); p_glClear(GL_COLOR_BUFFER_BIT);
         p_glDrawArrays(GL_TRIANGLES,0,9);
         for (unsigned i=0;i<2;++i) {
            p_glReadBuffer(buffers[i]);
            p_glReadPixels(W/2+i,H/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
            CHECK(near(px,i==0?96:0,i==1?192:0,0),"array fetch RT%u: %u,%u,%u,%u",
                  i,px[0],px[1],px[2],px[3]);
         }
         p_glUseProgram(prog);
      } else {
         p_glUseProgram(sample_prog); p_glClear(GL_COLOR_BUFFER_BIT);
         p_glDrawArrays(GL_TRIANGLES,0,9);
         p_glReadBuffer(GL_COLOR_ATTACHMENT0); p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb[1]);
         p_glBlitFramebuffer(0,0,W,H,0,0,W,H,GL_COLOR_BUFFER_BIT,GL_NEAREST);
         p_glBindFramebuffer(GL_READ_FRAMEBUFFER,fb[1]); read_center(px,W,H);
         CHECK(near(px,200,0,0),"per-sample fetch: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
         p_glBindFramebuffer(GL_FRAMEBUFFER,fb[0]); p_glUseProgram(prog);
      }
      p_glBindTexture(target,0);
      // A texture's target is immutable; make new objects for the MSAA pass.
      if (samples == 1) { p_glDeleteTextures(2,tex); p_glGenTextures(2,tex); }
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER,0);
   p_glDeleteFramebuffers(2,fb); p_glDeleteTextures(3,tex);
   CHECK(p_glGetError()==GL_NO_ERROR && !wink_device_lost(),"MRT fetch context failed");
   p_glUseProgram(0); p_glDeleteProgram(prog); p_glDeleteShader(v); p_glDeleteShader(f);
   p_glDeleteProgram(array_prog);
   p_glDeleteProgram(sample_prog);
   p_glDeleteProgram(readonly_prog);

   const char *inst_vs = "#version 300 es\n"
      "flat out int instance; void main(){ int i=gl_VertexID%3;"
      "gl_Position=vec4(i==1?3.0:-1.0,i==2?3.0:-1.0,0,1); instance=gl_InstanceID; }";
   const char *inst_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; flat in int instance; layout(location=0) inout vec4 c;"
      "void main(){ c.r=c.r*0.5+float(instance+1)*0.125; }";
   prog = link_program(inst_vs, inst_fs, "instanced fetch");
   p_glUseProgram(prog); p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArraysInstanced(GL_TRIANGLES,3,3,3); read_center(px,W,H);
   CHECK(near(px,136,0,0),"instanced fetch: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   GLuint indices; const uint16_t elements[] = {3,4,5};
   p_glGenBuffers(1,&indices); p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(elements),elements,GL_STATIC_DRAW);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawElementsInstanced(GL_TRIANGLES,3,GL_UNSIGNED_SHORT,NULL,3); read_center(px,W,H);
   CHECK(near(px,136,0,0),"indexed instanced fetch: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,0); p_glDeleteBuffers(1,&indices);
   p_glDeleteProgram(prog);
   const char *strip_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 c;"
      "void main(){ c+=gl_FrontFacing?vec4(0.125,0,0,0):vec4(0,0,0.125,0); }";
   prog = link_program(vs,strip_fs,"strip fetch"); p_glUseProgram(prog);
   p_glClear(GL_COLOR_BUFFER_BIT); p_glDrawArrays(GL_TRIANGLE_STRIP,0,6); read_center(px,W,H);
   CHECK(near(px,64,0,64),"strip fetch winding: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   p_glClear(GL_COLOR_BUFFER_BIT); p_glEnable(GL_CULL_FACE);
   p_glDrawArrays(GL_TRIANGLE_STRIP,0,6); p_glDisable(GL_CULL_FACE); read_center(px,W,H);
   CHECK(near(px,64,0,0),"strip fetch culling: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   p_glDeleteProgram(prog);

   uint8_t gradient[W*H*4];
   for (unsigned y=0;y<H;++y) for(unsigned x=0;x<W;++x) {
      unsigned at=(y*W+x)*4;
      gradient[at]=(y%4)*32; gradient[at+1]=(x%4)*32;
      gradient[at+2]=0; gradient[at+3]=255;
   }
   p_glGenTextures(1,tex); p_glGenFramebuffers(1,fb);
   p_glBindTexture(GL_TEXTURE_2D,tex[0]);
   p_glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,W,H,0,GL_RGBA,GL_UNSIGNED_BYTE,gradient);
   p_glBindFramebuffer(GL_FRAMEBUFFER,fb[0]);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex[0],0);
   prog=link_program(vs,fs,"coordinate fetch"); p_glUseProgram(prog);
   p_glDrawArrays(GL_TRIANGLES,0,9);
   p_glReadPixels(9,10,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
   CHECK(near(px,160,32,0),"fetch coordinates: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   p_glDeleteProgram(prog);
   /* Application texture-unit swizzles must not affect the driver's
    * destination snapshot. Skia samples alpha masks and YUV planes while
    * using framebuffer fetch for advanced blending. */
   const char *swizzled_sample_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; uniform sampler2D tex; layout(location=0) inout vec4 c;"
      "void main(){ c+=vec4(0,texture(tex,vec2(0.5)).r*0.25,0,0); }";
   GLuint sampled;
   const uint8_t half_red = 128;
   p_glGenTextures(1,&sampled); p_glBindTexture(GL_TEXTURE_2D,sampled);
   p_glTexImage2D(GL_TEXTURE_2D,0,GL_R8,1,1,0,GL_RED,GL_UNSIGNED_BYTE,&half_red);
   p_glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
   prog=link_program(vs,swizzled_sample_fs,"fetch with swizzled sampler"); p_glUseProgram(prog);
   p_glUniform1i(p_glGetUniformLocation(prog,"tex"),0);
   for (unsigned remap=0;remap<2;++remap) {
      p_glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_G,remap?GL_ZERO:GL_RED);
      p_glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_B,remap?GL_ONE:GL_RED);
      p_glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_A,remap?GL_RED:GL_ONE);
      p_glClearColor(0.25,0.5,0.75,1); p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES,0,3); read_center(px,W,H);
      CHECK(near(px,64,160,191) && px[3]==255,
            "fetch with sampler swizzle %u: %u,%u,%u,%u",remap,px[0],px[1],px[2],px[3]);
   }
   p_glClearColor(0,0,0,1);
   p_glDeleteProgram(prog); p_glDeleteTextures(1,&sampled);
   p_glBindTexture(GL_TEXTURE_2D,tex[0]);
   const char *uint_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; precision highp int; layout(location=0) inout uvec4 c;"
      "void main(){ c.r+=1u; }";
   uint32_t initial[W*H];
   for (unsigned i=0;i<W*H;++i) initial[i]=1;
   p_glTexImage2D(GL_TEXTURE_2D,0,GL_R32UI,W,H,0,GL_RED_INTEGER,GL_UNSIGNED_INT,initial);
   prog=link_program(vs,uint_fs,"integer fetch"); p_glUseProgram(prog);
   p_glDrawArrays(GL_TRIANGLES,0,9);
   uint32_t integer=0; p_glReadPixels(9,10,1,1,GL_RED_INTEGER,GL_UNSIGNED_INT,&integer);
   CHECK(integer==4,"integer fetch: %u, want 4",integer);
   p_glDeleteProgram(prog);
   uint8_t red[W*H]={0};
   p_glTexImage2D(GL_TEXTURE_2D,0,GL_R8,W,H,0,GL_RED,GL_UNSIGNED_BYTE,red);
   const char *red_fs = "#version 300 es\n"
      "#extension GL_EXT_shader_framebuffer_fetch : require\n"
      "precision highp float; layout(location=0) inout vec4 c;"
      "void main(){ c.r=(c.g==0.0&&c.b==0.0&&c.a==1.0)?c.r+0.125:0.0; }";
   prog=link_program(vs,red_fs,"single channel fetch"); p_glUseProgram(prog);
   p_glDrawArrays(GL_TRIANGLES,0,9); read_center(px,W,H);
   CHECK(near(px,96,0,0),"single channel fetch: %u,%u,%u,%u",px[0],px[1],px[2],px[3]);
   p_glBindFramebuffer(GL_FRAMEBUFFER,0); p_glDeleteFramebuffers(1,fb); p_glDeleteTextures(1,tex);
   p_glUseProgram(0); p_glDeleteProgram(prog);
   CHECK(p_glGetError()==GL_NO_ERROR && !wink_device_lost(),"ordered fetch context failed");
}

/* Buffer uploads bigger than one glthread command (8 KiB): with GL on the main
 * thread they are sent along as a copy, and the application rewrites its memory
 * the moment each call returns, as here. A 64 KiB vertex buffer filled with
 * glBufferData (left and right quads), drawn; then a 20 KiB glBufferSubData
 * that also places a middle quad at vertex 1000, drawn again. */
static void
big_uploads(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: compat context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   char name[96];
   enum { N = 64 * 1024 / (5 * sizeof(float)) };
   const size_t bytes = N * 5 * sizeof(float);
   float *v = calloc(N * 5, sizeof(float));
   GLuint buf = 0;
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glGenBuffers(1, &buf);
   p_glBindBuffer(GL_ARRAY_BUFFER, buf);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0, 0, 0, 1);
   p_glEnableClientState(GL_VERTEX_ARRAY);
   p_glEnableClientState(GL_COLOR_ARRAY);
   p_glVertexPointer(2, GL_FLOAT, 5 * sizeof(float), (const void *)0);
   p_glColorPointer(3, GL_FLOAT, 5 * sizeof(float),
                    (const void *)(2 * sizeof(float)));

   client_quad(v, 0, 1, 0, 0);          /* vertices 0..3: left, red */
   client_quad(v + 4 * 5, 2, 0, 1, 0);  /* 4..7: right, green */
   p_glBufferData(GL_ARRAY_BUFFER, bytes, v, GL_STREAM_DRAW);
   memset(v, 0xff, bytes);              /* rewritten after the call */
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_QUADS, 0, 8);
   static const int want_data[3][3] = { {255, 0, 0}, {0, 0, 0}, {0, 255, 0} };
   snprintf(name, sizeof(name), "%s big BufferData", label);
   check_thirds(name, want_data);

   memset(v, 0, bytes);
   client_quad(v, 0, 1, 0, 0);
   client_quad(v + 4 * 5, 2, 0, 1, 0);
   client_quad(v + 1000 * 5, 1, 1, 1, 0);   /* 1000..1003: middle, yellow */
   p_glBufferSubData(GL_ARRAY_BUFFER, 0, 1004 * 5 * sizeof(float), v);
   memset(v, 0xff, bytes);                  /* rewritten after the call */
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glDrawArrays(GL_QUADS, 0, 8);
   p_glDrawArrays(GL_QUADS, 1000, 4);
   static const int want_sub[3][3] = { {255, 0, 0}, {255, 255, 0}, {0, 255, 0} };
   snprintf(name, sizeof(name), "%s big BufferSubData", label);
   check_thirds(name, want_sub);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s big uploads: GL error 0x%x", label, err);
   p_glDisableClientState(GL_COLOR_ARRAY);
   p_glDisableClientState(GL_VERTEX_ARRAY);
   p_glBindBuffer(GL_ARRAY_BUFFER, 0);
   p_glDeleteBuffers(1, &buf);
   free(v);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* State glthread answers itself rather than asking the driver thread: with GL
 * on the main thread a wrong answer here is a wrong cached value, not a wait. */
static void
glthread_queries(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: compat context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   GLint v = -1;
   p_glGetIntegerv(GL_FOG_MODE, &v);
   CHECK(v == GL_EXP, "%s: initial fog mode 0x%x", label, v);
   p_glFogi(GL_FOG_MODE, GL_LINEAR);
   p_glGetIntegerv(GL_FOG_MODE, &v);
   CHECK(v == GL_LINEAR, "%s: fog mode 0x%x after glFogi", label, v);
   p_glPushAttrib(GL_FOG_BIT);
   p_glFogi(GL_FOG_MODE, GL_EXP2);
   p_glGetIntegerv(GL_FOG_MODE, &v);
   CHECK(v == GL_EXP2, "%s: fog mode 0x%x inside push", label, v);
   p_glPopAttrib();
   p_glGetIntegerv(GL_FOG_MODE, &v);
   CHECK(v == GL_LINEAR, "%s: fog mode 0x%x after pop", label, v);

   /* The parameters and the enable Sodium reads every pass. */
   GLfloat f[4] = {0};
   GLboolean b = GL_TRUE;
   p_glGetBooleanv(GL_FOG, &b);
   CHECK(b == GL_FALSE && !p_glIsEnabled(GL_FOG), "%s: fog enabled at start", label);
   static const GLfloat color[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
   p_glEnable(GL_FOG);
   p_glFogf(GL_FOG_START, 16.0f);
   p_glFogf(GL_FOG_END, 192.0f);
   p_glFogfv(GL_FOG_COLOR, color);
   p_glGetBooleanv(GL_FOG, &b);
   CHECK(b == GL_TRUE && p_glIsEnabled(GL_FOG), "%s: fog not enabled after glEnable", label);
   p_glGetFloatv(GL_FOG_START, f);
   CHECK(f[0] == 16.0f, "%s: fog start %f", label, f[0]);
   p_glGetFloatv(GL_FOG_END, f);
   CHECK(f[0] == 192.0f, "%s: fog end %f", label, f[0]);
   p_glGetFloatv(GL_FOG_COLOR, f);
   CHECK(f[0] == 0.25f && f[1] == 0.5f && f[2] == 0.75f && f[3] == 1.0f,
         "%s: fog color %f,%f,%f,%f", label, f[0], f[1], f[2], f[3]);
   p_glPushAttrib(GL_FOG_BIT);
   p_glDisable(GL_FOG);
   p_glFogf(GL_FOG_END, 8.0f);
   p_glPopAttrib();
   p_glGetFloatv(GL_FOG_END, f);
   CHECK(f[0] == 192.0f && p_glIsEnabled(GL_FOG), "%s: fog end %f / enable after pop", label, f[0]);
   p_glDisable(GL_FOG);
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &v);
   CHECK(v == 0, "%s: vertex array binding %d, want 0", label, v);
   p_glBindVertexArray(vao);
   p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &v);
   CHECK(v == (GLint)vao, "%s: vertex array binding %d, want %u", label, v, vao);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s glthread queries: GL error 0x%x", label, err);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* Sync objects the way Minecraft 26.2's GlCommandEncoder uses them -- a fence a
 * frame, waited on two frames later with FLUSH_COMMANDS_BIT and no timeout, and
 * a timeout-0 poll -- plus the calls that stay synchronous. With GL on the main
 * thread FenceSync and ClientWaitSync are answered on this thread
 * (WINK_ASYNC_FENCE, glthread.c); the answers must be what GL allows, and the
 * objects must stay valid until deleted. */
static void
sync_objects(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: core context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   GLsync fences[6] = {0};
   for (unsigned frame = 0; frame < 6; ++frame) {
      p_glClearColor(frame / 6.0f, 0.0f, 0.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      fences[frame] = p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
      CHECK(fences[frame], "%s sync: FenceSync returned 0 (frame %u)", label, frame);
      CHECK(p_glIsSync(fences[frame]), "%s sync: IsSync false (frame %u)", label, frame);
      GLenum poll = p_glClientWaitSync(fences[frame], 0, 0);
      CHECK(poll == GL_ALREADY_SIGNALED || poll == GL_TIMEOUT_EXPIRED,
            "%s sync: timeout-0 poll 0x%x (frame %u)", label, poll, frame);
      if (frame >= 2) {
         GLenum r = p_glClientWaitSync(fences[frame - 2], GL_SYNC_FLUSH_COMMANDS_BIT,
                                       GL_TIMEOUT_IGNORED);
         CHECK(r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED,
               "%s sync: wait answered 0x%x (frame %u)", label, r, frame);
         p_glDeleteSync(fences[frame - 2]);
         fences[frame - 2] = 0;
      }
   }
   /* Waited for, it is signalled from then on; a finite timeout too. */
   GLenum r = p_glClientWaitSync(fences[5], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
   CHECK(r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED,
         "%s sync: finite wait answered 0x%x", label, r);
   r = p_glClientWaitSync(fences[5], 0, 0);
   CHECK(r == GL_ALREADY_SIGNALED, "%s sync: after a wait, a poll answered 0x%x", label, r);
   GLint value = 0;
   GLsizei length = 0;
   p_glGetSynciv(fences[5], GL_SYNC_STATUS, 1, &length, &value);
   CHECK(length == 1 && value == GL_SIGNALED, "%s sync: SYNC_STATUS %d (%d values)", label, value, length);
   p_glWaitSync(fences[4], 0, GL_TIMEOUT_IGNORED);
   p_glDeleteSync(fences[4]);
   p_glDeleteSync(fences[5]);
   CHECK(!p_glIsSync(fences[5]), "%s sync: IsSync true after DeleteSync", label);
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s sync: GL error 0x%x", label, err);
   /* An invalid name gets the synchronous path's error. */
   r = p_glClientWaitSync((GLsync)(uintptr_t)0x10, 0, 0);
   err = p_glGetError();
   CHECK(r == GL_WAIT_FAILED && err == GL_INVALID_VALUE,
         "%s sync: bad name answered 0x%x, error 0x%x", label, r, err);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* Texture uploads from client memory, the way Minecraft uploads its animated
 * sprites and lightmap: with GL on the main thread they are sent along as a
 * copy, and the application rewrites its pixels the moment each call returns.
 * A row length and skip make the copied span differ from the image. */
static void
client_textures(const char *label, wink_surface *surface)
{
   static const char *vs =
      "#version 330 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "uniform sampler2D tex;\n"
      "out vec4 color;\n"
      "void main() { color = texture(tex, vec2(0.5)); }\n";
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: compat context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   char name[96];
   GLuint prog = link_program(vs, fs, label);
   GLuint vao = 0, tex = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glUseProgram(prog);
   p_glViewport(0, 0, W, H);
   /* 8x8 RGBA, every texel the same colour. */
   static uint8_t px[16 * 16 * 4];
   for (int i = 0; i < 8 * 8; ++i) {
      px[i * 4 + 0] = 255; px[i * 4 + 1] = 0; px[i * 4 + 2] = 0; px[i * 4 + 3] = 255;
   }
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
   memset(px, 0x80, sizeof(px));             /* rewritten after the call */
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t got[4];
   read_center(got, W, H);
   snprintf(name, sizeof(name), "%s client TexImage2D", label);
   CHECK(near(got, 255, 0, 0), "%s read %u,%u,%u, want 255,0,0", name, got[0], got[1], got[2]);

   /* A 16-wide source, skipping 4 rows and 2 texels, into the whole texture. */
   for (int i = 0; i < 16 * 16; ++i) {
      px[i * 4 + 0] = 0; px[i * 4 + 1] = 255; px[i * 4 + 2] = 0; px[i * 4 + 3] = 255;
   }
   p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 16);
   p_glPixelStorei(GL_UNPACK_SKIP_ROWS, 4);
   p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, 2);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, px);
   memset(px, 0x80, sizeof(px));             /* rewritten after the call */
   p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
   p_glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
   p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   read_center(got, W, H);
   snprintf(name, sizeof(name), "%s client TexSubImage2D", label);
   CHECK(near(got, 0, 255, 0), "%s read %u,%u,%u, want 0,255,0", name, got[0], got[1], got[2]);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s client textures: GL error 0x%x", label, err);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteTextures(1, &tex);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

#ifdef __EMSCRIPTEN__
/* library_wink_test.js: WebGPU errors so far, which no GL call reports. */
int wink_test_webgpu_errors(void);
#else
static int wink_test_webgpu_errors(void) { return 0; }
#endif

/* Targets without alpha, as wined3d uses them: a GL_RGB8 colour buffer is an
 * RGBX format, stored as RGBA because WebGPU has none without alpha, and GL
 * says its destination alpha reads as one whatever the bytes hold. A draw
 * with alpha 0 and no blending fills the stored alpha with zero; a draw
 * blended by GL_DST_ALPHA must still come out at full strength. (st/mesa
 * rewrites the factors itself for a base format without alpha, so this
 * holds today; it is here so it keeps holding.)
 *
 * And glClearTexImage on a multisampled texture, which wined3d does to its
 * 1x1 dummy textures: WebGPU copies into no multisampled texture, so a clear
 * done as an upload is a validation error that no GL call reports. */
static void
alphaless_targets(const char *label, wink_surface *surface)
{
   static const char *vs =
      "#version 330 core\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "uniform vec4 c;\n"
      "out vec4 color;\n"
      "void main() { color = c; }\n";
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: core context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   const int errors_before = wink_test_webgpu_errors();
   GLuint prog = link_program(vs, fs, label);
   const GLint c = p_glGetUniformLocation(prog, "c");
   GLuint vao = 0, tex = 0, fbo = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &tex);
   p_glBindTexture(GL_TEXTURE_2D, tex);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, W, H, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "%s: RGB8 framebuffer incomplete", label);
   p_glViewport(0, 0, W, H);
   p_glUseProgram(prog);
   p_glDisable(GL_BLEND);
   p_glUniform4f(c, 0.0f, 0.0f, 1.0f, 0.0f);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glEnable(GL_BLEND);
   p_glBlendFunc(GL_DST_ALPHA, GL_ZERO);
   p_glUniform4f(c, 1.0f, 0.5f, 0.25f, 1.0f);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   uint8_t got[4];
   read_center(got, W, H);
   CHECK(near(got, 255, 128, 64), "%s: RGB8 target blended by GL_DST_ALPHA read %u,%u,%u, want 255,128,64",
         label, got[0], got[1], got[2]);
   /* ONE_MINUS_DST_ALPHA is zero there: the colour is kept as it was. */
   p_glBlendFunc(GL_ONE_MINUS_DST_ALPHA, GL_ONE);
   p_glUniform4f(c, 0.0f, 1.0f, 0.0f, 1.0f);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   read_center(got, W, H);
   CHECK(near(got, 255, 128, 64), "%s: RGB8 target blended by GL_ONE_MINUS_DST_ALPHA read %u,%u,%u, want 255,128,64",
         label, got[0], got[1], got[2]);
   p_glDisable(GL_BLEND);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);

   GLuint ms = 0;
   p_glGenTextures(1, &ms);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, ms);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 1, 1, GL_TRUE);
   static const uint8_t black[4] = {0, 0, 0, 255};
   p_glClearTexImage(ms, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
   /* A readback, not glFinish: it waits for the GPU on the event loop, which
    * is where the error event is delivered. */
   read_center(got, W, H);
   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s: alpha-less targets: GL error 0x%x", label, err);
   const int errors = wink_test_webgpu_errors() - errors_before;
   CHECK(errors == 0, "%s: glClearTexImage of a multisampled texture: %d WebGPU errors", label, errors);

   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &tex);
   p_glDeleteTextures(1, &ms);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* texelFetch outside its texture reads zero (OpenGL 4.6, section 11.1.3.2).
 *
 * A stored texel is (1 + x + 8 y + 32 layer + 128 sample + 512 level, 2, 3, 4),
 * so a wrong answer names the texel it came from. The zero is a texel too: in a
 * red format its alpha reads one. An incomplete texture has no texel at all and
 * reads (0, 0, 0, 1) everywhere. */
enum {
   FETCH_POINTS = 20,
   FETCH_WIDTH = 8,
   FETCH_HEIGHT = 4,
   FETCH_LAYERS = 3,
   FETCH_LEVELS = 3,
   FETCH_TEXELS = FETCH_WIDTH * FETCH_HEIGHT * FETCH_LAYERS,
   FETCH_LAST = -1,
};

struct fetch_point {
   int p[4];
   int id;     /* zero for a point outside the texture */
};

struct fetch_case {
   const char *name, *sampler, *fetch;
   GLenum target;
   GLenum format;
   enum {
      FETCH_WHOLE,
      FETCH_BASE_LEVEL,
      FETCH_VIEW,
      FETCH_SMALL,        /* two rows and two layers, or half the buffer */
      FETCH_ONE_TEXEL,
      FETCH_INCOMPLETE,   /* lacks the levels its filter asks for */
   } shape;
   int samples;
   struct fetch_point points[FETCH_POINTS];
};

#define FETCH_LINE(size)                                                       \
   {{0}, 1}, {{(size) - 1}, (size)}, {{-1}, 0}, {{size}, 0},                    \
   {{INT32_MAX}, 0}, {{INT32_MIN}, 0}
#define FETCH_PLANE                                                            \
   {{0}, 1}, {{7, 3}, 32}, {{-1, 0}, 0}, {{8, 0}, 0}, {{0, -1}, 0}, {{0, 4}, 0}, \
   {{INT32_MAX, 3}, 0}, {{7, INT32_MIN}, 0}
#define FETCH_MIPS                                                             \
   {{3, 1, 0, 1}, 524}, {{4, 1, 0, 1}, 0}, {{3, 2, 0, 1}, 0},                   \
   {{1, 0, 0, 2}, 1026}, {{2, 0, 0, 2}, 0}, {{0, 1, 0, 2}, 0},                  \
   {{0, 0, 0, 3}, 0}, {{0, 0, 0, -1}, 0}, {{0, 0, 0, INT32_MAX}, 0}
#define FETCH_ALL_OUTSIDE                                                      \
   {{0}, 0}, {{1, 1}, 0}, {{100}, 0}, {{-1}, 0}, {{0, 0, 0, 1}, 0}, {{0, 0, 0, -1}, 0}
#define FETCH_END {{0}, FETCH_LAST}

static const struct fetch_case fetch_cases[] = {
   {"2d", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_WHOLE, 0,
    {FETCH_PLANE, FETCH_MIPS, FETCH_END}},
   {"2d int", "isampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32I, FETCH_WHOLE, 0,
    {FETCH_PLANE, FETCH_MIPS, FETCH_END}},
   {"2d uint", "usampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA16UI, FETCH_WHOLE, 0,
    {FETCH_PLANE, FETCH_MIPS, FETCH_END}},
   {"2d red", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_R32F, FETCH_WHOLE, 0,
    {FETCH_PLANE, FETCH_MIPS, FETCH_END}},
   {"2d constant level", "sampler2D", "texelFetch(tex,p.xy,1)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_WHOLE, 0,
    {{{0}, 513}, {{3, 1}, 524}, {{4, 1}, 0}, {{3, 2}, 0}, FETCH_END}},
   {"2d constant level outside", "sampler2D", "texelFetch(tex,p.xy,3)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_WHOLE, 0,
    {{{0}, 0}, FETCH_END}},
   /* SwiftShader reads the wrong level at the base level of such a texture, so the
    * point inside is a level further and the view below has the one at the base. */
   {"2d base level", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_BASE_LEVEL, 0,
    {{{4, 1}, 0}, {{3, 2}, 0}, {{1, 0, 0, 1}, 1026}, {{2, 0, 0, 1}, 0},
     {{0, 0, 0, 2}, 0}, {{0, 0, 0, -1}, 0}, FETCH_END}},
   {"2d offset", "sampler2D", "texelFetchOffset(tex,p.xy,p.w,ivec2(2,-1))", GL_TEXTURE_2D,
    GL_RGBA32F, FETCH_WHOLE, 0,
    {{{-2, 1}, 1}, {{5, 4}, 32}, {{-3, 1}, 0}, {{6, 1}, 0}, {{0, 0}, 0}, {{0, 5}, 0},
     {{1, 2, 0, 1}, 524}, {{2, 2, 0, 1}, 0}, FETCH_END}},
   {"1d", "sampler1D", "texelFetch(tex,p.x,p.w)", GL_TEXTURE_1D, GL_RGBA32F, FETCH_WHOLE, 0,
    {FETCH_LINE(8), {{3, 0, 0, 1}, 516}, {{4, 0, 0, 1}, 0}, {{0, 0, 0, 3}, 0}, FETCH_END}},
   {"1d array", "sampler1DArray", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_1D_ARRAY, GL_RGBA32F, FETCH_WHOLE, 0,
    {FETCH_PLANE, {{3, 3, 0, 1}, 540}, FETCH_END}},
   {"2d array", "sampler2DArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_ARRAY, GL_RGBA32F, FETCH_WHOLE, 0,
    {FETCH_PLANE, {{7, 3, 2}, 96}, {{0, 0, 3}, 0}, {{0, 0, -1}, 0},
     {{3, 1, 2, 1}, 588}, {{0, 0, 3, 1}, 0}, FETCH_END}},
   {"2d array view", "sampler2DArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_ARRAY, GL_RGBA32F, FETCH_VIEW, 0,
    {{{3, 1, 1}, 588}, {{0, 0, 2}, 0}, {{0, 0, -1}, 0}, {{4, 1}, 0}, {{3, 2}, 0},
     {{1, 0, 1, 1}, 1090}, {{2, 0, 0, 1}, 0}, {{0, 0, 0, 2}, 0}, {{0, 0, 0, -1}, 0}, FETCH_END}},
   {"3d", "sampler3D", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_3D, GL_RGBA32F, FETCH_WHOLE, 0,
    {FETCH_PLANE, {{7, 3, 2}, 96}, {{0, 0, 3}, 0}, {{0, 0, -1}, 0},
     {{3, 1, 0, 1}, 524}, {{0, 0, 1, 1}, 0}, {{0, 0, 0, 3}, 0}, FETCH_END}},
   {"2d one texel", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_ONE_TEXEL, 0,
    {{{0}, 1}, {{1}, 0}, {{0, 1}, 0}, {{-1}, 0}, {{0, 0, 0, 1}, 0}, FETCH_END}},
   {"2d incomplete", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_INCOMPLETE, 0,
    {FETCH_ALL_OUTSIDE, FETCH_END}},
   {"2d int incomplete", "isampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32I, FETCH_INCOMPLETE, 0,
    {FETCH_ALL_OUTSIDE, FETCH_END}},
   {"2d array incomplete", "sampler2DArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_ARRAY, GL_RGBA32F,
    FETCH_INCOMPLETE, 0, {FETCH_ALL_OUTSIDE, {{0, 0, 1}, 0}, FETCH_END}},
   {"3d incomplete", "sampler3D", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_3D, GL_RGBA32F, FETCH_INCOMPLETE, 0,
    {FETCH_ALL_OUTSIDE, {{0, 0, 1}, 0}, FETCH_END}},
   {"rectangle", "sampler2DRect", "texelFetch(tex,p.xy)", GL_TEXTURE_RECTANGLE, GL_RGBA32F, FETCH_WHOLE, 0, {FETCH_PLANE, FETCH_END}},
   {"multisample", "sampler2DMS", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D_MULTISAMPLE, GL_RGBA16F, FETCH_WHOLE, 4,
    {FETCH_PLANE, {{7, 3, 0, 3}, 416}, {{0, 0, 0, 4}, 0}, {{0, 0, 0, -1}, 0}, {{8, 0, 0, 3}, 0}, FETCH_END}},
   {"multisample uint", "usampler2DMS", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D_MULTISAMPLE, GL_RGBA16UI, FETCH_WHOLE, 4,
    {FETCH_PLANE, {{7, 3, 0, 3}, 416}, {{0, 0, 0, 4}, 0}, {{0, 0, 0, -1}, 0}, {{8, 0, 0, 3}, 0}, FETCH_END}},
   {"one sample", "sampler2DMS", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D_MULTISAMPLE, GL_RGBA32F, FETCH_WHOLE, 1,
    {FETCH_PLANE, {{0, 0, 0, 32}, 0}, {{0, 0, 0, -1}, 0}, FETCH_END}},
   {"multisample array", "sampler2DMSArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_MULTISAMPLE_ARRAY,
    GL_RGBA16F, FETCH_WHOLE, 4,
    {FETCH_PLANE, {{7, 3, 2, 3}, 480}, {{8, 0, 1, 0}, 0}, {{0, 0, 3, 0}, 0}, {{0, 0, -1, 0}, 0},
     {{0, 0, 2, 4}, 0}, {{0, 0, 2, -1}, 0}, FETCH_END}},
   {"buffer", "samplerBuffer", "texelFetch(tex,p.x)", GL_TEXTURE_BUFFER, GL_RGBA32F, FETCH_WHOLE, 0, {FETCH_LINE(32), FETCH_END}},
   {"buffer red", "samplerBuffer", "texelFetch(tex,p.x)", GL_TEXTURE_BUFFER, GL_R32F, FETCH_WHOLE, 0,
    {FETCH_LINE(32), FETCH_END}},
   {"buffer uint", "usamplerBuffer", "texelFetch(tex,p.x)", GL_TEXTURE_BUFFER, GL_RGBA16UI, FETCH_WHOLE, 0, {FETCH_LINE(32), FETCH_END}},
};

/* One program reads the small texture, the large one and the small one again. */
static const struct fetch_case fetch_rebinds[][2] = {
   {{"2d small", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_SMALL, 0,
     {{{7, 1}, 16}, {{7, 2}, 0}, {{7, 3}, 0}, FETCH_END}},
    {"2d large", "sampler2D", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_2D, GL_RGBA32F, FETCH_WHOLE, 0,
     {{{7, 1}, 16}, {{7, 2}, 24}, {{7, 3}, 32}, {{7, 4}, 0}, FETCH_END}}},
   {{"2d array small", "sampler2DArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_ARRAY, GL_RGBA32F,
     FETCH_SMALL, 0, {{{7, 1, 1}, 48}, {{7, 2, 1}, 0}, {{7, 1, 2}, 0}, FETCH_END}},
    {"2d array large", "sampler2DArray", "texelFetch(tex,p.xyz,p.w)", GL_TEXTURE_2D_ARRAY, GL_RGBA32F,
     FETCH_WHOLE, 0, {{{7, 1, 1}, 48}, {{7, 2, 1}, 56}, {{7, 1, 2}, 80}, {{7, 1, 3}, 0}, FETCH_END}}},
   {{"buffer small", "samplerBuffer", "texelFetch(tex,p.x)", GL_TEXTURE_BUFFER, GL_RGBA32F, FETCH_SMALL, 0,
     {{{15}, 16}, {{16}, 0}, {{31}, 0}, FETCH_END}},
    {"buffer large", "samplerBuffer", "texelFetch(tex,p.x)", GL_TEXTURE_BUFFER, GL_RGBA32F, FETCH_WHOLE, 0,
     {{{15}, 16}, {{16}, 17}, {{31}, 32}, {{32}, 0}, FETCH_END}}},
   {{"multisample array small", "sampler2DMSArray", "texelFetch(tex,p.xyz,p.w)",
     GL_TEXTURE_2D_MULTISAMPLE_ARRAY, GL_RGBA16F, FETCH_SMALL, 4,
     {{{7, 1, 1, 3}, 432}, {{7, 2, 1}, 0}, {{7, 1, 2}, 0}, FETCH_END}},
    {"multisample array large", "sampler2DMSArray", "texelFetch(tex,p.xyz,p.w)",
     GL_TEXTURE_2D_MULTISAMPLE_ARRAY, GL_RGBA16F, FETCH_WHOLE, 4,
     {{{7, 1, 1, 3}, 432}, {{7, 2, 1}, 56}, {{7, 1, 2}, 80}, {{7, 1, 3}, 0}, FETCH_END}}},
};

static unsigned
fetch_width(const struct fetch_case *c)
{
   return c->shape == FETCH_ONE_TEXEL ? 1 : FETCH_WIDTH;
}

static unsigned
fetch_height(const struct fetch_case *c)
{
   if (c->shape == FETCH_ONE_TEXEL)
      return 1;
   return c->shape == FETCH_SMALL ? FETCH_HEIGHT / 2 : FETCH_HEIGHT;
}

static unsigned
fetch_layers(const struct fetch_case *c)
{
   return c->shape == FETCH_SMALL ? 2 : FETCH_LAYERS;
}

static int
fetch_levels(const struct fetch_case *c)
{
   const bool one = c->target == GL_TEXTURE_RECTANGLE || c->shape == FETCH_SMALL ||
                    c->shape == FETCH_ONE_TEXEL || c->shape == FETCH_INCOMPLETE;
   return one ? 1 : FETCH_LEVELS;
}

static bool
fetch_is_float(const struct fetch_case *c)
{
   return c->format == GL_RGBA32F || c->format == GL_R32F;
}

static const char *const fetch_triangle =
   "#version 150 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
   "gl_Position=vec4(p*2.0-1.0,0,1);}";

static void
fetch_fill_level(float *texels, unsigned level, unsigned width, unsigned height)
{
   for (unsigned i = 0; i < FETCH_TEXELS; ++i) {
      const unsigned x = i % width, y = i / width % height, layer = i / (width * height);
      const float texel[] = {1 + x + 8 * y + 32 * layer + 512 * level, 2, 3, 4};
      memcpy(texels + 4 * i, texel, sizeof(texel));
   }
}

static void
fetch_upload_level(const struct fetch_case *c, unsigned level)
{
   const GLenum target = c->target;
   const unsigned width = fetch_width(c) >> level;
   const unsigned height = target == GL_TEXTURE_1D_ARRAY ? FETCH_HEIGHT : fetch_height(c) >> level;
   const unsigned layers = target == GL_TEXTURE_3D ? FETCH_LAYERS >> level : fetch_layers(c);
   float texels[FETCH_TEXELS * 4];
   uint32_t words[FETCH_TEXELS * 4];
   fetch_fill_level(texels, level, width, height);
   for (unsigned i = 0; i < FETCH_TEXELS * 4; ++i)
      words[i] = texels[i];
   const bool integer = !fetch_is_float(c);
   const GLenum format = integer ? GL_RGBA_INTEGER : GL_RGBA;
   const GLenum type = integer ? GL_UNSIGNED_INT : GL_FLOAT;
   const void *data = integer ? (const void *)words : texels;
   if (c->shape == FETCH_VIEW)
      p_glTexSubImage3D(target, level, 0, 0, 0, width, height, layers, format, type, data);
   else if (target == GL_TEXTURE_1D)
      p_glTexImage1D(target, level, c->format, width, 0, format, type, data);
   else if (target == GL_TEXTURE_2D_ARRAY || target == GL_TEXTURE_3D)
      p_glTexImage3D(target, level, c->format, width, height, layers ? layers : 1, 0, format, type, data);
   else
      p_glTexImage2D(target, level, c->format, width, height, 0, format, type, data);
}

/* Writes every sample of every layer by drawing. */
static void
fetch_draw_samples(const struct fetch_case *c, GLuint texture)
{
   const char *vec = c->format == GL_RGBA16UI ? "uvec4" : "vec4";
   char fs[512];
   snprintf(fs, sizeof(fs), "#version 430 core\nuniform int layer; out %s color;"
            "void main(){ivec2 p=ivec2(gl_FragCoord.xy);"
            "color=%s(1+p.x+8*p.y+32*layer+128*gl_SampleID,2,3,4);}", vec, vec);
   GLuint prog = link_program(fetch_triangle, fs, "texel fetch samples"), fbo;
   p_glUseProgram(prog);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, FETCH_WIDTH, fetch_height(c));
   const bool array = c->target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY;
   for (int layer = 0; layer < (array ? (int)fetch_layers(c) : 1); ++layer) {
      if (array)
         p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
      else
         p_glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "texel fetch %s: samples framebuffer", c->name);
      p_glUniform1i(p_glGetUniformLocation(prog, "layer"), layer);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
}

static void
fetch_fill_buffer(const struct fetch_case *c, GLuint buffer)
{
   float texels[FETCH_TEXELS * 4];
   uint16_t words[FETCH_TEXELS * 4];
   fetch_fill_level(texels, 0, FETCH_TEXELS, 1);
   if (c->format == GL_R32F)
      for (unsigned i = 0; i < FETCH_TEXELS; ++i)
         texels[i] = texels[4 * i];
   for (unsigned i = 0; i < FETCH_TEXELS * 4; ++i)
      words[i] = texels[i];
   const unsigned channels = c->format == GL_R32F ? 1 : 4;
   const void *data = fetch_is_float(c) ? (const void *)texels : words;
   const unsigned channel_size = fetch_is_float(c) ? sizeof(texels[0]) : sizeof(words[0]);
   const unsigned count = c->shape == FETCH_SMALL ? 16 : 32;
   p_glBindBuffer(GL_TEXTURE_BUFFER, buffer);
   p_glBufferData(GL_TEXTURE_BUFFER, count * channels * channel_size, data, GL_STATIC_DRAW);
   p_glTexBuffer(GL_TEXTURE_BUFFER, c->format, buffer);
}

/* names[0] is the texture to fetch from. */
static void
fetch_create(const struct fetch_case *c, GLuint names[2], GLuint buffer)
{
   const GLenum target = c->target;
   const GLuint storage = names[c->shape == FETCH_VIEW];
   p_glBindTexture(target, storage);
   if (target == GL_TEXTURE_BUFFER) {
      fetch_fill_buffer(c, buffer);
      return;
   }
   if (c->samples) {
      if (target == GL_TEXTURE_2D_MULTISAMPLE)
         p_glTexStorage2DMultisample(target, c->samples, c->format, FETCH_WIDTH, FETCH_HEIGHT, GL_TRUE);
      else
         p_glTexStorage3DMultisample(target, c->samples, c->format, FETCH_WIDTH, fetch_height(c),
                                     fetch_layers(c), GL_TRUE);
      fetch_draw_samples(c, storage);
      return;
   }
   const int levels = fetch_levels(c);
   if (c->shape == FETCH_VIEW)
      p_glTexStorage3D(target, levels, c->format, FETCH_WIDTH, FETCH_HEIGHT, FETCH_LAYERS);
   for (int level = 0; level < levels; ++level)
      fetch_upload_level(c, level);
   if (c->shape == FETCH_INCOMPLETE)
      return;
   if (c->shape == FETCH_VIEW) {
      p_glTextureView(names[0], target, storage, c->format, 1, 2, 1, 2);
      p_glBindTexture(target, names[0]);
   }
   p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER,
                     levels > 1 ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
   p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   if (c->shape == FETCH_VIEW)
      return;
   p_glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, levels - 1);
   p_glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, c->shape == FETCH_BASE_LEVEL);
}

static void
fetch_check(const struct fetch_case *c, const char *stage, const char *context, const float (*got)[4])
{
   for (unsigned i = 0; c->points[i].id != FETCH_LAST; ++i) {
      const int *p = c->points[i].p, id = c->points[i].id;
      const float rgba[] = {id, id ? 2 : 0, id ? 3 : 0, id ? 4 : 0}, opaque[] = {id, 0, 0, 1};
      const float *want = c->format == GL_R32F || c->shape == FETCH_INCOMPLETE ? opaque : rgba;
      CHECK(!memcmp(got[i], want, sizeof(rgba)),
            "texel fetch %s, %s, %s, at %d,%d,%d,%d: %g,%g,%g,%g instead of %g,%g,%g,%g", c->name,
            stage, context, p[0], p[1], p[2], p[3], got[i][0], got[i][1], got[i][2], got[i][3],
            want[0], want[1], want[2], want[3]);
   }
}

/* What a point reads when its draw or dispatch leaves nothing. */
static const float fetch_nothing[4] = {-1, -2, -3, -4};

/* One pixel of a float target for each point. */
static void
fetch_draw_points(const struct fetch_case *c, GLuint prog, GLenum mode, float (*got)[4])
{
   p_glClearColor(fetch_nothing[0], fetch_nothing[1], fetch_nothing[2], fetch_nothing[3]);
   p_glClear(GL_COLOR_BUFFER_BIT);
   for (unsigned i = 0; c->points[i].id != FETCH_LAST; ++i) {
      const int *p = c->points[i].p;
      p_glUniform4i(p_glGetUniformLocation(prog, "p"), p[0], p[1], p[2], p[3]);
      p_glViewport(i, 0, 1, 1);
      p_glDrawArrays(mode, 0, 3);
   }
   p_glReadPixels(0, 0, FETCH_POINTS, 1, GL_RGBA, GL_FLOAT, got);
}

static void
fetch_dispatch_points(const struct fetch_case *c, GLuint prog, float (*got)[4])
{
   const size_t size = FETCH_POINTS * sizeof(got[0]);
   GLuint buffer;
   for (unsigned i = 0; i < FETCH_POINTS; ++i)
      memcpy(got[i], fetch_nothing, sizeof(got[i]));
   p_glGenBuffers(1, &buffer);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, size, got, GL_DYNAMIC_COPY);
   for (unsigned i = 0; c->points[i].id != FETCH_LAST; ++i) {
      const int *p = c->points[i].p;
      p_glUniform4i(p_glGetUniformLocation(prog, "p"), p[0], p[1], p[2], p[3]);
      p_glUniform1i(p_glGetUniformLocation(prog, "slot"), i);
      p_glDispatchCompute(1, 1, 1);
   }
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, size, got);
   p_glDeleteBuffers(1, &buffer);
}

#define FETCH_CORNER "vec4(vec2((gl_VertexID<<1)&2,gl_VertexID&2)*2.0-1.0,0,1)"
#define FETCH_SHOW                                                             \
   {GL_FRAGMENT_SHADER, "#version 150 core\n",                                 \
    "flat in vec4 texel; out vec4 color; void main(){color=texel;}"}
#define FETCH_CORNERS                                                          \
   {GL_VERTEX_SHADER, "#version 150 core\n", "void main(){gl_Position=" FETCH_CORNER ";}"}
#define FETCH_VERTEX                                                           \
   {GL_VERTEX_SHADER, "#version 150 core\n",                                   \
    "flat out vec4 value; void main(){value=fetched();gl_Position=" FETCH_CORNER ";}"}
#define FETCH_BETWEEN                                                          \
   "gl_Position=gl_in[0].gl_Position*gl_TessCoord.x+"                          \
   "gl_in[1].gl_Position*gl_TessCoord.y+gl_in[2].gl_Position*gl_TessCoord.z;"
#define FETCH_CONTROL                                                          \
   "gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;"   \
   "gl_TessLevelOuter=float[4](1,1,1,1); gl_TessLevelInner=float[2](1,1);"

/* The shader that calls fetched() gets it between its version and its body. */
static const struct fetch_stage {
   const char *name;
   GLenum mode;    /* zero for a dispatch */
   struct {
      GLenum stage;
      const char *version, *body;
   } shaders[4];
} fetch_stages[] = {
   {"fragment stage", GL_TRIANGLES,
    {FETCH_CORNERS,
     {GL_FRAGMENT_SHADER, "#version 150 core\n", "out vec4 color; void main(){color=fetched();}"}}},
   {"vertex stage", GL_TRIANGLES,
    {{GL_VERTEX_SHADER, "#version 150 core\n",
      "flat out vec4 texel; void main(){texel=fetched();gl_Position=" FETCH_CORNER ";}"},
     FETCH_SHOW}},
   {"vertex before geometry", GL_TRIANGLES,
    {FETCH_VERTEX,
     {GL_GEOMETRY_SHADER, "#version 150 core\n",
      "layout(triangles) in; layout(triangle_strip,max_vertices=3) out;"
      "flat in vec4 value[]; flat out vec4 texel; void main(){for(int i=0;i<3;++i){"
      "texel=value[i]; gl_Position=gl_in[i].gl_Position; EmitVertex();}}"},
     FETCH_SHOW}},
   {"geometry stage", GL_TRIANGLES,
    {FETCH_CORNERS,
     {GL_GEOMETRY_SHADER, "#version 150 core\n",
      "layout(triangles) in; layout(triangle_strip,max_vertices=3) out;"
      "flat out vec4 texel; void main(){for(int i=0;i<3;++i){"
      "texel=fetched(); gl_Position=gl_in[i].gl_Position; EmitVertex();}}"},
     FETCH_SHOW}},
   {"vertex before tessellation", GL_PATCHES,
    {FETCH_VERTEX,
     {GL_TESS_CONTROL_SHADER, "#version 430 core\n",
      "layout(vertices=3) out; flat in vec4 value[]; patch out vec4 passed; void main(){"
      "passed=value[0];" FETCH_CONTROL "}"},
     {GL_TESS_EVALUATION_SHADER, "#version 430 core\n",
      "layout(triangles) in; patch in vec4 passed; flat out vec4 texel;"
      "void main(){texel=passed;" FETCH_BETWEEN "}"},
     FETCH_SHOW}},
   {"control stage", GL_PATCHES,
    {FETCH_CORNERS,
     {GL_TESS_CONTROL_SHADER, "#version 430 core\n",
      "layout(vertices=3) out; patch out vec4 passed; void main(){passed=fetched();" FETCH_CONTROL "}"},
     {GL_TESS_EVALUATION_SHADER, "#version 430 core\n",
      "layout(triangles) in; patch in vec4 passed; flat out vec4 texel;"
      "void main(){texel=passed;" FETCH_BETWEEN "}"},
     FETCH_SHOW}},
   {"evaluation stage", GL_PATCHES,
    {FETCH_CORNERS,
     {GL_TESS_CONTROL_SHADER, "#version 430 core\n",
      "layout(vertices=3) out; void main(){" FETCH_CONTROL "}"},
     {GL_TESS_EVALUATION_SHADER, "#version 430 core\n",
      "layout(triangles) in; flat out vec4 texel; void main(){texel=fetched();" FETCH_BETWEEN "}"},
     FETCH_SHOW}},
   {"compute stage", 0,
    {{GL_COMPUTE_SHADER, "#version 430 core\n",
      "layout(local_size_x=1) in; uniform int slot;"
      "layout(std430,binding=0) buffer Texels{vec4 texels[];};"
      "void main(){texels[slot]=fetched();}"}}},
};

static GLuint
fetch_program(const struct fetch_stage *stage, const struct fetch_case *c)
{
   GLuint prog = p_glCreateProgram();
   for (unsigned i = 0; i < 4 && stage->shaders[i].stage; ++i) {
      const char *body = stage->shaders[i].body;
      char fetched[512] = "", source[1536];
      if (strstr(body, "fetched()"))
         snprintf(fetched, sizeof(fetched), "#extension GL_ARB_gpu_shader5 : enable\n"
                  "#extension GL_ARB_texture_cube_map_array : enable\n"
                  "#extension GL_ARB_texture_gather : enable\n"
                  "#extension GL_ARB_texture_query_lod : enable\nuniform %s tex; uniform ivec4 p;"
                  "vec4 fetched(){return vec4(%s);}", c->sampler, c->fetch);
      snprintf(source, sizeof(source), "%s%s%s", stage->shaders[i].version, fetched, body);
      GLuint shader = compile(stage->shaders[i].stage, source);
      p_glAttachShader(prog, shader);
      p_glDeleteShader(shader);
   }
   p_glLinkProgram(prog);
   GLint linked = 0;
   p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   char log[512] = "";
   if (!linked)
      p_glGetProgramInfoLog(prog, sizeof(log), NULL, log);
   CHECK(linked, "texel fetch %s, %s: link: %s", c->name, stage->name, log);
   return prog;
}

/* Reads the points of c from the bound texture. */
static void
fetch_run(const struct fetch_stage *stage, const struct fetch_case *c, GLuint prog, const char *context)
{
   float got[FETCH_POINTS][4];
   p_glUseProgram(prog);
   if (stage->mode)
      fetch_draw_points(c, prog, stage->mode, got);
   else
      fetch_dispatch_points(c, prog, got);
   p_glUseProgram(0);
   fetch_check(c, stage->name, context, got);
}

/* The one program reads each of the textures in turn. */
static void
fetch_from_stage(const struct fetch_stage *stage, const struct fetch_case *cases, unsigned count,
                 const char *context, GLuint target)
{
   GLuint names[2][2], buffers[2];
   p_glGenTextures(4, names[0]);
   p_glGenBuffers(2, buffers);
   for (unsigned i = 0; i < count; ++i)
      fetch_create(&cases[i], names[i], buffers[i]);
   GLuint prog = fetch_program(stage, cases);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   const unsigned rounds = count > 1 ? 3 : 1;
   for (unsigned round = 0; round < rounds; ++round) {
      p_glBindTexture(cases->target, names[round % count][0]);
      fetch_run(stage, &cases[round % count], prog, context);
   }
   p_glDeleteProgram(prog);
   p_glDeleteTextures(4, names[0]);
   p_glDeleteBuffers(2, buffers);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "texel fetch %s, %s: GL error 0x%x", cases->name, stage->name, error);
}

#define FETCH_COUNT(array) (sizeof(array) / sizeof((array)[0]))

static bool
fetch_in_every_stage(const struct fetch_case *c)
{
   return c == fetch_cases || c->shape == FETCH_ONE_TEXEL ||
          (c->shape == FETCH_INCOMPLETE && c->target == GL_TEXTURE_2D && fetch_is_float(c));
}

static void
fetch_stage_cases(const struct fetch_stage *stage, bool all, const char *context, GLuint target)
{
   const bool fragment = stage == fetch_stages;
   for (unsigned i = 0; i < FETCH_COUNT(fetch_cases); ++i) {
      const struct fetch_case *c = &fetch_cases[i];
      if (!all && (c->shape == FETCH_VIEW || c->samples))
         continue;
      if (fragment || fetch_in_every_stage(c))
         fetch_from_stage(stage, c, 1, context, target);
   }
   /* Only these two stages can read a multisample array in WebGPU. */
   const bool samples = all && (fragment || stage == fetch_stages + 1);
   for (unsigned i = 0; i < FETCH_COUNT(fetch_rebinds); ++i)
      if (samples || !fetch_rebinds[i][0].samples)
         fetch_from_stage(stage, fetch_rebinds[i], 2, context, target);
}

/* Sampler state that WebGPU lacks is compiled into the shader of each stage.
 *
 * One program draws every point in turn, and the state changes in between. A
 * level of the color texture is (1 + level, 2, 3, 4). The depth is 0.75. */
struct sampled_point {
   int p[4];       /* coordinates in eighths, and the reference in tenths */
   float bias;
   GLenum wrap;
   float want[4];
};

struct sampled_case {
   struct fetch_case source;
   struct sampled_point points[8];   /* the first without a wrap ends them */
};

#define SAMPLED_BORDER 5, 6, 7, 8
#define SAMPLED_PASS {1, 1, 1, 1}
#define SAMPLED_FAIL {0, 0, 0, 0}

static const struct sampled_case sampled_cases[] = {
   {{.name = "sampled color", .sampler = "sampler2D", .fetch = "textureLod(tex,vec2(p.xy)/8.0,0.0)",
     .target = GL_TEXTURE_2D, .format = GL_RGBA16F},
    {{{4, 4}, 0, GL_CLAMP_TO_EDGE, {1, 2, 3, 4}},
     {{4, 4}, 1, GL_CLAMP_TO_EDGE, {2, 2, 3, 4}},
     {{12, 4}, 0, GL_CLAMP_TO_EDGE, {1, 2, 3, 4}},
     {{12, 4}, 0, GL_CLAMP_TO_BORDER, {SAMPLED_BORDER}},
     {{4, 4}, 1, GL_CLAMP_TO_BORDER, {2, 2, 3, 4}},
     {{4, 4}, 0, GL_CLAMP_TO_EDGE, {1, 2, 3, 4}}}},
   {{.name = "sampled shadow", .sampler = "sampler2DShadow",
     .fetch = "textureLod(tex,vec3(vec2(p.xy)/8.0,float(p.w)/10.0),0.0)",
     .target = GL_TEXTURE_2D, .format = GL_DEPTH_COMPONENT32F},
    {{{4, 4, 0, 2}, 0, GL_CLAMP_TO_EDGE, SAMPLED_PASS},
     {{4, 4, 0, 9}, 0, GL_CLAMP_TO_EDGE, SAMPLED_FAIL},
     {{4, 4, 0, 2}, 1, GL_CLAMP_TO_EDGE, SAMPLED_PASS},
     {{4, 4, 0, 9}, 1, GL_CLAMP_TO_EDGE, SAMPLED_FAIL},
     {{4, 4, 0, 2}, -0.5f, GL_CLAMP_TO_EDGE, SAMPLED_PASS},
     {{4, 4, 0, 9}, -0.5f, GL_CLAMP_TO_EDGE, SAMPLED_FAIL},
     {{4, 4, 0, 2}, 0, GL_CLAMP_TO_EDGE, SAMPLED_PASS}}},
};

/* 4 by 4 with every level, nearest filters and a comparison for a depth. An
 * array has 4 layers, and a 3D texture is 4 deep. */
static GLuint
sampled_texture(GLenum target, GLenum format)
{
   const bool depth = format == GL_DEPTH_COMPONENT32F;
   const float color_border[] = {SAMPLED_BORDER}, depth_border[] = {1, 0, 0, 0};
   GLuint name;
   p_glGenTextures(1, &name);
   p_glBindTexture(target, name);
   for (int level = 0; level < 3; ++level) {
      float texels[64 * 4];
      for (unsigned i = 0; i < 64; ++i) {
         const float texel[] = {1 + level, 2, 3, 4};
         memcpy(texels + 4 * i, texel, sizeof(texel));
      }
      for (unsigned i = 0; depth && i < 64; ++i)
         texels[i] = 0.75f;
      const GLenum layout = depth ? GL_DEPTH_COMPONENT : GL_RGBA;
      const int size = 4 >> level;
      if (target == GL_TEXTURE_2D)
         p_glTexImage2D(target, level, format, size, size, 0, layout, GL_FLOAT, texels);
      else
         p_glTexImage3D(target, level, format, size, size, target == GL_TEXTURE_3D ? size : 4, 0,
                        layout, GL_FLOAT, texels);
   }
   p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, 2);
   p_glTexParameterfv(target, GL_TEXTURE_BORDER_COLOR, depth ? depth_border : color_border);
   if (depth)
      p_glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
   return name;
}

static void
sampled_from_stage(const struct fetch_stage *stage, const struct sampled_case *c, const char *context,
                   GLuint target)
{
   const GLuint texture = sampled_texture(c->source.target, c->source.format);
   const GLuint prog = fetch_program(stage, &c->source);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   for (const struct sampled_point *point = c->points; point->wrap; ++point) {
      struct fetch_case one = c->source;
      float got[FETCH_POINTS][4];
      memcpy(one.points[0].p, point->p, sizeof(point->p));
      one.points[1].id = FETCH_LAST;
      p_glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, point->bias);
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, point->wrap);
      if (stage->mode)
         fetch_draw_points(&one, prog, stage->mode, got);
      else
         fetch_dispatch_points(&one, prog, got);
      CHECK(!memcmp(got[0], point->want, sizeof(got[0])),
            "%s, %s, %s, point %d: %g,%g,%g,%g instead of %g,%g,%g,%g", c->source.name, stage->name,
            context, (int)(point - c->points), got[0][0], got[0][1], got[0][2], got[0][3],
            point->want[0], point->want[1], point->want[2], point->want[3]);
   }
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &texture);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "%s, %s: GL error 0x%x", c->source.name, stage->name, error);
}

/* The offset of a lookup, in texels of the level it reads, comes before the
 * wrap. A coordinate outside the texture can so read a texel, and one inside
 * it the border. Coordinates are in eighths and the reference is 0.9, which
 * passes against the border and fails against a texel. */
#define OFFSET_COLOR(dimensions, call)                                         \
   .target = GL_TEXTURE_##dimensions, .format = GL_RGBA16F, .fetch = call
#define OFFSET_DEPTH(dimensions, call)                                         \
   .target = GL_TEXTURE_##dimensions, .format = GL_DEPTH_COMPONENT32F, .fetch = call

static const struct offset_case {
   struct fetch_case source;
   int axes;
   int texel, border;      /* the coordinate that reads each */
   int level;
} offset_cases[] = {
   {{.name = "2d offset up", .sampler = "sampler2D",
     OFFSET_COLOR(2D, "textureLodOffset(tex,vec2(p.xy)/8.0,0.0,ivec2(1))")}, 2, -1, 7, 0},
   {{.name = "2d offset down", .sampler = "sampler2D",
     OFFSET_COLOR(2D, "textureOffset(tex,vec2(p.xy)/8.0,ivec2(-1))")}, 2, 9, 1, 0},
   {{.name = "2d array offset up", .sampler = "sampler2DArray",
     OFFSET_COLOR(2D_ARRAY, "textureOffset(tex,vec3(vec2(p.xy)/8.0,1.0),ivec2(1))")}, 2, -1, 7, 0},
   {{.name = "2d array offset down", .sampler = "sampler2DArray",
     OFFSET_COLOR(2D_ARRAY, "textureLodOffset(tex,vec3(vec2(p.xy)/8.0,1.0),0.0,ivec2(-1))")}, 2, 9, 1, 0},
   {{.name = "3d offset up", .sampler = "sampler3D",
     OFFSET_COLOR(3D, "textureLodOffset(tex,vec3(p.xyz)/8.0,0.0,ivec3(1))")}, 3, -1, 7, 0},
   {{.name = "3d offset down", .sampler = "sampler3D",
     OFFSET_COLOR(3D, "textureOffset(tex,vec3(p.xyz)/8.0,ivec3(-1))")}, 3, 9, 1, 0},
   {{.name = "shadow offset up", .sampler = "sampler2DShadow",
     OFFSET_DEPTH(2D, "textureLodOffset(tex,vec3(vec2(p.xy)/8.0,0.9),0.0,ivec2(1,0))")}, 1, -1, 7, 0},
   {{.name = "shadow offset down", .sampler = "sampler2DShadow",
     OFFSET_DEPTH(2D, "textureOffset(tex,vec3(vec2(p.xy)/8.0,0.9),ivec2(-1))")}, 2, 9, 1, 0},
   /* These coordinates would read the other one at the first level. */
   {{.name = "shadow offset up at level 1", .sampler = "sampler2DShadow",
     OFFSET_DEPTH(2D, "textureOffset(tex,vec3(vec2(p.xy)/8.0,0.9),ivec2(1))")}, 2, -3, 5, 1},
   {{.name = "shadow offset down at level 1", .sampler = "sampler2DShadow",
     OFFSET_DEPTH(2D, "textureLodOffset(tex,vec3(vec2(p.xy)/8.0,0.9),0.0,ivec2(-1))")}, 2, 11, 3, 1},
};

/* One axis has the border and the others clamp to the edge. */
static void
offset_from_axis(const struct fetch_stage *stage, const struct offset_case *c, int axis,
                 const char *context, GLuint prog)
{
   static const GLenum wraps[] = {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R};
   static const float passes[] = SAMPLED_PASS, fails[] = SAMPLED_FAIL;
   static const float color[] = {1, 2, 3, 4}, border[] = {SAMPLED_BORDER};
   const bool depth = c->source.format == GL_DEPTH_COMPONENT32F;
   struct fetch_case points = c->source;
   for (int i = 0; i < 3; ++i) {
      p_glTexParameteri(c->source.target, wraps[i], i == axis ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE);
      points.points[0].p[i] = i == axis ? c->texel : 4;
      points.points[1].p[i] = i == axis ? c->border : 4;
   }
   points.points[2].id = FETCH_LAST;
   for (int bias = 0; bias < 2; ++bias) {
      float got[FETCH_POINTS][4];
      p_glTexParameterf(c->source.target, GL_TEXTURE_LOD_BIAS, bias);
      if (stage->mode)
         fetch_draw_points(&points, prog, stage->mode, got);
      else
         fetch_dispatch_points(&points, prog, got);
      const float *want[] = {depth ? fails : color, depth ? passes : border};
      for (unsigned i = 0; i < FETCH_COUNT(want); ++i)
         CHECK(!memcmp(got[i], want[i], sizeof(got[i])),
               "%s, %s, %s, axis %d, bias %d, %s: %g,%g,%g,%g instead of %g,%g,%g,%g", c->source.name,
               stage->name, context, axis, bias, i ? "border" : "texel", got[i][0], got[i][1], got[i][2],
               got[i][3], want[i][0], want[i][1], want[i][2], want[i][3]);
   }
}

static void
offset_from_stage(const struct fetch_stage *stage, const struct offset_case *c, const char *context,
                  GLuint target)
{
   const GLuint texture = sampled_texture(c->source.target, c->source.format);
   const GLuint prog = fetch_program(stage, &c->source);
   p_glTexParameteri(c->source.target, GL_TEXTURE_MIN_FILTER,
                     c->level ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
   p_glTexParameteri(c->source.target, GL_TEXTURE_MIN_LOD, c->level);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   for (int axis = 0; axis < c->axes; ++axis)
      offset_from_axis(stage, c, axis, context, prog);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &texture);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "%s, %s: GL error 0x%x", c->source.name, stage->name, error);
}

/* A filtered float texture has no shader that reads it as integers. OpenGL
 * leaves the values open. The draw is refused, but the draws after it are not. */
static void
sampled_after_refused_draw(const struct fetch_stage *stage, const char *context, GLuint target)
{
   static const struct fetch_case c = {
      "after a refused draw", "isampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0)", GL_TEXTURE_2D,
      GL_RGBA32I, FETCH_ONE_TEXEL, 0, {{{4, 4}, 1}, FETCH_END}};
   float refused[FETCH_POINTS][4];
   GLuint names[2];
   p_glGenTextures(2, names);
   fetch_create(&c, names, 0);
   p_glBindTexture(c.target, names[1]);
   p_glTexImage2D(c.target, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   p_glTexParameteri(c.target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   const GLuint prog = fetch_program(stage, &c);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   fetch_draw_points(&c, prog, stage->mode, refused);
   CHECK(!memcmp(refused[0], fetch_nothing, sizeof(refused[0])),
         "%s, %s, %s: the first draw was not refused and gave %g,%g,%g,%g", c.name, stage->name, context,
         refused[0][0], refused[0][1], refused[0][2], refused[0][3]);
   p_glBindTexture(c.target, names[0]);
   fetch_run(stage, &c, prog, context);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(2, names);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "%s, %s: GL error 0x%x", c.name, stage->name, error);
}

/* Lookups whose footprint is partly border.
 *
 * Red names the texel, 1 + x + 4 y + 16 layer + 64 level, and is 512 in the
 * border, so a weight, a wrap or a level that is off shows in the value. The
 * other components are 2, 3, 4 and 6, 7, 8. A depth is 0.75, or 1 in level 2
 * and in the border. A reference of 0.9 passes against the last two. */
#define BORDER_ALL(value) {value, value, value, value}
#define BORDER_COLOR(dimensions, name, call)                                   \
   {.sampler = name, .target = GL_TEXTURE_##dimensions, .format = GL_RGBA16F, .fetch = call}
#define BORDER_WHOLE(dimensions, name, call)                                   \
   {.sampler = name, .target = GL_TEXTURE_##dimensions, .format = GL_RGBA32I, .fetch = call}
#define BORDER_DEPTH(depth, call)                                              \
   {.sampler = "sampler2DShadow", .target = GL_TEXTURE_2D, .format = depth, .fetch = call}
#define BORDER_EDGE {GL_CLAMP_TO_BORDER, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE}
#define CUBE_GATHER                                                            \
   BORDER_WHOLE(CUBE_MAP, "isamplerCube",                                      \
                "p.w==1?textureGather(tex,vec3(p.xyz),1):p.w==2?textureGather(tex,vec3(p.xyz),2):"  \
                "p.w==3?textureGather(tex,vec3(p.xyz),3):textureGather(tex,vec3(p.xyz))"),  \
   GL_NEAREST, GL_NEAREST

static const struct border_case {
   const char *name;
   struct fetch_case source;
   GLenum min, mag, wrap[3];
   /* Coordinates in eighths and the level in halves, or the component of a
    * gather from a cube. */
   int count;
   struct { int p[4]; float want[4]; } points[6];
   bool swizzled;   /* to alpha, one, red, green */
   bool one_level;
   bool lod_below_zero;   /* the maximum, which reads level 0 */
   float bias;
} border_cases[] = {
   {"linear with an offset", BORDER_COLOR(2D, "sampler2D", "textureLodOffset(tex,vec2(p.xy)/8.0,0.0,ivec2(1,0)).rrrr"),
    GL_LINEAR, GL_LINEAR, BORDER_EDGE,
    3, {{{-1, 4}, BORDER_ALL(7)}, {{7, 4}, BORDER_ALL(512)}, {{-2, 4}, BORDER_ALL(259.5f)}}},
   {"between two levels", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, BORDER_EDGE,
    2, {{{0, 4, 0, 1}, BORDER_ALL(274.5f)}, {{4, 4, 0, 0}, BORDER_ALL(8.5f)}}},
   {"nearest when magnified", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_LINEAR_MIPMAP_NEAREST, GL_NEAREST, BORDER_EDGE,
    3, {{{0, 4, 0, 0}, BORDER_ALL(9)}, {{-1, 4, 0, 0}, BORDER_ALL(512)}, {{0, 4, 0, 2}, BORDER_ALL(289.5f)}}},
   {"linear when magnified", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_NEAREST, GL_LINEAR, BORDER_EDGE,
    2, {{{0, 4, 0, 0}, BORDER_ALL(259.5f)}, {{0, 4, 0, 2}, BORDER_ALL(9)}}},
   {"border and repeat", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, {GL_CLAMP_TO_BORDER, GL_REPEAT},
    3, {{{4, 0}, BORDER_ALL(8.5f)}, {{0, 0}, BORDER_ALL(259.5f)}, {{4, -7}, BORDER_ALL(2.5f)}}},
   {"border and mirror", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, {GL_CLAMP_TO_BORDER, GL_MIRRORED_REPEAT},
    2, {{{4, 8}, BORDER_ALL(14.5f)}, {{4, 17}, BORDER_ALL(2.5f)}}},
   {"border and one mirror", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, {GL_CLAMP_TO_BORDER, GL_MIRROR_CLAMP_TO_EDGE},
    2, {{{4, -4}, BORDER_ALL(8.5f)}, {{4, -20}, BORDER_ALL(14.5f)}}},
   {"1d", BORDER_COLOR(1D, "sampler1D", "textureLod(tex,float(p.x)/8.0,0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, BORDER_EDGE, 2, {{{0}, BORDER_ALL(256.5f)}, {{8}, BORDER_ALL(258)}}},
   {"1d array", BORDER_COLOR(1D_ARRAY, "sampler1DArray", "textureLod(tex,vec2(float(p.x)/8.0,1.0),0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, BORDER_EDGE, 1, {{{0}, BORDER_ALL(258.5f)}}},
   {"3d", BORDER_COLOR(3D, "sampler3D", "textureLod(tex,vec3(p.xyz)/8.0,0.0).rrrr"),
    GL_LINEAR, GL_LINEAR, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER},
    2, {{{4, 4, 0}, BORDER_ALL(260.25f)}, {{4, 4, -1}, BORDER_ALL(512)}}},
   {"rectangle", BORDER_COLOR(RECTANGLE, "sampler2DRect", "textureOffset(tex,vec2(p.xy)/2.0,ivec2(1,0)).rrrr"),
    GL_LINEAR, GL_LINEAR, BORDER_EDGE,
    2, {{{-2, 4}, BORDER_ALL(259.5f)}, {{-1, 4}, BORDER_ALL(7)}}},
   {"swizzled array", BORDER_COLOR(2D_ARRAY, "sampler2DArray", "textureLod(tex,vec3(vec2(p.xy)/8.0,1.0),0.0)"),
    GL_LINEAR, GL_LINEAR, BORDER_EDGE,
    2, {{{0, 4}, {6, 1, 267.5f, 4}}, {{4, 4}, {4, 1, 24.5f, 2}}}, .swizzled = true},
   {"no border, swizzled", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0)"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    1, {{{5, 3}, {4, 1, 7, 2}}}, .swizzled = true},
   {"no border, swizzled array", BORDER_COLOR(2D_ARRAY, "sampler2DArray", "textureLod(tex,vec3(vec2(p.xy)/8.0,1.0),0.0)"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    1, {{{5, 3}, {4, 1, 23, 2}}}, .swizzled = true},
   {"no border, swizzled 3d", BORDER_COLOR(3D, "sampler3D", "textureLod(tex,vec3(p.xyz)/8.0,0.0)"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    1, {{{5, 3, 3}, {4, 1, 23, 2}}}, .swizzled = true},
   {"no border, one mirror", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_MIRROR_CLAMP_TO_EDGE, GL_MIRROR_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{-5, 3}, BORDER_ALL(7)}, {{5, -11}, BORDER_ALL(15)}}},
   {"no border, biased", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{5, 3, 0, 0}, BORDER_ALL(66)}, {{5, 3, 0, 2}, BORDER_ALL(129)}}, .bias = 1},
   {"gradients", BORDER_COLOR(2D, "sampler2D", "textureGrad(tex,vec2(p.xy)/8.0,vec2(0.5,0),vec2(0)).rrrr"),
    GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR, BORDER_EDGE, 1, {{{0, 4}, BORDER_ALL(289.5f)}}},
   {"gather", BORDER_COLOR(2D, "sampler2D", "textureGather(tex,vec2(p.xy)/8.0)"),
    GL_NEAREST, GL_NEAREST, BORDER_EDGE, 1, {{{0, 4}, {512, 9, 5, 512}}}},
   {"integer gather", BORDER_WHOLE(2D, "isampler2D", "textureGather(tex,vec2(p.xy)/8.0)"),
    GL_NEAREST, GL_NEAREST, BORDER_EDGE, 1, {{{0, 4}, {512, 9, 5, 512}}}},
   {"integer", BORDER_WHOLE(2D, "isampler2D", "textureLodOffset(tex,vec2(p.xy)/8.0,0.0,ivec2(1,0)).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_BORDER, GL_MIRROR_CLAMP_TO_EDGE},
    3, {{{-1, 5}, BORDER_ALL(9)}, {{-1, -5}, BORDER_ALL(9)}, {{7, 5}, BORDER_ALL(512)}}},
   {"shadow gather", BORDER_DEPTH(GL_DEPTH_COMPONENT32F, "textureGather(tex,vec2(p.xy)/8.0,0.9)"),
    GL_NEAREST, GL_NEAREST, BORDER_EDGE, 1, {{{0, 4}, {1, 0, 0, 1}}}},
   /* Level 0 is 4 texels wide and level 1 is 2, so the offset leaves only the second. */
   {"shadow with an offset and a level", BORDER_DEPTH(GL_DEPTH_COMPONENT32F,
     "textureLodOffset(tex,vec3(vec2(p.xy)/8.0,0.9),float(p.w)/2.0,ivec2(3,0))"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, BORDER_EDGE,
    2, {{{-3, 4, 0, 0}, BORDER_ALL(0)}, {{-3, 4, 0, 2}, BORDER_ALL(1)}}},
   {"shadow between two levels", BORDER_DEPTH(GL_DEPTH_COMPONENT32F,
     "textureLod(tex,vec3(vec2(p.xy)/8.0,0.9),float(p.w)/2.0)"),
    GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, BORDER_EDGE,
    2, {{{0, 4, 0, 1}, BORDER_ALL(0.5f)}, {{-1, 4, 0, 1}, BORDER_ALL(0.875f)}}},
   /* GL limits the reference to the range of this format first. */
   {"shadow with a reference above one", BORDER_DEPTH(GL_DEPTH_COMPONENT16,
     "textureLod(tex,vec3(vec2(p.xy)/8.0,1.5),0.0)"),
    GL_NEAREST, GL_NEAREST, BORDER_EDGE, 2, {{{-1, 4}, BORDER_ALL(1)}, {{4, 4}, BORDER_ALL(0)}}},
   /* WGSL cannot compare at a chosen level, so these need no border to go wrong. */
   {"no border, shadow with a level", BORDER_DEPTH(GL_DEPTH_COMPONENT32F,
     "textureLod(tex,vec3(vec2(p.xy)/8.0,0.9),float(p.w)/2.0)"),
    GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR, {GL_REPEAT, GL_REPEAT, GL_REPEAT},
    2, {{{4, 4, 0, 0}, BORDER_ALL(0)}, {{4, 4, 0, 4}, BORDER_ALL(1)}}},
   {"no border, shadow with gradients", BORDER_DEPTH(GL_DEPTH_COMPONENT32F,
     "textureGrad(tex,vec3(vec2(p.xy)/8.0,0.9),vec2(float(p.w)/4.0,0),vec2(0))"),
    GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR, {GL_REPEAT, GL_REPEAT, GL_REPEAT},
    2, {{{4, 4, 0, 1}, BORDER_ALL(0)}, {{4, 4, 0, 4}, BORDER_ALL(1)}}},
   /* GL_NEAREST reads the base level at any level of detail. */
   {"no border, integer without mips", BORDER_WHOLE(2D, "isampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_REPEAT, GL_REPEAT, GL_REPEAT},
    3, {{{4, 4, 0, 0}, BORDER_ALL(11)}, {{4, 4, 0, 2}, BORDER_ALL(11)}, {{4, 4, 0, 4}, BORDER_ALL(11)}}},
   {"no border, integer with mips", BORDER_WHOLE(2D, "isampler2D", "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_REPEAT, GL_REPEAT, GL_REPEAT},
    3, {{{4, 4, 0, 0}, BORDER_ALL(11)}, {{4, 4, 0, 2}, BORDER_ALL(70)}, {{4, 4, 0, 4}, BORDER_ALL(129)}}},
   {"no border, integer rectangle", BORDER_WHOLE(RECTANGLE, "isampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{5, 3}, BORDER_ALL(7)}, {{-1, 3}, BORDER_ALL(5)}}},
   {"integer rectangle", BORDER_WHOLE(RECTANGLE, "isampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
    GL_NEAREST, GL_NEAREST, BORDER_EDGE, 2, {{{5, 3}, BORDER_ALL(7)}, {{-1, 3}, BORDER_ALL(512)}}},
   /* The faces are the layers: +X, then -Z. */
   {"no border, integer cube", BORDER_WHOLE(CUBE_MAP, "isamplerCube", "textureLod(tex,vec3(p.xyz),float(p.w)/2.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    3, {{{8, -1, -1, 0}, BORDER_ALL(11)}, {{1, 1, -8, 0}, BORDER_ALL(86)}, {{8, -1, -1, 2}, BORDER_ALL(70)}}},
   /* The layer is rounded and clamped to the two cubes before the face is added. */
   {"no border, integer cube array", BORDER_WHOLE(CUBE_MAP_ARRAY, "isamplerCubeArray", "textureLod(tex,vec4(p.xyz,float(p.w)/10.0),0.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    5, {{{8, -1, -1, 4}, BORDER_ALL(11)}, {{1, 1, -8, 6}, BORDER_ALL(182)}, {{8, -1, -1, 14}, BORDER_ALL(107)},
        {{1, 1, -8, -10}, BORDER_ALL(86)}, {{8, -1, -1, 90}, BORDER_ALL(107)}}},
   {"no border, integer cube gather that repeats a face", CUBE_GATHER, {GL_REPEAT, GL_REPEAT, GL_REPEAT},
    3, {{{8, -1, 7}, {12, 9, 5, 8}}, {{8, 7, -1}, {2, 3, 15, 14}}, {{-7, -1, -8}, {92, 89, 85, 88}}}},
   {"integer cube gather", CUBE_GATHER, {GL_CLAMP_TO_BORDER, GL_CLAMP_TO_BORDER, GL_CLAMP_TO_BORDER},
    6, {{{8, -1, 7}, {512, 9, 5, 512}}, {{8, 7, -1}, {2, 3, 512, 512}}, {{-7, -1, -8}, {92, 512, 512, 88}},
        {{8, -1, 7, 1}, {6, 2, 2, 6}}, {{8, 7, -1, 2}, {3, 3, 7, 7}}, {{-7, -1, -8, 3}, {4, 8, 8, 4}}}},
   /* The offset is added before the mirror. The cube reads no third axis. */
   {"no border, integer mirror clamp", BORDER_WHOLE(2D, "isampler2D", "textureLodOffset(tex,vec2(p.xy)/8.0,0.0,ivec2(1,0)).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_MIRROR_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    3, {{{-5, 4}, BORDER_ALL(10)}, {{-1, 4}, BORDER_ALL(9)}, {{12, 4}, BORDER_ALL(12)}}},
   {"no border, integer cube with a mirror clamp", BORDER_WHOLE(CUBE_MAP, "isamplerCube", "textureLod(tex,vec3(p.xyz),0.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_MIRROR_CLAMP_TO_EDGE},
    2, {{{8, -1, -1}, BORDER_ALL(11)}, {{1, 1, -8}, BORDER_ALL(86)}}},
   /* WebGPU has no sampler with such a maximum. */
   {"no border, LOD below zero", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{5, 3}, BORDER_ALL(7)}, {{-1, 3}, BORDER_ALL(5)}}, .lod_below_zero = true},
   {"no border, rectangle, LOD below zero", BORDER_COLOR(RECTANGLE, "sampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
    GL_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{5, 3}, BORDER_ALL(7)}, {{-1, 3}, BORDER_ALL(5)}}, .lod_below_zero = true},
   {"no border, integer, LOD below zero", BORDER_WHOLE(2D, "isampler2D", "textureLod(tex,vec2(p.xy)/8.0,0.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{5, 3}, BORDER_ALL(7)}, {{-1, 3}, BORDER_ALL(5)}}, .lod_below_zero = true},
   {"no border, integer cube, LOD below zero", BORDER_WHOLE(CUBE_MAP, "isamplerCube", "textureLod(tex,vec3(p.xyz),0.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    2, {{{8, -1, -1}, BORDER_ALL(11)}, {{1, 1, -8}, BORDER_ALL(86)}}, .lod_below_zero = true},
   /* A lookup in a cube map never reaches its border. */
   {"integer cube, LOD below zero", BORDER_WHOLE(CUBE_MAP, "isamplerCube", "textureLod(tex,vec3(p.xyz),0.0).rrrr"),
    GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, {GL_CLAMP_TO_BORDER, GL_CLAMP_TO_BORDER, GL_CLAMP_TO_BORDER},
    2, {{{8, -1, -1}, BORDER_ALL(11)}, {{1, 1, -8}, BORDER_ALL(86)}}, .lod_below_zero = true},
};

/* A gather of a cube map with seamless filtering turned off, on and off again.
 * Turned off, it stays on its face. Turned on, it takes two of the texels from
 * the next one, because each point lies beside an edge. */
#define CUBE_COMPONENTS                                                        \
   {{8, -1, 7, 1}, BORDER_ALL(2)}, {{8, 7, -1, 2}, BORDER_ALL(3)}, {{-7, -1, -8, 3}, BORDER_ALL(4)}
static const struct border_case cube_edges[] = {
   {"no border, integer cube gather on one face", CUBE_GATHER, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    6, {{{8, -1, 7}, {9, 9, 5, 5}}, {{8, 7, -1}, {2, 3, 3, 2}}, {{-7, -1, -8}, {92, 92, 88, 88}}, CUBE_COMPONENTS}},
   {"no border, integer cube gather over an edge", CUBE_GATHER, {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE},
    6, {{{8, -1, 7}, {76, 9, 5, 72}}, {{8, 7, -1}, {2, 3, 40, 44}}, {{-7, -1, -8}, {92, 25, 21, 88}}, CUBE_COMPONENTS}},
};

static void
border_level(const struct fetch_case *source, int level)
{
   const GLenum target = source->target;
   const int size = 4 >> level;
   enum { FACES = 6, CUBES = 2, TEXELS = CUBES * FACES * 16 };
   float texels[TEXELS][4], depths[TEXELS];
   GLint integers[TEXELS][4];
   for (int i = 0; i < TEXELS; ++i) {
      const int x = i % size, y = i / size % size, z = i / (size * size);
      const float texel[] = {1 + x + 4 * y + 16 * z + 64 * level, 2, 3, 4};
      memcpy(texels[i], texel, sizeof(texel));
      for (int c = 0; c < 4; ++c)
         integers[i][c] = (GLint)texel[c];
      depths[i] = level < 2 ? 0.75f : 1;
   }
   const void *pixels = depths;
   GLenum layout = GL_DEPTH_COMPONENT, type = GL_FLOAT;
   if (source->format == GL_RGBA32I) {
      pixels = integers;
      layout = GL_RGBA_INTEGER;
      type = GL_INT;
   } else if (source->format == GL_RGBA16F) {
      pixels = texels;
      layout = GL_RGBA;
   }
   if (target == GL_TEXTURE_1D)
      p_glTexImage1D(target, level, source->format, size, 0, layout, type, pixels);
   else if (target == GL_TEXTURE_3D || target == GL_TEXTURE_2D_ARRAY)
      p_glTexImage3D(target, level, source->format, size, size, target == GL_TEXTURE_3D ? size : 4, 0,
                     layout, type, pixels);
   else if (target == GL_TEXTURE_CUBE_MAP_ARRAY)
      p_glTexImage3D(target, level, source->format, size, size, CUBES * FACES, 0, layout, type, pixels);
   else if (target == GL_TEXTURE_CUBE_MAP)
      for (int face = 0; face < FACES; ++face)
         p_glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, level, source->format, size, size, 0, layout, type,
                        integers[face * size * size]);
   else
      p_glTexImage2D(target, level, source->format, size, target == GL_TEXTURE_1D_ARRAY ? 4 : size, 0,
                     layout, type, pixels);
}

static GLuint
border_texture(const struct border_case *c)
{
   static const float color[] = {512, 6, 7, 8}, depth[] = {1, 0, 0, 0};
   static const GLint whole[] = {512, 6, 7, 8};
   static const GLint swizzle[] = {GL_ALPHA, GL_ONE, GL_RED, GL_GREEN};
   const GLenum target = c->source.target;
   GLuint name;
   p_glGenTextures(1, &name);
   p_glBindTexture(target, name);
   if (target != GL_TEXTURE_RECTANGLE)
      p_glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, c->one_level ? 0 : 2);
   p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER, c->min);
   p_glTexParameteri(target, GL_TEXTURE_MAG_FILTER, c->mag);
   for (int level = 0; level < (target == GL_TEXTURE_RECTANGLE ? 1 : 3); ++level)
      border_level(&c->source, level);
   p_glTexParameteri(target, GL_TEXTURE_WRAP_S, c->wrap[0]);
   if (c->wrap[1])
      p_glTexParameteri(target, GL_TEXTURE_WRAP_T, c->wrap[1]);
   if (c->wrap[2])
      p_glTexParameteri(target, GL_TEXTURE_WRAP_R, c->wrap[2]);
   if (c->lod_below_zero)
      p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, -1);
   p_glTexParameterf(target, GL_TEXTURE_LOD_BIAS, c->bias);
   for (int i = 0; c->swizzled && i < 4; ++i)
      p_glTexParameteri(target, GL_TEXTURE_SWIZZLE_R + i, swizzle[i]);
   if (c->source.format == GL_RGBA32I)
      p_glTexParameterIiv(target, GL_TEXTURE_BORDER_COLOR, whole);
   else
      p_glTexParameterfv(target, GL_TEXTURE_BORDER_COLOR,
                         c->source.format == GL_RGBA16F ? color : depth);
   if (!strcmp(c->source.sampler, "sampler2DShadow"))
      p_glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
   return name;
}

static GLuint
border_program(const struct fetch_stage *stage, const struct border_case *c, struct fetch_case *points)
{
   *points = c->source;
   for (int i = 0; i < c->count; ++i)
      memcpy(points->points[i].p, c->points[i].p, sizeof(points->points[i].p));
   points->points[c->count].id = FETCH_LAST;
   points->name = c->name;
   return fetch_program(stage, points);
}

static void
border_draw(const struct fetch_stage *stage, const struct border_case *c, const struct fetch_case *points, GLuint prog)
{
   float got[FETCH_POINTS][4];
   if (stage->mode)
      fetch_draw_points(points, prog, stage->mode, got);
   else
      fetch_dispatch_points(points, prog, got);
   for (int i = 0; i < c->count; ++i) {
      const float *want = c->points[i].want;
      bool same = true;
      for (int k = 0; k < 4; ++k)
         same &= fabsf(got[i][k] - want[k]) <= 0.001f * fmaxf(want[k], 1);
      CHECK(same, "border %s, %s, point %d: %g,%g,%g,%g instead of %g,%g,%g,%g", c->name, stage->name, i,
            got[i][0], got[i][1], got[i][2], got[i][3], want[0], want[1], want[2], want[3]);
   }
}

static void
border_finish(const struct fetch_stage *stage, const struct border_case *c, GLuint prog, GLuint texture)
{
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &texture);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "border %s, %s: GL error 0x%x", c->name, stage->name, error);
}

static void
border_from_stage(const struct fetch_stage *stage, const struct border_case *c, GLuint target)
{
   const GLuint texture = border_texture(c);
   struct fetch_case points;
   const GLuint prog = border_program(stage, c, &points);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   border_draw(stage, c, &points, prog);
   border_finish(stage, c, prog, texture);
}

static void
cube_edges_from_stage(const struct fetch_stage *stage, GLuint target)
{
   const GLuint texture = border_texture(&cube_edges[0]);
   struct fetch_case points;
   const GLuint prog = border_program(stage, &cube_edges[0], &points);
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   border_draw(stage, &cube_edges[0], &points, prog);
   p_glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
   border_draw(stage, &cube_edges[1], &points, prog);
   p_glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
   border_draw(stage, &cube_edges[0], &points, prog);
   border_finish(stage, &cube_edges[0], prog, texture);
}

/* One program draws with each of these settings in turn and then, linked again,
 * in the opposite order: what was compiled for one must not serve the next. */
#define TURNS_ANY (-1)   /* GL leaves this value open */
#define TURNS_LOD(sampler, kind)                                               \
   BORDER_##kind(2D, sampler, "textureLod(tex,vec2(p.xy)/8.0,float(p.w)/2.0).rrrr")
/* One row further is one texel of the first level, so its level is 0. */
#define TURNS_BIAS(sampler, kind)                                              \
   BORDER_##kind(2D, sampler, "textureOffset(tex,vec2(float(p.x)/8.0,gl_FragCoord.y/4.0),ivec2(1,0),float(p.w)).rrrr")
/* The level is -1, or 3 where p.z is 16. */
#define TURNS_SCALED_BIAS(sampler, kind)                                       \
   BORDER_##kind(2D, sampler, "textureOffset(tex,vec2(float(p.x)/8.0,gl_FragCoord.y*float(p.z)/8.0),ivec2(1,0),float(p.w)).rrrr")
#define TURNS_NEAREST GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST
#define TURNS_EDGE {GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE}
/* The two columns of a quad are one texture to either side of T = 0, so the
 * query starts at level 3. Mirrored first, they would be the same. The level
 * with the bias counts 4096 a quarter, the one that is read 1024. */
#define TURNS_MIRROR {GL_CLAMP_TO_BORDER, GL_MIRROR_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE}
#define TURNS_MIRROR_QUERY(level)                                              \
   BORDER_COLOR(2D, "sampler2D",                                               \
                "vec4(dot(floor(textureQueryLOD(tex,vec2(0.5,mod(gl_FragCoord.x,2.0)*2.0-2.0))*vec2(1,4)+0.5),"  \
                "vec2(1024,4096))+textureLod(tex,vec2(p.xy)/8.0," level ").r)")
#define TURNS_DEPTH                                                            \
   {{GL_DEPTH_COMPONENT16, 0, -1000, 1000, {1, 1}}, {GL_DEPTH_COMPONENT32F, 0, -1000, 1000, {0, 0}}}
#define TURNS_RANGES                                                           \
   {{0, 0, -1000, 1000, {512, 129}}, {0, 0, -1000, -1, {512, 10}}, {0, 16, -1000, 1000, {512, 129}},  \
    {0, -16, -1000, 1000, {512, 10}}, {0, 0, 2, 1, {512, TURNS_ANY}}, {0, 16, -1000, -1, {512, 10}}}
#define TURNS_BIASES                                                           \
   {{0, 0, -1000, 1000, {512, 129}}, {0, 3, -1000, 1000, {129, 129}}, {0, -3, -1000, 1000, {512, 65}}, \
    {0, 16, -1000, 1000, {129, 129}}, {0, -16, -1000, 1000, {512, 1}}}
/* The four texels of a gather, two digits each, or the texel of a lookup. Only
 * the lookup follows the bias and the range. */
#define TURNS_GATHER(dimensions, sampler, at)                                  \
   BORDER_WHOLE(dimensions, sampler,                                           \
                "p.w==1?textureLod(tex," at ",0.0).rrrr:"                      \
                "ivec4(dot(vec4(textureGather(tex," at ")),vec4(1,100,10000,1000000)))")
#define TURNS_GATHERED 6071110
#define TURNS_GATHERS                                                          \
   {{0, 0, -1000, 1000, {TURNS_GATHERED, 11}}, {0, 0, 1, 1000, {TURNS_GATHERED, 70}},  \
    {0, 1, -1000, 1000, {TURNS_GATHERED, 70}}}
#define TURNS_CUBE_GATHERS                                                     \
   {{0, 0, -1000, 1000, {TURNS_GATHERED, 11}}, {0, 0, 1, 1000, {TURNS_GATHERED, 70}},  \
    {0, 1, -1000, 1000, {TURNS_GATHERED, 70}}, {0, 1, -1000, 1000, {TURNS_GATHERED, 70}, true},  \
    {0, 0, 1, 1000, {TURNS_GATHERED, 70}, true}, {0, 0, -1000, 1000, {TURNS_GATHERED, 11}, true}}

static const struct turns_case {
   struct border_case base;
   struct turn {
      GLenum format;   /* 0 for that of the case */
      float bias, min_lod, max_lod, want[3];
      bool seamless;
   } turns[6];
   bool fragment_only;
} turns_cases[] = {
   /* GL limits a reference of 1.5 to 1 for fixed-point depth only. */
   {{"depth formats, no border", BORDER_DEPTH(GL_DEPTH_COMPONENT16,
      "textureLod(tex,vec3(vec2(p.xy)/8.0,1.5),float(p.w)/2.0)"), TURNS_NEAREST,
     TURNS_EDGE, 2, {{{4, 4, 0, 4}}, {{-2, 4, 0, 4}}}}, TURNS_DEPTH},
   /* WebGPU has no sampler for this bias either. */
   {{"depth formats, no border, a bias past the limit", BORDER_DEPTH(GL_DEPTH_COMPONENT16,
      "textureLod(tex,vec3(vec2(p.xy)/8.0,1.5),float(p.w)/2.0)"), TURNS_NEAREST, TURNS_EDGE, 1, {{{4, 4, 0, 4}}}},
    {{GL_DEPTH_COMPONENT16, 16, -1000, 1000, {1}}, {GL_DEPTH_COMPONENT32F, 16, -1000, 1000, {0}}}},
   {{"depth formats", BORDER_DEPTH(GL_DEPTH_COMPONENT16, "textureLod(tex,vec3(vec2(p.xy)/8.0,1.5),float(p.w)/2.0)"),
     TURNS_NEAREST, BORDER_EDGE, 2, {{{4, 4, 0, 4}}, {{-2, 4, 0, 4}}}}, TURNS_DEPTH},
   {{"level ranges", TURNS_LOD("sampler2D", COLOR), TURNS_NEAREST, BORDER_EDGE,
     2, {{{-2, 4, 0, 0}}, {{3, 4, 0, 4}}}}, TURNS_RANGES},
   {{"integer level ranges", TURNS_LOD("isampler2D", WHOLE), TURNS_NEAREST, BORDER_EDGE,
     2, {{{-2, 4, 0, 0}}, {{3, 4, 0, 4}}}}, TURNS_RANGES},
   {{"two biases", TURNS_BIAS("sampler2D", COLOR), TURNS_NEAREST, BORDER_EDGE,
     2, {{{-6, 0, 0, -1}}, {{-2, 0, 0, 4}}}}, TURNS_BIASES, .fragment_only = true},
   {{"two integer biases", TURNS_BIAS("isampler2D", WHOLE), TURNS_NEAREST, BORDER_EDGE,
     2, {{{-6, 0, 0, -1}}, {{-2, 0, 0, 4}}}}, TURNS_BIASES, .fragment_only = true},
   {{"no border, integer gathers and a level range", TURNS_GATHER(2D, "isampler2D", "vec2(p.xy)/8.0"), TURNS_NEAREST,
     TURNS_EDGE, 2, {{{4, 4, 0, 0}}, {{4, 4, 0, 1}}}}, TURNS_GATHERS},
   {{"integer gathers and a level range", TURNS_GATHER(2D, "isampler2D", "vec2(p.xy)/8.0"), TURNS_NEAREST,
     BORDER_EDGE, 2, {{{4, 4, 0, 0}}, {{4, 4, 0, 1}}}}, TURNS_GATHERS},
   {{"no border, integer cube gathers and a level range", TURNS_GATHER(CUBE_MAP, "isamplerCube", "vec3(p.xyz)"),
     TURNS_NEAREST, TURNS_EDGE, 2, {{{8, -1, -1, 0}}, {{8, -1, -1, 1}}}}, TURNS_CUBE_GATHERS},
   {{"no border, integer cube array gathers and a level range",
     TURNS_GATHER(CUBE_MAP_ARRAY, "isamplerCubeArray", "vec4(p.xyz,0)"),
     TURNS_NEAREST, TURNS_EDGE, 2, {{{8, -1, -1, 0}}, {{8, -1, -1, 1}}}}, TURNS_CUBE_GATHERS},
   /* The driver computes integer lookups itself, so these need no sampler. The
    * lookups at the levels -1 and 3 end at level 1 because GL_MAX_TEXTURE_LOD_BIAS
    * is 2. A larger bias would take them past the levels of the texture. */
   {{"no border, integer level ranges", TURNS_LOD("isampler2D", WHOLE), TURNS_NEAREST, TURNS_EDGE,
     3, {{{-2, 4, 0, 0}}, {{-2, 4, 0, -2}}, {{-2, 4, 0, 6}}}},
    {{0, 0, -1000, 1000, {9, 9, 129}}, {0, 0, -1000, -1, {9, 9, 9}}, {0, 16, -1000, 1000, {129, 69, 129}},
     {0, -16, -1000, 1000, {9, 9, 69}}, {0, 1, -1000, 1000, {69, 9, 129}}, {0, 16, -1000, -1, {9, 9, 9}}}},
   {{"no border, two integer biases", TURNS_SCALED_BIAS("isampler2D", WHOLE), TURNS_NEAREST, TURNS_EDGE,
     3, {{{-2, 0, 1, -1}}, {{-2, 0, 1, 4}}, {{-2, 0, 16, -4}}}},
    {{0, 0, -1000, 1000, {1, 65, 69}}, {0, 3, -1000, 1000, {65, 65, 129}}, {0, -2, -1000, 1000, {1, 65, 69}},
     {0, 16, -1000, 1000, {65, 65, 129}}, {0, -16, -1000, 1000, {1, 1, 69}}}, .fragment_only = true},
   {{"no border, a rectangle with a bias", BORDER_COLOR(RECTANGLE, "sampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
     GL_NEAREST, GL_NEAREST, TURNS_EDGE, 1, {{{3, 3}}}}, {{0, 1, -1000, 1000, {6}}, {0, -1, -1000, 1000, {6}}}},
   /* The levels are -3 and -1. Below 0 the lookup magnifies and reads a texel,
    * and above it blends a quarter of the next one. */
   {{"no border, a rectangle with a bias and two filters", BORDER_COLOR(RECTANGLE, "sampler2DRect",
      "texture(tex,vec2(0.75+(gl_FragCoord.x-0.5-float(p.x))/float(p.w),0.5)).rrrr"),
     GL_LINEAR, GL_NEAREST, TURNS_EDGE, 2, {{{0, 0, 0, 8}}, {{1, 0, 0, 2}}}},
    {{0, 0, -1000, 1000, {1, 1}}, {0, 2, -1000, 1000, {1, 1.25f}}, {0, 4, -1000, 1000, {1, 1.25f}},
     {0, -4, -1000, 1000, {1, 1}}}, .fragment_only = true},
   /* The same with 2, 1/2 and 1/8 texels for each pixel, so the levels are 1,
    * -1 and -3. */
   {{"no border, a rectangle with gradients", BORDER_COLOR(RECTANGLE, "sampler2DRect",
      "textureGrad(tex,vec2(0.75,0.5),vec2(float(p.w)/8.0,0),vec2(0)).rrrr"),
     GL_LINEAR, GL_NEAREST, TURNS_EDGE, 3, {{{0, 0, 0, 16}}, {{0, 0, 0, 4}}, {{0, 0, 0, 1}}}},
    {{0, 0, -1000, 1000, {1.25f, 1, 1}}, {0, -2, -1000, 1000, {1, 1, 1}}, {0, 2, -1000, 1000, {1.25f, 1.25f, 1}},
     {0, 4, -1000, 1000, {1.25f, 1.25f, 1}}, {0, -4, -1000, 1000, {1, 1, 1}}}},
   {{"no border, an integer rectangle with a bias",
     BORDER_WHOLE(RECTANGLE, "isampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
     GL_NEAREST, GL_NEAREST, TURNS_EDGE, 1, {{{3, 3}}}},
    {{0, 1, -1000, 1000, {6}}, {0, 16, -1000, 1000, {6}}, {0, -16, -1000, 1000, {6}}}},
   /* Without a border the driver replaces a sampler that WebGPU cannot make by
    * a nearest one without bias, in every stage. That is no answer in general,
    * but it is the right one here. */
   {{"no border, a bias past the limit", TURNS_LOD("sampler2D", COLOR), TURNS_NEAREST, TURNS_EDGE,
     1, {{{4, 4, 0, -4}}}}, {{0, 16, -1000, 1000, {11}}, {0, 0, -1000, 1000, {11}}}},
   {{"no border, a range below zero", BORDER_COLOR(2D, "sampler2D", "textureLod(tex,vec2(p.xy)/16.0,float(p.w)/2.0).rrrr"),
     GL_LINEAR, GL_NEAREST, TURNS_EDGE, 1, {{{7, 6, 0, 2}}}, .one_level = true}, {{0, 0, -1000, -1, {6}}}},
   {{"no border, a rectangle with a bias past the limit", BORDER_COLOR(RECTANGLE, "sampler2DRect", "texture(tex,vec2(p.xy)/2.0).rrrr"),
     GL_NEAREST, GL_NEAREST, TURNS_EDGE, 1, {{{3, 3}}}}, {{0, 16, -1000, 1000, {6}}}},
   /* A pixel is two textures wide, so the query starts at level 3 of 0 to 2.
    * The lookup beside it starts at level 0. */
   {{"a level query", BORDER_COLOR(2D, "sampler2D",
      "vec4(textureQueryLOD(tex,gl_FragCoord.xy*2.0).x+textureLod(tex,vec2(p.xy)/8.0,0.0).r)"), TURNS_NEAREST, BORDER_EDGE,
     2, {{{4, 4}}, {{-2, 4}}}},
    {{0, 16, -1000, 1000, {131, 514}}, {0, -16, -1000, 1000, {12, 513}}, {0, 0, -1000, 1000, {13, 514}},
     {0, 1, -1000, 1, {71, 513}}, {0, -1.75, -1000, 1000, {12, 513}}}, .fragment_only = true},
   {{"a level query across a mirror", TURNS_MIRROR_QUERY("0.0"), TURNS_NEAREST, TURNS_MIRROR,
     2, {{{4, 4}}, {{-2, 4}}}},
    {{0, 16, -1000, 1000, {84097, 84480}}, {0, 0, -1000, 1000, {51211, 51712}},
     {0, -1.75, -1000, 1000, {21515, 22016}}, {0, 0, -1000, 1, {50187, 50688}}}, .fragment_only = true},
   {{"a level query across a mirror, unlike filters", TURNS_MIRROR_QUERY("1.0"), GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR,
     TURNS_MIRROR, 2, {{{4, 4}}, {{-2, 4}}}}, {{0, 0, -1000, 1000, {51270, 51712}}}, .fragment_only = true},
   /* The mirrored axis alone asks for level 3. Folded, it leaves the two texels
    * of the other axis and level 1, which hides a missing maximum. Then the level
    * is halfway between two, where OpenGL allows both and prefers the lower one,
    * and the minimum lies above the maximum, where native drivers read it. */
   {{"a level query up to the maximum", BORDER_COLOR(2D, "sampler2D",
     "vec4(textureQueryLOD(tex,mod(gl_FragCoord.yx,2.0)*vec2(0.5,2.0)-vec2(0.0,2.0)).x*1024.0"
     "+textureLod(tex,vec2(p.xy)/8.0,0.0).r)"), TURNS_NEAREST, TURNS_MIRROR, 2, {{{4, 4}}, {{-2, 4}}}},
    {{0, 0, -1000, 1, {1035, 1536}}, {0, 0, -1000, 1000, {2059, 2560}}, {0, 0, 1.5, 1.5, {1094, 1536}},
     {0, 0, 2, 1, {2177, 2560}}}, .fragment_only = true},
};

static void
turns_draw(const struct fetch_stage *stage, const struct turns_case *c, const struct turn *turn, GLuint prog,
           const char *order)
{
   struct border_case one = c->base;
   if (turn->format)
      one.source.format = turn->format;
   const GLuint texture = border_texture(&one);
   const GLenum target = one.source.target;
   p_glTexParameterf(target, GL_TEXTURE_LOD_BIAS, turn->bias);
   p_glTexParameterf(target, GL_TEXTURE_MIN_LOD, turn->min_lod);
   p_glTexParameterf(target, GL_TEXTURE_MAX_LOD, turn->max_lod);
   for (int i = 0; i < one.count; ++i)
      memcpy(one.source.points[i].p, one.points[i].p, sizeof(one.points[i].p));
   one.source.points[one.count].id = FETCH_LAST;
   float got[FETCH_POINTS][4];
   if (turn->seamless)
      p_glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
   if (stage->mode)
      fetch_draw_points(&one.source, prog, stage->mode, got);
   else
      fetch_dispatch_points(&one.source, prog, got);
   p_glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
   for (int i = 0; i < one.count; ++i)
      CHECK(turn->want[i] == TURNS_ANY || got[i][0] == turn->want[i],
            "border %s, %s, %s, turn %d, point %d: %g instead of %g", one.name, stage->name, order,
            (int)(turn - c->turns), i, got[i][0], turn->want[i]);
   p_glDeleteTextures(1, &texture);
}

static void
turns_from_stage(const struct fetch_stage *stage, const struct turns_case *c, GLuint target)
{
   int count = 0;
   while (count < (int)FETCH_COUNT(c->turns) && c->turns[count].max_lod)
      ++count;
   struct fetch_case source = c->base.source;
   source.name = c->base.name;
   for (int backwards = 0; backwards < 2; ++backwards) {
      const GLuint prog = fetch_program(stage, &source);
      p_glBindFramebuffer(GL_FRAMEBUFFER, target);
      p_glUseProgram(prog);
      for (int i = 0; i < count; ++i)
         turns_draw(stage, c, &c->turns[backwards ? count - 1 - i : i], prog, backwards ? "backwards" : "forwards");
      p_glUseProgram(0);
      p_glDeleteProgram(prog);
   }
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "border %s, %s: GL error 0x%x", c->base.name, stage->name, error);
}

/* One sampler object, which only the lowering of a border can serve, reads a
 * texture that has the border and one that has not, in turn. */
static void
border_sampler_object(GLuint target)
{
   static const struct border_case cases[] = {
      {"3d, one sampler object", BORDER_COLOR(3D, "sampler3D", "textureLod(tex,vec3(p.xyz)/8.0,float(p.w)/2.0).rrrr"),
       TURNS_NEAREST, TURNS_EDGE, 2, {{{4, 4, -2, -4}, BORDER_ALL(512)}, {{4, 4, 4, -4}, BORDER_ALL(43)}}},
      {"2d, one sampler object", TURNS_LOD("sampler2D", COLOR), TURNS_NEAREST, TURNS_EDGE,
       1, {{{4, 4, 0, -4}, BORDER_ALL(11)}}},
   };
   static const float color[] = {512, 6, 7, 8};
   GLuint sampler, textures[2], programs[2];
   p_glGenSamplers(1, &sampler);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   p_glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   p_glSamplerParameteri(sampler, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_BORDER);
   p_glSamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, 16);
   p_glSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, color);
   for (int i = 0; i < 2; ++i) {
      struct fetch_case source = cases[i].source;
      source.name = cases[i].name;
      textures[i] = border_texture(&cases[i]);
      programs[i] = fetch_program(&fetch_stages[0], &source);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glBindSampler(0, sampler);
   for (int turn = 0; turn < 4; ++turn) {
      const struct border_case *c = &cases[turn % 2];
      struct fetch_case points = c->source;
      for (int i = 0; i < c->count; ++i)
         memcpy(points.points[i].p, c->points[i].p, sizeof(points.points[i].p));
      points.points[c->count].id = FETCH_LAST;
      float got[FETCH_POINTS][4];
      p_glUseProgram(programs[turn % 2]);
      fetch_draw_points(&points, programs[turn % 2], fetch_stages[0].mode, got);
      for (int i = 0; i < c->count; ++i)
         CHECK(got[i][0] == c->points[i].want[0], "border %s, turn %d, point %d: %g instead of %g", c->name, turn, i,
               got[i][0], c->points[i].want[0]);
   }
   p_glUseProgram(0);
   p_glBindSampler(0, 0);
   p_glDeleteSamplers(1, &sampler);
   for (int i = 0; i < 2; ++i)
      p_glDeleteProgram(programs[i]);
   p_glDeleteTextures(2, textures);
}

static void
scaled_blit(void)
{
   enum { FROM = 4, TO = 8 };
   GLuint textures[2], framebuffers[2];
   p_glGenTextures(2, textures);
   p_glGenFramebuffers(2, framebuffers);
   for (int i = 0; i < 2; ++i) {
      const int size = i ? TO : FROM;
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
      p_glBindFramebuffer(i ? GL_DRAW_FRAMEBUFFER : GL_READ_FRAMEBUFFER, framebuffers[i]);
      p_glFramebufferTexture2D(i ? GL_DRAW_FRAMEBUFFER : GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, textures[i], 0);
   }
   p_glBlitFramebuffer(0, 0, FROM, FROM, 0, 0, TO, TO, GL_COLOR_BUFFER_BIT, GL_LINEAR);
   p_glDeleteFramebuffers(2, framebuffers);
   p_glDeleteTextures(2, textures);
}

/* Mesa binds the samplers again before the next draw, which hides a wrong one
 * from it. So this looks at the bound sampler itself. */
static void
scaled_blit_keeps_sampler(void)
{
#ifdef __wasi__
   const void *bound = wink_test_bound_sampler(0);
   CHECK(bound, "no sampler bound before a blit");
   scaled_blit();
   CHECK(wink_test_bound_sampler(0) == bound, "a blit replaced the bound sampler");
#else
   scaled_blit();
#endif
}

/* A float texture cannot use the sampler, so the driver reads it with another.
 * The integer texture after it can, also when a blit has bound and restored the
 * samplers in between. */
static void
sampler_after_blit(GLuint target)
{
   static const struct border_case cases[] = {
      {"float before a blit", TURNS_LOD("sampler2D", COLOR), TURNS_NEAREST, TURNS_EDGE},
      {"integer after a blit", TURNS_LOD("isampler2D", WHOLE), TURNS_NEAREST, TURNS_EDGE},
   };
   const float wants[] = {11, 129};
   GLuint sampler, textures[2], programs[2];
   p_glGenSamplers(1, &sampler);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glSamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, 16);
   for (int i = 0; i < 2; ++i) {
      struct fetch_case source = cases[i].source;
      source.name = cases[i].name;
      textures[i] = border_texture(&cases[i]);
      programs[i] = fetch_program(&fetch_stages[0], &source);
   }
   for (int i = 0; i < 2; ++i) {
      struct fetch_case points = cases[i].source;
      points.points[0].p[0] = points.points[0].p[1] = 4;
      points.points[0].p[3] = i ? 0 : -4;
      points.points[1].id = FETCH_LAST;
      if (i)
         scaled_blit_keeps_sampler();
      float got[FETCH_POINTS][4];
      p_glBindFramebuffer(GL_FRAMEBUFFER, target);
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glBindSampler(0, sampler);
      p_glUseProgram(programs[i]);
      fetch_draw_points(&points, programs[i], fetch_stages[0].mode, got);
      CHECK(got[0][0] == wants[i], "%s: %g instead of %g", cases[i].name, got[0][0], wants[i]);
   }
   p_glUseProgram(0);
   p_glBindSampler(0, 0);
   p_glDeleteSamplers(1, &sampler);
   for (int i = 0; i < 2; ++i)
      p_glDeleteProgram(programs[i]);
   p_glDeleteTextures(2, textures);
}

static void
sampled_stage_cases(const struct fetch_stage *stage, const char *context, GLuint target)
{
   for (unsigned i = 0; i < FETCH_COUNT(sampled_cases); ++i)
      sampled_from_stage(stage, &sampled_cases[i], context, target);
   for (unsigned i = 0; i < FETCH_COUNT(offset_cases); ++i)
      offset_from_stage(stage, &offset_cases[i], context, target);
   for (unsigned i = 0; i < FETCH_COUNT(border_cases); ++i)
      border_from_stage(stage, &border_cases[i], target);
   cube_edges_from_stage(stage, target);
   for (unsigned i = 0; i < FETCH_COUNT(turns_cases); ++i)
      if (stage == fetch_stages || !turns_cases[i].fragment_only)
         turns_from_stage(stage, &turns_cases[i], target);
   if (stage == fetch_stages) {
      border_sampler_object(target);
      sampler_after_blit(target);
   }
   if (stage->mode)
      sampled_after_refused_draw(stage, context, target);
}

/* A 1D array keeps every level it was given, in any order. Its first level is
 * 7 texels wide, which cannot be guessed from the levels above. */
static void
array_levels(bool smallest_first, GLuint target)
{
   enum { WIDTH = 7, LAYERS = 3, LEVELS = 3 };
   static const struct fetch_case c = {
      "levels of a 1d array", "sampler1DArray", "texelFetch(tex,p.xy,p.w)", GL_TEXTURE_1D_ARRAY, GL_R32F, FETCH_WHOLE, 0,
      {{{0}, 1}, {{6, 2}, 23}, {{0, 0, 0, 1}, 65}, {{2, 1, 0, 1}, 75}, {{0, 0, 0, 2}, 129}, {{0, 2, 0, 2}, 145}, FETCH_END}};
   const char *order = smallest_first ? "smallest first" : "largest first";
   GLuint texture;
   p_glGenTextures(1, &texture);
   p_glBindTexture(c.target, texture);
   for (int i = 0; i < LEVELS; ++i) {
      const int level = smallest_first ? LEVELS - 1 - i : i, width = WIDTH >> level;
      float texels[WIDTH * LAYERS];
      for (int at = 0; at < width * LAYERS; ++at)
         texels[at] = 1 + at % width + 8 * (at / width) + 64 * level;
      p_glTexImage2D(c.target, level, c.format, width, LAYERS, 0, GL_RED, GL_FLOAT, texels);
   }
   p_glTexParameteri(c.target, GL_TEXTURE_MAX_LEVEL, LEVELS - 1);
   p_glTexParameteri(c.target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(c.target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   const GLuint prog = fetch_program(&fetch_stages[0], &c);
   float got[FETCH_POINTS][4];
   p_glBindFramebuffer(GL_FRAMEBUFFER, target);
   p_glUseProgram(prog);
   fetch_draw_points(&c, prog, fetch_stages[0].mode, got);
   for (unsigned i = 0; c.points[i].id != FETCH_LAST; ++i)
      CHECK(got[i][0] == c.points[i].id, "%s, %s, point %u: %g instead of %d", c.name, order, i, got[i][0],
            c.points[i].id);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteTextures(1, &texture);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "%s, %s: GL error 0x%x", c.name, order, error);
}

static void
texel_fetch_bounds(const char *context)
{
   GLint major = 0, minor = 0;
   p_glGetIntegerv(GL_MAJOR_VERSION, &major);
   p_glGetIntegerv(GL_MINOR_VERSION, &minor);
   /* Views, multisample storage, tessellation and compute. */
   const bool all = 10 * major + minor >= 43;
   GLuint vao, target, fbo;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glActiveTexture(GL_TEXTURE0);
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, FETCH_POINTS, 1, 0, GL_RGBA, GL_FLOAT, NULL);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
   array_levels(false, fbo);
   array_levels(true, fbo);
   for (unsigned i = 0; i < FETCH_COUNT(fetch_stages); ++i) {
      if (!all && fetch_stages[i].mode != GL_TRIANGLES)
         continue;
      fetch_stage_cases(&fetch_stages[i], all, context, fbo);
      sampled_stage_cases(&fetch_stages[i], context, fbo);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &target);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* GLSL has no bias for a rectangle texture, but a fragment program has. The
 * values are those of the rectangle with a bias and two filters. */
static void
rectangle_program_bias(void)
{
   static const char vertex[] = "#version 130\nvoid main(){gl_Position=" FETCH_CORNER ";}";
   static const char fragment[] =
      "!!ARBfp1.0\nPARAM c=program.local[0];TEMP at;"
      "MAD at.x,fragment.position.x,c.x,c.y;MOV at.y,c.w;MOV at.w,c.z;"
      "TXB result.color,at,texture[0],RECT;END";
   /* The level is log2(step) before the bias. */
   static const struct {
      float sampler_bias, shader_bias, step, want;
   } cases[] = {
      {4, -2, 0.5f, 1.25f}, {2, 2, 0.125f, 1}, {-4, 2, 2, 1}, {0, 4, 0.125f, 1}, {0, 2, 0.5f, 1.25f},
      {0, -4, 8, 1.25f}, {0, -2, 2, 1}, {0, 0, 2, 1.25f}, {0, 0, 0.5f, 1}, {4, 0, 0.125f, 1},
   };
   static const struct border_case rectangle = {
      "rectangle", {.sampler = "sampler2DRect", .target = GL_TEXTURE_RECTANGLE, .format = GL_RGBA16F},
      GL_LINEAR, GL_NEAREST, TURNS_EDGE,
   };
   GLuint vao, target, fbo, program;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
   p_glGenProgramsARB(1, &program);
   p_glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, program);
   p_glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, sizeof(fragment) - 1, fragment);
   p_glEnable(GL_FRAGMENT_PROGRAM_ARB);
   const GLuint corners = p_glCreateProgram(), shader = compile(GL_VERTEX_SHADER, vertex);
   p_glAttachShader(corners, shader);
   p_glLinkProgram(corners);
   p_glUseProgram(corners);
   p_glViewport(0, 0, 1, 1);
   const GLuint texture = border_texture(&rectangle);
   for (unsigned i = 0; i < FETCH_COUNT(cases); ++i) {
      float got[4];
      p_glTexParameterf(GL_TEXTURE_RECTANGLE, GL_TEXTURE_LOD_BIAS, cases[i].sampler_bias);
      p_glProgramLocalParameter4fARB(GL_FRAGMENT_PROGRAM_ARB, 0, cases[i].step, 0.75f - cases[i].step / 2,
                                     cases[i].shader_bias, 0.5f);
      p_glClearColor(fetch_nothing[0], fetch_nothing[1], fetch_nothing[2], fetch_nothing[3]);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, got);
      CHECK(got[0] == cases[i].want, "rectangle program, biases %g and %g, step %g: %g instead of %g",
            cases[i].sampler_bias, cases[i].shader_bias, cases[i].step, got[0], cases[i].want);
   }
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "rectangle program: GL error 0x%x", error);
   p_glUseProgram(0);
   p_glDisable(GL_FRAGMENT_PROGRAM_ARB);
   p_glDeleteProgramsARB(1, &program);
   p_glDeleteShader(shader);
   p_glDeleteProgram(corners);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &texture);
   p_glDeleteTextures(1, &target);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

static void
rectangle_program_context(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_COMPAT;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: rectangle program context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   rectangle_program_bias();
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

static void
texel_fetch_contexts(const char *label, wink_surface *surface)
{
   for (unsigned robust = 0; robust < 2; ++robust) {
      wink_context_attribs ca;
      wink_context_attribs_default(&ca);
      ca.api = WINK_API_OPENGL_CORE;
      ca.flags = robust ? WINK_CONTEXT_ROBUST_ACCESS : 0;
      int status = 0;
      wink_context *ctx = wink_context_create(&ca, &status);
      CHECK(ctx, "%s: texel fetch context: %s", label, wink_status_string(status));
      if (!ctx)
         return;
      wink_make_current(ctx, surface, surface);
      texel_fetch_bounds(robust ? "robust context" : "ordinary context");
      wink_make_current(NULL, NULL, NULL);
      wink_context_destroy(ctx);
   }
}

/* The fragment shader's colour is set once. The vertex shader's block is sent
 * for every draw, until the driver has gone round its ring of constants a few
 * times. The colour must outlive that. */
static void
uniform_set_once(void)
{
   enum { BLOCK_VECTORS = 1000, DRAWS = 1700 };
   static GLfloat block[BLOCK_VECTORS][4];
   GLint major = 0, vectors = 0;
   p_glGetIntegerv(GL_MAJOR_VERSION, &major);
   p_glGetIntegerv(GL_MAX_VERTEX_UNIFORM_COMPONENTS, &vectors);
   if (major < 4 || vectors < BLOCK_VECTORS * 4)
      return;
   const GLuint prog = link_program(
      "#version 150 core\nuniform vec4 block[1000];\n"
      "void main() { gl_Position=vec4(vec2(gl_VertexID%2,gl_VertexID/2)*4.0-1.0,0,1)+block[gl_VertexID*300]; }",
      "#version 150 core\nuniform vec4 once; out vec4 color; void main() { color=once; }", "uniform set once");
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glUniform4f(p_glGetUniformLocation(prog, "once"), 1, 0, 0, 1);
   const GLint at = p_glGetUniformLocation(prog, "block");
   for (unsigned i = 0; i < DRAWS; ++i) {
      /* Mesa sends nothing for values that did not change. */
      block[BLOCK_VECTORS - 1][0] = (float)i;
      p_glUniform4fv(at, BLOCK_VECTORS, block[0]);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   /* Only now, because reading makes st/mesa send every constant again. */
   GLubyte px[4] = {0};
   p_glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(px[0] == 255 && !px[1] && !px[2], "a uniform set once: %u,%u,%u, want 255,0,0", px[0], px[1], px[2]);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* An upload or a copy into a view converts to the view's format, whatever the
 * format of the texture under it. Every texel of that texture is compared. */
enum view_write { VIEW_UPLOAD, VIEW_UPLOAD_BUFFER, VIEW_COPY, VIEW_WRITES };

struct view_conversion {
   const char *name;
   GLenum parent, parent_layout, parent_type; /* the last two read its bits */
   int words;                                 /* 32-bit words in a texel */
   GLenum view, layout, type;
   GLenum source;      /* holds the pixels as they are, for a copy */
   GLenum source_view; /* the copy reads them through a view of this format */
   size_t size;
   const void *pixels;     /* 2x2 texels */
   GLuint expected[16];    /* the same in the view's format */
};

static void
view_conversion(const struct view_conversion *c, enum view_write how)
{
   enum { SIZE = 8, LEVELS = 2, LAYERS = 3, LEVEL = 1, LAYER = 2, AT = 1, RECT = 2, WORDS = SIZE * SIZE * LAYERS * 4 };
   static const char *const writes[VIEW_WRITES] = {"an upload", "an upload from a buffer", "a copy"};
   const GLuint before = 0x12345678;
   GLuint old[WORDS], textures[4], buffer, fbo;
   for (int i = 0; i < WORDS; ++i)
      old[i] = before;
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   p_glGenTextures(4, textures);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, LEVELS, c->parent, SIZE, SIZE, LAYERS);
   for (int level = 0; level < LEVELS; ++level)
      p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, 0, SIZE >> level, SIZE >> level, LAYERS, c->parent_layout,
                        c->parent_type, old);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], c->view, LEVEL, 1, LAYER, 1);
   p_glGenBuffers(1, &buffer);
   p_glGenFramebuffers(1, &fbo);
   if (how == VIEW_UPLOAD) {
      p_glBindTexture(GL_TEXTURE_2D, textures[1]);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, AT, AT, RECT, RECT, c->layout, c->type, c->pixels);
   }
   if (how == VIEW_UPLOAD_BUFFER) {
      p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
      p_glBufferData(GL_PIXEL_UNPACK_BUFFER, c->size, c->pixels, GL_STATIC_DRAW);
      p_glBindTexture(GL_TEXTURE_2D, textures[1]);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, AT, AT, RECT, RECT, c->layout, c->type, NULL);
      p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
   }
   if (how == VIEW_COPY) {
      p_glBindTexture(GL_TEXTURE_2D, textures[2]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, c->source, RECT, RECT);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, RECT, RECT, c->layout, c->type, c->pixels);
      GLuint source = textures[2];
      if (c->source_view) {
         source = textures[3];
         p_glTextureView(source, GL_TEXTURE_2D, textures[2], c->source_view, 0, 1, 0, 1);
      }
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", c->name);
      p_glBindTexture(GL_TEXTURE_2D, textures[1]);
      p_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, AT, AT, 0, 0, RECT, RECT);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   }
   for (int level = 0; level < LEVELS; ++level) {
      GLuint got[WORDS] = {0};
      const int size = SIZE >> level;
      int wrong = 0, first = -1;
      p_glGetTexImage(GL_TEXTURE_2D_ARRAY, level, c->parent_layout, c->parent_type, got);
      for (int i = 0; i < size * size * LAYERS * c->words; ++i) {
         const int texel = i / c->words, x = texel % size - AT, y = texel / size % size - AT;
         const bool in = level == LEVEL && texel / (size * size) == LAYER && x >= 0 && x < RECT && y >= 0 && y < RECT;
         if (got[i] == (in ? c->expected[(y * RECT + x) * c->words + i % c->words] : before))
            continue;
         first = wrong++ ? first : i;
      }
      CHECK(!wrong, "%s into %s: %d words of level %d wrong, word %d is %08x", writes[how], c->name, wrong, level,
            first, got[first < 0 ? 0 : first]);
   }
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteTextures(4, textures);
   p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s into %s: context failed", writes[how], c->name);
}

static void
view_conversions(void)
{
   static const GLfloat colors[4][4] = {{1, 0, 0.2f, 0.4f}, {0, 1, 0, 1}, {0.6f, 0.8f, 1, 0}, {0, 0, 0, 0.2f}};
   static const GLushort halves[4] = {0x3c00, 0xc000, 0x3800, 0x4400}; /* 1, -2, 0.5, 4 */
   static const GLushort pairs[4][2] = {{0x3c00, 0xc000}, {0x3800, 0x4400}, {0x4400, 0x3c00}, {0xc000, 0x3800}};
   static const GLushort shorts[4] = {0xbeef, 0x3c00, 0x1234, 0x7001};
   static const GLubyte bytes[4][4] = {{255, 0, 0, 255}, {0, 255, 0, 0}, {0, 0, 255, 255}, {255, 255, 0, 0}};
   enum { ONE = 0x3f800000, MINUS_TWO = 0xc0000000, HALF = 0x3f000000, FOUR = 0x40800000 };
   static const struct view_conversion cases[] = {
      {"rgba8 over r32ui", GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, 1, GL_RGBA8, GL_RGBA, GL_FLOAT, GL_RGBA32F, 0,
       sizeof(colors), colors, {0x663300ff, 0xff00ff00, 0x00ffcc99, 0x33000000}},
      {"r32f over rgba8", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 1, GL_R32F, GL_RED, GL_HALF_FLOAT, GL_R16F, 0,
       sizeof(halves), halves, {ONE, MINUS_TWO, HALF, FOUR}},
      {"r32ui over rg16f", GL_RG16F, GL_RG, GL_HALF_FLOAT, 1, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_SHORT, GL_R16UI, 0,
       sizeof(shorts), shorts, {0xbeef, 0x3c00, 0x1234, 0x7001}},
      {"rg32f over rgba16f", GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 2, GL_RG32F, GL_RG, GL_HALF_FLOAT, GL_RG16F, 0,
       sizeof(pairs), pairs, {ONE, MINUS_TWO, HALF, FOUR, FOUR, ONE, MINUS_TWO, HALF}},
      {"rgba32f over rgba32ui", GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, 4, GL_RGBA32F, GL_RGBA,
       GL_UNSIGNED_BYTE, GL_RGBA8, 0, sizeof(bytes), bytes,
       {ONE, 0, 0, ONE, 0, ONE, 0, 0, 0, 0, ONE, ONE, ONE, ONE, 0, 0}},
   };
   /* RGB9_E5 can't be drawn to, so the copy into it converts on the CPU. As RGBA8 the pixels are black, red, green and
    * blue, with 0x3f for alpha. */
   static const GLuint words[4] = {0x3f000000, 0x3f0000ff, 0x3f00ff00, 0x3fff0000};
   static const struct view_conversion two_views = {
      "rgb9_e5 over rg16f from rgba8 over r32f", GL_RG16F, GL_RG, GL_HALF_FLOAT, 1, GL_RGB9_E5, GL_RED, GL_FLOAT,
      GL_R32F, GL_RGBA8, sizeof(words), words, {0, 0x80000100, 0x80020000, 0x84000000}};
   if (!offers_gl(43))
      return;
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
      for (int how = 0; how < VIEW_WRITES; ++how)
         view_conversion(&cases[i], how);
   view_conversion(&two_views, VIEW_COPY);
}

/* A renderbuffer that gets its storage from an sRGB texture, as its first or in place of another format's. It is only read
 * from, so no draw looks at it before the copy. Taken for R32F, the pixel would be a large negative number. */
static void
image_renderbuffers(void)
{
   static const struct {
      const char *name;
      GLenum format, layout, type;
      GLuint expected[2];
   } targets[] = {
      {"rgba16f", GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, {0x00003c00, 0x3c000000}},
      {"rgb9_e5", GL_RGB9_E5, GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV, {0x80000100}}, /* converted on the CPU */
   };
   static const GLubyte red[4] = {255, 0, 0, 255};
   enum { TARGETS = sizeof(targets) / sizeof(targets[0]), FIRST = 0, REPLACED = 1, WAYS };
   static const char *const ways[WAYS] = {"first storage", "new storage"};
   typedef void (*Import)(GLenum, void *);
   Import import = (Import)wink_get_proc_address("glEGLImageTargetRenderbufferStorageOES");
   GLuint source, fbo;
   p_glGenTextures(1, &source);
   p_glBindTexture(GL_TEXTURE_2D, source);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, red);
   int status = 0;
   wink_image *image = wink_image_create_texture_2d(source, &status);
   CHECK(import && image, "image renderbuffer: no image, %d", status);
   if (!import || !image) {
      p_glDeleteTextures(1, &source);
      return;
   }
   p_glGenFramebuffers(1, &fbo);
   for (int n = 0; n < TARGETS * WAYS; ++n) {
      const int t = n / WAYS, way = n % WAYS;
      GLuint renderbuffer, target, got[2] = {0};
      p_glGenRenderbuffers(1, &renderbuffer);
      p_glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
      if (way == REPLACED)
         p_glRenderbufferStorage(GL_RENDERBUFFER, GL_R32F, 1, 1);
      import(GL_RENDERBUFFER, image);
      p_glGenTextures(1, &target);
      p_glBindTexture(GL_TEXTURE_2D, target);
      p_glTexImage2D(GL_TEXTURE_2D, 0, targets[t].format, 1, 1, 0, targets[t].layout, targets[t].type, NULL);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
      p_glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
      CHECK(p_glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "image renderbuffer, %s: incomplete", ways[way]);
      p_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, 1, 1);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
      p_glGetTexImage(GL_TEXTURE_2D, 0, targets[t].layout, targets[t].type, got);
      CHECK(!memcmp(got, targets[t].expected, sizeof(got)), "image renderbuffer, %s, copied to %s: %08x %08x", ways[way],
            targets[t].name, got[0], got[1]);
      p_glBindTexture(GL_TEXTURE_2D, 0);
      p_glDeleteTextures(1, &target);
      p_glBindRenderbuffer(GL_RENDERBUFFER, 0);
      p_glDeleteRenderbuffers(1, &renderbuffer);
   }
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &source);
   wink_image_destroy(image);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "image renderbuffer: context failed");
}

static void
newest_core_context(const char *label, wink_surface *surface, void (*check)(void))
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: newest core context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   check();
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

static GLuint
link_stages(const GLenum *stages, const char *const *sources, unsigned count, const char *name)
{
   GLuint prog = p_glCreateProgram();
   for (unsigned i = 0; i < count; ++i) {
      GLuint shader = compile(stages[i], sources[i]);
      p_glAttachShader(prog, shader);
      p_glDeleteShader(shader);
   }
   p_glLinkProgram(prog);
   GLint linked = 0;
   p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   char log[512] = "";
   if (!linked)
      p_glGetProgramInfoLog(prog, sizeof(log), NULL, log);
   CHECK(linked, "%s: link: %s", name, log);
   return prog;
}

/* imageStore changes only the texels it names (OpenGL 4.6, section 8.26).
 *
 * Most checks fill one level with 0.25, store 0.75 into every second 4x4 tile
 * through a write-only image and read the whole level back. They cover formats
 * WebGPU has no storage texture for and some it has, in every stage that can
 * store, and what can change the level between two stores. */
enum { STORE_W = 24, STORE_H = 16, STORE_LAYERS = 3, STORE_TEXELS = STORE_W * STORE_H * STORE_LAYERS };
enum store_stage { STORE_COMPUTE, STORE_FRAGMENT, STORE_VERTEX, STORE_GEOMETRY, STORE_TESS_EVAL, STORE_STAGES };
/* Which of the two sets of tiles a store writes, or only the first texel. */
enum store_tiles { STORE_EVEN, STORE_ODD, STORE_ALL, STORE_FIRST, STORE_NONE };

struct store_format {
   const char *name, *layout;
   GLenum internal;
   float step; /* what the format can lose of 0.25, 0.5 and 0.75 */
};
static const struct store_format store_formats[] = {
   {"RG16F", "rg16f", GL_RG16F, 0},
   {"R11F_G11F_B10F", "r11f_g11f_b10f", GL_R11F_G11F_B10F, 0},
   {"R16F", "r16f", GL_R16F, 0},
   {"RG16", "rg16", GL_RG16, 1e-4f},
   {"R16", "r16", GL_R16, 1e-4f},
   {"RG8", "rg8", GL_RG8, 3e-3f},
   {"R8", "r8", GL_R8, 3e-3f},
   {"RGB10_A2", "rgb10_a2", GL_RGB10_A2, 1e-3f},
   {"RGBA16", "rgba16", GL_RGBA16, 1e-4f},
   {"RGBA8", "rgba8", GL_RGBA8, 3e-3f},
   {"RGBA16F", "rgba16f", GL_RGBA16F, 0},
   {"R32F", "r32f", GL_R32F, 0},
};
static const struct store_format *const STORE_RG16F = &store_formats[0];
static const struct store_format *const STORE_R11F = &store_formats[1];

#define STORE_POINT " gl_Position=vec4(0,0,0,1); gl_PointSize=1.0;"
#define STORE_TRIANGLE "#version 430 core\n" \
   "void main() { gl_Position=vec4(vec2(gl_VertexID%2,gl_VertexID/2)*4.0-1.0,0,1); }"

/* The stages that run once per vertex or primitive store one texel each. */
static const struct {
   const char *name;
   GLenum images, mode;
   const char *header, *texel, *after;
} store_stages[STORE_STAGES] = {
   {"compute", GL_MAX_COMPUTE_IMAGE_UNIFORMS, GL_NONE,
    "layout(local_size_x=8,local_size_y=8) in;", "ivec2(gl_GlobalInvocationID.xy)", ""},
   {"fragment", GL_MAX_FRAGMENT_IMAGE_UNIFORMS, GL_TRIANGLES,
    "out vec4 color;", "ivec2(gl_FragCoord.xy)", " color=vec4(1);"},
   {"vertex", GL_MAX_VERTEX_IMAGE_UNIFORMS, GL_POINTS,
    "", "ivec2(gl_VertexID%24,gl_VertexID/24)", STORE_POINT},
   {"geometry", GL_MAX_GEOMETRY_IMAGE_UNIFORMS, GL_POINTS,
    "layout(points) in; layout(points,max_vertices=1) out;",
    "ivec2(gl_PrimitiveIDIn%24,gl_PrimitiveIDIn/24)", STORE_POINT " EmitVertex();"},
   {"tess-eval", GL_MAX_TESS_EVALUATION_IMAGE_UNIFORMS, GL_PATCHES,
    "layout(triangles,point_mode) in;", "ivec2(gl_PrimitiveID%24,gl_PrimitiveID/24)", STORE_POINT},
};

static GLuint
store_program(enum store_stage stage, const struct store_format *f, const char *image, const char *at)
{
   static const char *black = "#version 430 core\nout vec4 color; void main() { color=vec4(0); }";
   static const char *point = "#version 430 core\nvoid main() {" STORE_POINT " }";
   static const char *control = "#version 430 core\nlayout(vertices=1) out; void main() {"
      " gl_TessLevelOuter=float[4](1,1,1,1); gl_TessLevelInner=float[2](1,1); }";
   char store[1300];
   snprintf(store, sizeof(store), "#version 430 core\n%s\n"
      "layout(%s,binding=0) writeonly uniform %s dst; uniform float value; uniform int tiles, layer;\n"
      "void main() { ivec2 p=%s; if (tiles==2 || (tiles==3 && p==ivec2(0)) || ((p.x/4+p.y/4)&1)==tiles)"
      " imageStore(dst,%s,vec4(value));%s }",
      store_stages[stage].header, f->layout, image, store_stages[stage].texel, at, store_stages[stage].after);
   const char *name = store_stages[stage].name;
   switch (stage) {
   case STORE_COMPUTE:
      return link_stages((GLenum[]){GL_COMPUTE_SHADER}, (const char *[]){store}, 1, name);
   case STORE_FRAGMENT:
      return link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER},
                        (const char *[]){STORE_TRIANGLE, store}, 2, name);
   case STORE_VERTEX:
      return link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER},
                        (const char *[]){store, black}, 2, name);
   case STORE_GEOMETRY:
      return link_stages((GLenum[]){GL_VERTEX_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER},
                        (const char *[]){point, store, black}, 3, name);
   default:
      return link_stages((GLenum[]){GL_VERTEX_SHADER, GL_TESS_CONTROL_SHADER,
                                   GL_TESS_EVALUATION_SHADER, GL_FRAGMENT_SHADER},
                        (const char *[]){point, control, store, black}, 4, name);
   }
}

/* Leaves the pass open, so that stores of several draws can share one. */
static void
store_draw(GLuint prog, enum store_stage stage, float value, enum store_tiles tiles, int w, int h)
{
   p_glUseProgram(prog);
   p_glUniform1f(p_glGetUniformLocation(prog, "value"), value);
   p_glUniform1i(p_glGetUniformLocation(prog, "tiles"), tiles);
   if (stage == STORE_COMPUTE) {
      p_glDispatchCompute((w + 7) / 8, (h + 7) / 8, 1);
      return;
   }
   p_glViewport(0, 0, w, h);
   p_glDrawArrays(store_stages[stage].mode, 0, stage == STORE_FRAGMENT ? 3 : STORE_W * STORE_H);
}

struct store_scene {
   GLuint canvas, t, other, fbo, other_fbo, plain, bits;
   const struct store_format *f;
   int level, w, h;
   bool compute; /* the device has compute shaders */
};

static void
store_put(const struct store_scene *s, GLuint prog, enum store_stage stage, float value, enum store_tiles tiles)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   store_draw(prog, stage, value, tiles, s->w, s->h);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
}

/* The red channel of one layer must be `even` and `odd` in those tiles. */
static void
store_expect(const char *name, GLenum target, const struct store_scene *s, int layer, float even, float odd)
{
   static float red[STORE_TEXELS];
   memset(red, 0x7f, sizeof(red));
   p_glBindTexture(target, s->t);
   p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
   p_glGetTexImage(target, s->level, GL_RED, GL_FLOAT, red);
   int wrong = 0, first = 0;
   for (int i = 0; i < s->w * s->h; ++i) {
      const float want = ((i % s->w / 4 + i / s->w / 4) & 1) ? odd : even;
      if (fabsf(red[layer * s->w * s->h + i] - want) <= s->f->step)
         continue;
      if (!wrong++)
         first = i;
   }
   const GLenum error = p_glGetError();
   CHECK(!wrong && error == GL_NO_ERROR,
         "partial store, %s %s: %d wrong texels, %g at %d,%d where stored tiles are %g and the others %g, error 0x%x",
         name, s->f->name, wrong, red[layer * s->w * s->h + first], first % s->w, first / s->w, even, odd, error);
}

static const float *
store_texels(float value)
{
   static float data[STORE_TEXELS * 4];
   for (unsigned i = 0; i < STORE_TEXELS * 4; ++i)
      data[i] = value;
   return data;
}

static void
store_upload(const struct store_scene *s, GLuint t, float value)
{
   p_glBindTexture(GL_TEXTURE_2D, t);
   p_glTexSubImage2D(GL_TEXTURE_2D, s->level, 0, 0, s->w, s->h, GL_RGBA, GL_FLOAT, store_texels(value));
}

static GLuint
store_sized_texture(const struct store_format *f, int levels, int w, int h)
{
   GLuint t;
   p_glGenTextures(1, &t);
   p_glBindTexture(GL_TEXTURE_2D, t);
   p_glTexStorage2D(GL_TEXTURE_2D, levels, f->internal, w, h);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   return t;
}

static GLuint
store_texture(const struct store_format *f, int levels)
{
   return store_sized_texture(f, levels, STORE_W, STORE_H);
}

/* A first store into the level, and one after a store that wrote all of it. */
static void
store_in_format(struct store_scene *s, enum store_stage stage)
{
   const GLuint prog = store_program(stage, s->f, "image2D", "p");
   for (int again = 0; again < 2; ++again) {
      s->t = store_texture(s->f, 1);
      p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
      if (again)
         store_put(s, prog, stage, 0.5f, STORE_ALL);
      store_upload(s, s->t, 0.25f);
      store_put(s, prog, stage, 0.75f, STORE_EVEN);
      char name[64];
      snprintf(name, sizeof(name), "%s, %s", store_stages[stage].name, again ? "after a full store" : "first store");
      store_expect(name, GL_TEXTURE_2D, s, 0, 0.75f, 0.25f);
      p_glDeleteTextures(1, &s->t);
   }
   p_glDeleteProgram(prog);
}

/* What can change the level between two stores. Each leaves 0.25 in all of it. */
static void
store_attach(const struct store_scene *s, GLuint fbo, GLuint t)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, s->level);
}
static void store_by_nothing(struct store_scene *s) { (void)s; }
static void store_by_upload(struct store_scene *s) { store_upload(s, s->t, 0.25f); }
static void
store_by_buffer_upload(struct store_scene *s)
{
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
   p_glBufferData(GL_PIXEL_UNPACK_BUFFER, STORE_W * STORE_H * 16, store_texels(0.25f), GL_STATIC_DRAW);
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glTexSubImage2D(GL_TEXTURE_2D, s->level, 0, 0, s->w, s->h, GL_RGBA, GL_FLOAT, NULL);
   p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
   p_glDeleteBuffers(1, &buffer);
}
static void
store_by_clear(struct store_scene *s)
{
   store_attach(s, s->fbo, s->t);
   p_glClearColor(0.25f, 0.25f, 0.25f, 0.25f);
   p_glClear(GL_COLOR_BUFFER_BIT);
}
static void
store_by_scissored_clear(struct store_scene *s)
{
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(0, 0, s->w, s->h);
   store_by_clear(s);
   p_glDisable(GL_SCISSOR_TEST);
}
static void
store_by_clear_buffer(struct store_scene *s)
{
   store_attach(s, s->fbo, s->t);
   p_glClearBufferfv(GL_COLOR, 0, store_texels(0.25f));
}
static void
store_by_clear_texture(struct store_scene *s)
{
   p_glClearTexImage(s->t, s->level, GL_RGBA, GL_FLOAT, store_texels(0.25f));
}
static void
store_by_draw(struct store_scene *s)
{
   store_attach(s, s->fbo, s->t);
   p_glViewport(0, 0, s->w, s->h);
   p_glUseProgram(s->plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void
store_by_copy_image(struct store_scene *s)
{
   p_glCopyImageSubData(s->other, GL_TEXTURE_2D, s->level, 0, 0, 0, s->t, GL_TEXTURE_2D, s->level, 0, 0, 0,
                        s->w, s->h, 1);
}
static void
store_by_copy_framebuffer(struct store_scene *s)
{
   store_attach(s, s->other_fbo, s->other);
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glCopyTexSubImage2D(GL_TEXTURE_2D, s->level, 0, 0, 0, 0, s->w, s->h);
}
static void
store_blit(struct store_scene *s, int from, int to)
{
   store_attach(s, s->fbo, s->t);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, s->other_fbo);
   p_glBlitFramebuffer(0, from, s->w, to, 0, 0, s->w, s->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}
static void
store_by_blit(struct store_scene *s)
{
   store_attach(s, s->other_fbo, s->other);
   store_blit(s, 0, s->h);
}
static void
store_by_flipped_blit(struct store_scene *s)
{
   store_attach(s, s->other_fbo, s->other);
   store_blit(s, s->h, 0);
}
static void
store_by_resolve(struct store_scene *s)
{
   GLuint samples;
   p_glGenTextures(1, &samples);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, samples);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, s->f->internal, s->w, s->h, GL_TRUE);
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->other_fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, samples, 0);
   p_glClearBufferfv(GL_COLOR, 0, store_texels(0.25f));
   store_blit(s, 0, s->h);
   p_glDeleteTextures(1, &samples);
}
static void
store_by_mipmap(struct store_scene *s)
{
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, STORE_W, STORE_H, GL_RGBA, GL_FLOAT, store_texels(0.25f));
   p_glGenerateMipmap(GL_TEXTURE_2D);
}
static GLuint
store_view(const struct store_scene *s, GLenum format)
{
   GLuint view;
   p_glGenTextures(1, &view);
   p_glTextureView(view, GL_TEXTURE_2D, s->t, format, s->level, 1, 0, 1);
   return view;
}
static void
store_by_other_format(struct store_scene *s)
{
   p_glBindImageTexture(0, s->t, s->level, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32UI);
   store_put(s, s->bits, STORE_COMPUTE, 0, STORE_ALL);
}
static void
store_by_view(struct store_scene *s)
{
   GLuint view = store_view(s, GL_R32UI);
   p_glBindImageTexture(0, view, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32UI);
   store_put(s, s->bits, STORE_COMPUTE, 0, STORE_ALL);
   p_glDeleteTextures(1, &view);
}
static void
store_by_view_upload(struct store_scene *s)
{
   GLuint view = store_view(s, s->f->internal);
   p_glBindTexture(GL_TEXTURE_2D, view);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s->w, s->h, GL_RGBA, GL_FLOAT, store_texels(0.25f));
   p_glDeleteTextures(1, &view);
}

static const struct {
   const char *name;
   void (*run)(struct store_scene *);
   bool compute;
} store_events[] = {
   {"nothing", store_by_nothing, false},
   {"glGenerateMipmap", store_by_mipmap, false},
   {"glTexSubImage2D", store_by_upload, false},
   {"glTexSubImage2D from a buffer", store_by_buffer_upload, false},
   {"glTexSubImage2D through a view", store_by_view_upload, false},
   {"glClear", store_by_clear, false},
   {"a scissored glClear", store_by_scissored_clear, false},
   {"glClearBufferfv", store_by_clear_buffer, false},
   {"glClearTexImage", store_by_clear_texture, false},
   {"a draw", store_by_draw, false},
   {"glCopyImageSubData", store_by_copy_image, false},
   {"glCopyTexSubImage2D", store_by_copy_framebuffer, false},
   {"glBlitFramebuffer", store_by_blit, false},
   {"a flipped glBlitFramebuffer", store_by_flipped_blit, false},
   {"a multisample resolve", store_by_resolve, false},
   {"a store in another format", store_by_other_format, true},
   {"a store through a view", store_by_view, true},
};

/* Mesa offers compute shaders from 1024 invocations a workgroup, and WebGPU
 * promises only 256. A check that needs one is named and left out there. */
static bool
store_lacks_compute(const struct store_scene *s, const char *check, const char *format)
{
   if (!s->compute)
      note("skipped, no compute shaders on this device: partial store, %s %s", check, format);
   return !s->compute;
}

static void
store_after_event(struct store_scene *s, GLuint prog, enum store_stage stage, unsigned event)
{
   char name[96];
   snprintf(name, sizeof(name), "%s, level %d after %s", store_stages[stage].name, s->level, store_events[event].name);
   if (store_events[event].compute && store_lacks_compute(s, name, s->f->name))
      return;
   s->t = store_texture(s->f, 2);
   s->other = store_texture(s->f, 2);
   store_upload(s, s->other, 0.25f);
   p_glBindImageTexture(0, s->t, s->level, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   store_put(s, prog, stage, 0.5f, STORE_ALL);
   store_events[event].run(s);
   p_glBindImageTexture(0, s->t, s->level, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   store_put(s, prog, stage, 0.75f, STORE_EVEN);
   store_expect(name, GL_TEXTURE_2D, s, 0, 0.75f, store_events[event].run == store_by_nothing ? 0.5f : 0.25f);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteTextures(1, &s->other);
}

static void
store_after_events(struct store_scene *s, enum store_stage stage, const char *quarter)
{
   char source[400];
   snprintf(source, sizeof(source), "#version 430 core\nlayout(local_size_x=8,local_size_y=8) in;\n"
      "layout(r32ui,binding=0) writeonly uniform uimage2D dst;\n"
      "void main() { imageStore(dst,ivec2(gl_GlobalInvocationID.xy),uvec4(%s)); }", quarter);
   s->bits = s->compute
      ? link_stages((GLenum[]){GL_COMPUTE_SHADER}, (const char *[]){source}, 1, "store the bits of 0.25") : 0;
   const GLuint prog = store_program(stage, s->f, "image2D", "p");
   /* The stages that store by index address level 0 only. */
   const int levels = stage > STORE_FRAGMENT ? 1 : 2;
   for (s->level = 0; s->level < levels; ++s->level) {
      s->w = STORE_W >> s->level;
      s->h = STORE_H >> s->level;
      for (unsigned event = 0; event < sizeof(store_events) / sizeof(store_events[0]); ++event)
         if (s->level || store_events[event].run != store_by_mipmap)
            store_after_event(s, prog, stage, event);
   }
   s->level = 0;
   s->w = STORE_W;
   s->h = STORE_H;
   p_glDeleteProgram(prog);
   p_glDeleteProgram(s->bits);
}

/* What changes one texel, or all of them, right after a store into another. */
enum { STORE_ROW = 4 };
static void
store_then_clear_texel(struct store_scene *s)
{
   p_glClearTexSubImage(s->t, 0, 1, 0, 0, 1, 1, 1, GL_RGBA, GL_FLOAT, store_texels(0.5f));
}
static void
store_then_upload_texel(struct store_scene *s)
{
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RGBA, GL_FLOAT, store_texels(0.5f));
}
/* Mesa sends texels that already have the texture's format, RG16F here,
 * straight to it, and others through a texture of their own and a blit. */
static void
store_then_upload_own_texel(struct store_scene *s)
{
   static const GLushort half[2] = {0x3800, 0x3800};
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RG, GL_HALF_FLOAT, half);
}
static void
store_then_copy_texel(struct store_scene *s)
{
   p_glCopyImageSubData(s->other, GL_TEXTURE_2D, 0, 0, 0, 0, s->t, GL_TEXTURE_2D, 0, 1, 0, 0, 1, 1, 1);
}
static void
store_then_clear_all(struct store_scene *s)
{
   p_glClearTexImage(s->t, 0, GL_RGBA, GL_FLOAT, store_texels(0.5f));
}
static const struct {
   const char *name;
   void (*run)(struct store_scene *);
   bool all;
} store_followers[] = {
   {"glClearTexSubImage", store_then_clear_texel, false},
   {"glTexSubImage2D", store_then_upload_texel, false},
   {"glTexSubImage2D in the texture's format", store_then_upload_own_texel, false},
   {"glCopyImageSubData", store_then_copy_texel, false},
   {"glClearTexImage", store_then_clear_all, true},
};

/* A draw fetches texel 2, a store writes texel 0 or nothing, and another
 * command writes texel 1 with no barrier between them. They touch different
 * texels, so none may undo another. */
static void
store_before_follower(struct store_scene *s, enum store_stage stage, GLuint fetch, unsigned follower, bool stores)
{
   const GLuint prog = store_program(stage, s->f, "image2D", "p");
   s->t = store_sized_texture(s->f, 1, s->w, s->h);
   s->other = store_sized_texture(s->f, 1, s->w, s->h);
   store_upload(s, s->other, 0.5f);
   p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   /* Fills the level, and leaves the driver's buffer and header as the next
    * store wants them. */
   store_put(s, prog, stage, 0.25f, STORE_ALL);
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glViewport(0, 0, s->w, s->h);
   p_glUseProgram(fetch);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   store_draw(prog, stage, 0.75f, stores ? STORE_FIRST : STORE_NONE, s->w, s->h);
   store_followers[follower].run(s);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   GLfloat red[STORE_ROW] = {-1, -1, -1, -1};
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, red);
   const bool all = store_followers[follower].all;
   const float rest = all ? 0.5f : 0.25f;
   /* Nothing orders a store and a command that both write texel 0. */
   const bool first = red[0] == (stores ? 0.75f : rest) || (all && red[0] == rest);
   const GLenum error = p_glGetError();
   CHECK(first && red[1] == 0.5f && red[2] == rest && red[3] == rest && error == GL_NO_ERROR,
         "partial store, %s, %s right after %s %s: %g %g %g %g, error 0x%x", store_stages[stage].name,
         store_followers[follower].name, stores ? "a store into another texel" : "a draw that could store", s->f->name,
         red[0], red[1], red[2], red[3], error);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteTextures(1, &s->other);
   p_glDeleteProgram(prog);
}

static void
store_before_followers(struct store_scene *s, enum store_stage stage)
{
   const GLuint fetch = link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){STORE_TRIANGLE,
      "#version 430 core\nuniform sampler2D t; out vec4 color; void main() { color=texelFetch(t,ivec2(2,0),0); }"}, 2,
      "fetch a texel");
   s->w = STORE_ROW;
   s->h = 1;
   for (unsigned follower = 0; follower < sizeof(store_followers) / sizeof(store_followers[0]); ++follower) {
      store_before_follower(s, stage, fetch, follower, true);
      store_before_follower(s, stage, fetch, follower, false);
   }
   s->w = STORE_W;
   s->h = STORE_H;
   p_glDeleteProgram(fetch);
}

/* The two halves of a level, each stored by a pass of its own. */
static void
store_two_halves(struct store_scene *s, enum store_stage stage)
{
   const GLuint prog = store_program(stage, s->f, "image2D", "p");
   s->t = store_texture(s->f, 1);
   store_upload(s, s->t, 0.25f);
   p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   store_put(s, prog, stage, 0.75f, STORE_EVEN);
   store_put(s, prog, stage, 0.5f, STORE_ODD);
   char name[64];
   snprintf(name, sizeof(name), "%s, two halves in a row", store_stages[stage].name);
   store_expect(name, GL_TEXTURE_2D, s, 0, 0.75f, 0.5f);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteProgram(prog);
}

/* One layer, bound alone and with all the others. */
static void
store_layer(struct store_scene *s, enum store_stage stage, GLenum target, bool whole)
{
   const char *image = target == GL_TEXTURE_3D ? "image3D" : "image2DArray";
   const GLuint prog = store_program(stage, s->f, whole ? image : "image2D", whole ? "ivec3(p,layer)" : "p");
   p_glGenTextures(1, &s->t);
   p_glBindTexture(target, s->t);
   p_glTexStorage3D(target, 1, s->f->internal, STORE_W, STORE_H, STORE_LAYERS);
   p_glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexSubImage3D(target, 0, 0, 0, 0, STORE_W, STORE_H, STORE_LAYERS, GL_RGBA, GL_FLOAT, store_texels(0.25f));
   p_glBindImageTexture(0, s->t, 0, whole, 1, GL_WRITE_ONLY, s->f->internal);
   p_glUseProgram(prog);
   p_glUniform1i(p_glGetUniformLocation(prog, "layer"), 1);
   store_put(s, prog, stage, 0.75f, STORE_EVEN);
   for (int layer = 0; layer < STORE_LAYERS; ++layer) {
      char name[96];
      snprintf(name, sizeof(name), "%s, layer %d of a %s bound %s", store_stages[stage].name, layer,
               target == GL_TEXTURE_3D ? "3D texture" : "2D array", whole ? "whole" : "by layer");
      store_expect(name, target, s, layer, layer == 1 ? 0.75f : 0.25f, 0.25f);
   }
   p_glDeleteTextures(1, &s->t);
   p_glDeleteProgram(prog);
}

extern uint64_t wink_test_packed_copies(void);

/* Draws that store and draws that do not, with nothing between them that ends
 * the pass. The level is loaded once and no draw loses its pixels. */
static void
store_in_one_pass(struct store_scene *s, bool plain)
{
   const GLuint prog = store_program(STORE_FRAGMENT, s->f, "image2D", "p");
   const char *name = plain ? "fragment, after a plain draw" : "fragment, two draws in one pass";
   s->t = store_texture(s->f, 1);
   store_upload(s, s->t, 0.25f);
   p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   p_glClearBufferfv(GL_COLOR, 0, store_texels(0));
   if (plain) {
      p_glViewport(0, 0, STORE_W, STORE_H);
      p_glUseProgram(s->plain);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   const uint64_t copies = wink_test_packed_copies();
   store_draw(prog, STORE_FRAGMENT, 0.75f, STORE_EVEN, STORE_W, STORE_H / 2);
   store_draw(prog, STORE_FRAGMENT, 0.5f, STORE_ODD, STORE_W, STORE_H / 2);
   const unsigned copied = (unsigned)(wink_test_packed_copies() - copies);
   CHECK(copied == 1, "partial store, %s %s: copied %u times", name, s->f->name, copied);
   float seen[2] = {-1, -1};
   p_glReadPixels(1, 1, 1, 1, GL_RED, GL_FLOAT, &seen[0]);
   p_glReadPixels(1, STORE_H - 1, 1, 1, GL_RED, GL_FLOAT, &seen[1]);
   const float kept = plain ? 0.25f : 0;
   CHECK(seen[0] == 1 && fabsf(seen[1] - kept) < 3e-3f, "partial store, %s %s: drew %g and left %g, wanted 1 and %g",
         name, s->f->name, seen[0], seen[1], kept);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   static float red[STORE_W * STORE_H];
   p_glBindTexture(GL_TEXTURE_2D, s->t);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, red);
   int wrong = 0;
   for (int i = 0; i < STORE_W * STORE_H; ++i) {
      const float stored = ((i % STORE_W / 4 + i / STORE_W / 4) & 1) ? 0.5f : 0.75f;
      wrong += red[i] != (i < STORE_W * STORE_H / 2 ? stored : 0.25f);
   }
   CHECK(!wrong, "partial store, %s %s: %d wrong texels", name, s->f->name, wrong);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteProgram(prog);
}

/* Counters that all start at 7. */
enum { STORE_COUNT = 7, STORE_POINTS = 4, STORE_LOWER_HALF = STORE_W * STORE_H / 2, STORE_MOST_BUFFERS = 32 };
static GLuint
store_counters(void)
{
   static GLuint sevens[STORE_W * STORE_H];
   for (unsigned i = 0; i < STORE_W * STORE_H; ++i)
      sevens[i] = STORE_COUNT;
   const GLuint t = store_texture(&(struct store_format){.internal = GL_R32UI}, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, STORE_W, STORE_H, GL_RED_INTEGER, GL_UNSIGNED_INT, sevens);
   p_glBindImageTexture(0, t, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
   return t;
}

/* The first texels were counted up and the rest still hold 7. Work the driver
 * may refuse leaves all of them, or none. */
static void
store_expect_counts(const char *name, GLuint t, unsigned counted, GLuint added, bool refusable)
{
   static GLuint seen[STORE_W * STORE_H];
   memset(seen, 0, sizeof(seen));
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   p_glBindTexture(GL_TEXTURE_2D, t);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, seen);
   if (refusable && seen[0] == STORE_COUNT)
      added = 0;
   unsigned wrong = 0;
   for (unsigned i = 0; i < STORE_W * STORE_H; ++i)
      wrong += seen[i] != STORE_COUNT + (i < counted ? added : 0);
   const GLenum error = p_glGetError();
   CHECK(!wrong && error == GL_NO_ERROR, "partial store, %s: %u wrong counters, the first is %u and the last %u, error 0x%x",
         name, wrong, seen[0], seen[STORE_W * STORE_H - 1], error);
}

/* Atomics of two draws that share a pass, and of two dispatches. */
static void
store_atomics(const struct store_scene *s, enum store_stage stage)
{
   if (stage == STORE_COMPUTE && store_lacks_compute(s, "compute, atomics", "R32UI"))
      return;
   char source[400];
   snprintf(source, sizeof(source), "#version 430 core\n%s\nlayout(r32ui,binding=0) uniform uimage2D dst;\n"
      "void main() { imageAtomicAdd(dst,%s,1u);%s }", store_stages[stage].header, store_stages[stage].texel,
      store_stages[stage].after);
   const GLuint prog = stage == STORE_COMPUTE
      ? link_stages((GLenum[]){GL_COMPUTE_SHADER}, (const char *[]){source}, 1, "compute atomics")
      : link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){STORE_TRIANGLE, source}, 2,
                    "fragment atomics");
   GLuint t = store_counters();
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   p_glViewport(0, 0, STORE_W, STORE_H / 2);
   p_glUseProgram(prog);
   for (unsigned i = 0; i < 2; ++i) {
      if (stage == STORE_COMPUTE)
         p_glDispatchCompute(STORE_W / 8, STORE_H / 16, 1);
      else
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   store_expect_counts(stage == STORE_COMPUTE ? "compute, atomics" : "fragment, atomics", t, STORE_LOWER_HALF, 2, false);
   p_glDeleteTextures(1, &t);
   p_glDeleteProgram(prog);
}

/* An image that is read and written through one binding. */
static void
store_read_write(struct store_scene *s, enum store_stage stage)
{
   if (stage == STORE_COMPUTE && store_lacks_compute(s, "compute, read and write", "RG16F"))
      return;
   char source[500];
   snprintf(source, sizeof(source), "#version 430 core\n%s\nlayout(rg16f,binding=0) uniform image2D dst;\n"
      "void main() { ivec2 p=%s; if (((p.x/4+p.y/4)&1)==0) imageStore(dst,p,imageLoad(dst,p)+0.25);%s }",
      store_stages[stage].header, store_stages[stage].texel, store_stages[stage].after);
   const GLuint prog = stage == STORE_COMPUTE
      ? link_stages((GLenum[]){GL_COMPUTE_SHADER}, (const char *[]){source}, 1, "compute read and write")
      : link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){STORE_TRIANGLE, source}, 2,
                    "fragment read and write");
   s->f = STORE_RG16F;
   s->t = store_texture(s->f, 1);
   store_upload(s, s->t, 0.25f);
   p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_READ_WRITE, s->f->internal);
   store_put(s, prog, stage, 0, STORE_EVEN);
   store_put(s, prog, stage, 0, STORE_EVEN);
   store_expect(stage == STORE_COMPUTE ? "compute, read and write" : "fragment, read and write", GL_TEXTURE_2D, s, 0,
                0.75f, 0.25f);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteProgram(prog);
}

/* One draw that stores into two images of different formats. */
static void
store_two_images(struct store_scene *s)
{
   const GLuint prog = link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){STORE_TRIANGLE,
      "#version 430 core\nlayout(rg16f,binding=0) writeonly uniform image2D a;\n"
      "layout(r11f_g11f_b10f,binding=1) writeonly uniform image2D b; out vec4 color;\n"
      "void main() { ivec2 p=ivec2(gl_FragCoord.xy); if (((p.x/4+p.y/4)&1)==0) imageStore(a,p,vec4(0.75));\n"
      " else imageStore(b,p,vec4(0.5)); color=vec4(1); }"}, 2, "two images");
   const struct store_format *const formats[2] = {STORE_RG16F, STORE_R11F};
   GLuint t[2];
   for (unsigned i = 0; i < 2; ++i) {
      t[i] = store_texture(formats[i], 1);
      store_upload(s, t[i], 0.25f);
      p_glBindImageTexture(i, t[i], 0, GL_FALSE, 0, GL_WRITE_ONLY, formats[i]->internal);
   }
   store_put(s, prog, STORE_FRAGMENT, 0, STORE_EVEN);
   for (unsigned i = 0; i < 2; ++i) {
      s->t = t[i];
      s->f = formats[i];
      store_expect("fragment, two images", GL_TEXTURE_2D, s, 0, i ? 0.25f : 0.75f, i ? 0.5f : 0.25f);
   }
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glDeleteTextures(2, t);
   p_glDeleteProgram(prog);
}

/* Draws that store into two images in turn, alone and while samples are
 * counted, which gives every draw a pass of its own. */
static void
store_in_turn(struct store_scene *s, bool counted)
{
   s->f = STORE_RG16F;
   const GLuint prog = store_program(STORE_FRAGMENT, s->f, "image2D", "p");
   GLuint t[2], query;
   for (unsigned i = 0; i < 2; ++i) {
      t[i] = store_texture(s->f, 1);
      store_upload(s, t[i], 0.25f);
   }
   p_glGenQueries(1, &query);
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   if (counted)
      p_glBeginQuery(GL_SAMPLES_PASSED, query);
   for (unsigned draw = 0; draw < 4; ++draw) {
      p_glBindImageTexture(0, t[draw % 2], 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
      store_draw(prog, STORE_FRAGMENT, draw < 2 ? 0.75f : 0.5f, draw < 2 ? STORE_EVEN : STORE_ODD, STORE_W, STORE_H);
   }
   if (counted)
      p_glEndQuery(GL_SAMPLES_PASSED);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   for (unsigned i = 0; i < 2; ++i) {
      s->t = t[i];
      store_expect(counted ? "fragment, two images in turn with a query" : "fragment, two images in turn",
                   GL_TEXTURE_2D, s, 0, 0.75f, 0.5f);
   }
   p_glDeleteQueries(1, &query);
   p_glDeleteTextures(2, t);
   p_glDeleteProgram(prog);
}

/* An image barrier ends the pass and leaves the batch open. The next store
 * still loads what the first one left. */
static void
store_after_image_barrier(struct store_scene *s, enum store_stage stage)
{
   if (stage == STORE_COMPUTE && store_lacks_compute(s, "compute, after an image barrier", "RG16F"))
      return;
   s->f = STORE_RG16F;
   const GLuint first = store_program(STORE_FRAGMENT, s->f, "image2D", "p");
   const GLuint second = store_program(stage, s->f, "image2D", "p");
   s->t = store_texture(s->f, 1);
   store_upload(s, s->t, 0.25f);
   p_glBindImageTexture(0, s->t, 0, GL_FALSE, 0, GL_WRITE_ONLY, s->f->internal);
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   store_draw(first, STORE_FRAGMENT, 0.75f, STORE_EVEN, STORE_W, STORE_H);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   store_draw(second, stage, 0.5f, STORE_ODD, STORE_W, STORE_H);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   char name[64];
   snprintf(name, sizeof(name), "%s, after an image barrier", store_stages[stage].name);
   store_expect(name, GL_TEXTURE_2D, s, 0, 0.75f, 0.5f);
   p_glDeleteTextures(1, &s->t);
   p_glDeleteProgram(second);
   p_glDeleteProgram(first);
}

/* A vertex shader's stores run as a dispatch, which the driver refuses when
 * WebGPU can't express its bindings: feedback targets in one aligned range of
 * a buffer, or more buffers than a stage takes. The level keeps its texels. */
static void
store_refused_capture(const struct store_scene *s, bool overlap)
{
   /* Eight inputs, because more are merged into one buffer. With the two
    * targets, the image and the driver's own two that makes 13 buffers, and
    * four blocks of the shader make 17, one past what the largest device
    * takes. More blocks would be refused before the capture. */
   const GLint inputs = overlap ? 1 : 8;
   GLint blocks = 0;
   if (!overlap)
      p_glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &blocks);
   if (blocks > 4)
      blocks = 4;
   char declared[100] = "", written[100] = "";
   if (blocks) {
      snprintf(declared, sizeof(declared), "layout(std430,binding=0) buffer Block { uint at[]; } blocks[%d];\n", blocks);
      snprintf(written, sizeof(written), " for (int i=0;i<%d;++i) blocks[i].at[gl_VertexID]=1u;\n", blocks);
   }
   char vertex[1000];
   snprintf(vertex, sizeof(vertex), "#version 440 core\nlayout(location=0) in float part[%d];\n"
      "layout(r32ui,binding=0) uniform uimage2D dst;\n%s"
      "layout(xfb_buffer=0,xfb_offset=0,xfb_stride=4) out float a; layout(xfb_buffer=1,xfb_offset=0,xfb_stride=4) out float b;\n"
      "void main() { float sum=0.0; for (int i=0;i<%d;++i) sum+=part[i]; imageAtomicAdd(dst,ivec2(gl_VertexID,0),uint(sum));\n%s"
      " a=sum; b=2.0;" STORE_POINT " }", inputs, declared, inputs, written);
   const GLuint prog = link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){vertex,
      "#version 430 core\nout vec4 color; void main() { color=vec4(0); }"}, 2, "refused capture");
   GLfloat parts[STORE_POINTS];
   for (unsigned i = 0; i < STORE_POINTS; ++i)
      parts[i] = 1.0f / inputs;
   GLuint buffers[STORE_MOST_BUFFERS], captured;
   p_glGenBuffers(inputs + blocks, buffers);
   for (int i = 0; i < inputs; ++i) {
      p_glBindBuffer(GL_ARRAY_BUFFER, buffers[i]);
      p_glBufferData(GL_ARRAY_BUFFER, sizeof(parts), parts, GL_STATIC_DRAW);
      p_glVertexAttribPointer(i, 1, GL_FLOAT, GL_FALSE, 0, NULL);
      p_glEnableVertexAttribArray(i);
   }
   for (int i = 0; i < blocks; ++i) {
      p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[inputs + i]);
      p_glBufferData(GL_SHADER_STORAGE_BUFFER, 1024, NULL, GL_DYNAMIC_COPY);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffers[inputs + i]);
   }
   p_glGenBuffers(1, &captured);
   p_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, captured);
   p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_DYNAMIC_COPY);
   for (unsigned i = 0; i < 2; ++i)
      p_glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, i, captured, i * (overlap ? 64 : 512), 64);
   GLuint t = store_counters();
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   p_glViewport(0, 0, STORE_W, STORE_H);
   p_glUseProgram(prog);
   p_glBeginTransformFeedback(GL_POINTS);
   p_glDrawArrays(GL_POINTS, 0, STORE_POINTS);
   p_glEndTransformFeedback();
   store_expect_counts(overlap ? "vertex, feedback targets in one range" : "vertex, more buffers than a stage takes", t,
                       STORE_POINTS, 1, true);
   for (unsigned i = 0; i < 2; ++i)
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, i, 0);
   for (int i = 0; i < inputs; ++i)
      p_glDisableVertexAttribArray(i);
   for (int i = 0; i < blocks; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   p_glDeleteTextures(1, &t);
   p_glDeleteBuffers(1, &captured);
   p_glDeleteBuffers(inputs + blocks, buffers);
   p_glDeleteProgram(prog);
}

/* The same for a dispatch: two blocks over one buffer, or too many blocks. */
static void
store_refused_dispatch(const struct store_scene *s, bool overlap)
{
   const char *name = overlap ? "compute, two blocks over one buffer" : "compute, more buffers than a stage takes";
   if (store_lacks_compute(s, name, "R32UI"))
      return;
   GLint blocks = 2;
   if (!overlap)
      p_glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &blocks);
   if (blocks > STORE_MOST_BUFFERS)
      blocks = STORE_MOST_BUFFERS;
   char source[500];
   snprintf(source, sizeof(source), "#version 430 core\nlayout(local_size_x=%d) in;\n"
      "layout(r32ui,binding=0) uniform uimage2D dst; layout(std430,binding=0) buffer Block { uint at[]; } blocks[%d];\n"
      "void main() { uint i=gl_LocalInvocationIndex; for (int b=0;b<%d;++b) blocks[b].at[uint(b)*4u+i]=1u;\n"
      " imageAtomicAdd(dst,ivec2(i,0),1u); }", STORE_POINTS, blocks, blocks);
   const GLuint prog = link_stages((GLenum[]){GL_COMPUTE_SHADER}, (const char *[]){source}, 1, "refused dispatch");
   GLuint buffers[STORE_MOST_BUFFERS];
   p_glGenBuffers(blocks, buffers);
   for (int i = 0; i < blocks; ++i) {
      p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
      p_glBufferData(GL_SHADER_STORAGE_BUFFER, 1024, NULL, GL_DYNAMIC_COPY);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffers[overlap ? 0 : i]);
   }
   GLuint t = store_counters();
   p_glUseProgram(prog);
   p_glDispatchCompute(1, 1, 1);
   /* A pass that has nothing to do with the image. What a refused dispatch
    * left queued would be copied when it ends. */
   p_glBindFramebuffer(GL_FRAMEBUFFER, s->canvas);
   p_glViewport(0, 0, STORE_W, STORE_H);
   p_glUseProgram(s->plain);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   store_expect_counts(name, t, STORE_POINTS, 1, true);
   for (int i = 0; i < blocks; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   p_glDeleteTextures(1, &t);
   p_glDeleteBuffers(blocks, buffers);
   p_glDeleteProgram(prog);
}

static void
store_from_stage(struct store_scene *s, enum store_stage stage)
{
   if (stage == STORE_COMPUTE && store_lacks_compute(s, "every check of the compute stage", "in every format"))
      return;
   GLint images = 0;
   p_glGetIntegerv(store_stages[stage].images, &images);
   if (!images)
      return;
   for (unsigned i = 0; i < sizeof(store_formats) / sizeof(store_formats[0]); ++i) {
      s->f = &store_formats[i];
      store_in_format(s, stage);
   }
   s->f = STORE_RG16F;
   store_after_events(s, stage, "packHalf2x16(vec2(0.25))");
   store_two_halves(s, stage);
   store_before_followers(s, stage);
   store_layer(s, stage, GL_TEXTURE_2D_ARRAY, false);
   store_layer(s, stage, GL_TEXTURE_2D_ARRAY, true);
   if (stage > STORE_FRAGMENT)
      return;
   s->f = STORE_R11F;
   store_after_events(s, stage, "0x340u|0x340u<<11|0x1a0u<<22");
   store_layer(s, stage, GL_TEXTURE_3D, false);
   store_layer(s, stage, GL_TEXTURE_3D, true);
}

static void
partial_stores(void)
{
   GLint major = 0, minor = 0;
   p_glGetIntegerv(GL_MAJOR_VERSION, &major);
   p_glGetIntegerv(GL_MINOR_VERSION, &minor);
   if (10 * major + minor < 44) {
      note("skipped, needs OpenGL 4.4 and this is %d.%d: every partial store check", major, minor);
      return;
   }
   struct store_scene s = {.w = STORE_W, .h = STORE_H};
   GLint extensions = 0;
   p_glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
   for (GLint i = 0; i < extensions; ++i)
      s.compute |= !strcmp((const char *)p_glGetStringi(GL_EXTENSIONS, i), "GL_ARB_compute_shader");
   GLuint vao, color;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glPatchParameteri(GL_PATCH_VERTICES, 1);
   p_glActiveTexture(GL_TEXTURE0);
   p_glGenFramebuffers(1, &s.canvas);
   p_glGenFramebuffers(1, &s.fbo);
   p_glGenFramebuffers(1, &s.other_fbo);
   color = store_texture(&(struct store_format){.internal = GL_RGBA8}, 1);
   store_attach(&s, s.canvas, color);
   s.plain = link_stages((GLenum[]){GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}, (const char *[]){STORE_TRIANGLE,
      "#version 430 core\nout vec4 color; void main() { color=vec4(0.25); }"}, 2, "plain draw");
   for (enum store_stage stage = 0; stage < STORE_STAGES; ++stage)
      store_from_stage(&s, stage);
   s.f = STORE_RG16F;
   store_in_one_pass(&s, false);
   store_in_one_pass(&s, true);
   store_two_images(&s);
   for (enum store_stage stage = 0; stage < STORE_STAGES; ++stage)
      store_after_image_barrier(&s, stage);
   for (int variant = 0; variant < 2; ++variant) {
      store_atomics(&s, variant ? STORE_FRAGMENT : STORE_COMPUTE);
      store_read_write(&s, variant ? STORE_FRAGMENT : STORE_COMPUTE);
      store_in_turn(&s, variant);
      store_refused_capture(&s, variant);
      store_refused_dispatch(&s, variant);
   }
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &s.canvas);
   p_glDeleteFramebuffers(1, &s.fbo);
   p_glDeleteFramebuffers(1, &s.other_fbo);
   p_glDeleteTextures(1, &color);
   p_glDeleteProgram(s.plain);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "partial stores: GL error 0x%x", error);
}

static void
partial_store_context(const char *label, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: partial store context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   wink_make_current(ctx, surface, surface);
   partial_stores();
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

/* What writes a texel between two draws in scratch_target_writes. */
enum scratch_writer {
   WRITER_NONE,
   WRITER_DISPATCH,
   WRITER_UPLOAD,
   WRITER_DRAW,       /* through a framebuffer of the texture's own format */
   WRITER_COPY_AFTER, /* a dispatch, and then a batch that draws nothing */
   WRITER_COUNT,
};

enum { SCRATCH_TEXELS = 4, SCRATCH_LAYERS = 3 };

struct scratch_programs {
   GLuint view_draw, own_draw, store;
};

static void
scratch_draw(GLuint program, float value, int texel)
{
   p_glUseProgram(program);
   p_glUniform1f(p_glGetUniformLocation(program, "value"), value);
   p_glScissor(texel, 0, 1, 1);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void
scratch_store(GLuint program, GLuint texture, float value, int texel, int layer)
{
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
   p_glUseProgram(program);
   p_glUniform1f(p_glGetUniformLocation(program, "value"), value);
   p_glUniform1i(p_glGetUniformLocation(program, "texel"), texel);
   p_glBindImageTexture(0, texture, 0, GL_FALSE, layer, GL_WRITE_ONLY, GL_R32F);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
}

static void
scratch_write(enum scratch_writer writer, const struct scratch_programs *programs,
              GLuint texture, const GLuint fbos[2], const GLuint buffers[2])
{
   const float value = 20.0f;
   switch (writer) {
   case WRITER_DISPATCH:
   case WRITER_COPY_AFTER:
      scratch_store(programs->store, texture, value, 1, 0);
      break;
   case WRITER_UPLOAD:
      p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 1, 0, 0, 1, 1, 1, GL_RED, GL_FLOAT, &value);
      break;
   case WRITER_DRAW:
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
      scratch_draw(programs->own_draw, value, 1);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
      break;
   default:
      break;
   }
   if (writer != WRITER_COPY_AFTER)
      return;
   p_glBindBuffer(GL_COPY_READ_BUFFER, buffers[0]);
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[1]);
   p_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, 16);
   p_glFlush();
}

/* A target whose view names another format class is drawn through a second
 * texture. Whatever else writes the texture between two draws has to survive
 * the second one, and so has every layer that a pass drew. */
static void
scratch_target_writes(void)
{
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *uint_fs = "#version 430 core\n"
      "uniform float value;\n"
      "layout(location=0) out uvec4 first; layout(location=1) out uvec4 second;\n"
      "void main() { first=uvec4(floatBitsToUint(value));"
      "second=uvec4(floatBitsToUint(value+1.0)); }\n";
   const char *norm_fs = "#version 430 core\n"
      "uniform float value;\n"
      "layout(location=0) out vec4 first; layout(location=1) out vec4 second;\n"
      "void main() { first=vec4(unpackUnorm2x16(floatBitsToUint(value)),0,1);"
      "second=vec4(unpackUnorm2x16(floatBitsToUint(value+1.0)),0,1); }\n";
   const char *own_fs = "#version 430 core\n"
      "uniform float value; out vec4 color; void main() { color=vec4(value); }\n";
   const char *store_cs = "#version 430 core\n"
      "layout(local_size_x=1) in; uniform float value; uniform int texel;\n"
      "layout(r32f,binding=0) writeonly uniform image2D image;\n"
      "void main() { imageStore(image,ivec2(texel,0),vec4(value)); }\n";
   static const char *const writers[WRITER_COUNT] = {
      "nothing", "a dispatch", "an upload", "a draw", "a dispatch and a copy",
   };
   static const struct {
      const char *name;
      GLenum format;
   } views[] = {{"r32ui", GL_R32UI}, {"rg16", GL_RG16}};
   static const float start[SCRATCH_LAYERS][SCRATCH_TEXELS] = {
      {1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12},
   };
   GLuint vao, fbos[2], buffers[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(2, fbos);
   p_glGenBuffers(2, buffers);
   for (int i = 0; i < 2; ++i) {
      p_glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[i]);
      p_glBufferData(GL_COPY_WRITE_BUFFER, 16, NULL, GL_DYNAMIC_DRAW);
   }
   struct scratch_programs programs = {
      .own_draw = link_program(vs, own_fs, "scratch target: own format"),
      .store = view_compute_program(store_cs),
   };
   p_glViewport(0, 0, SCRATCH_TEXELS, 1);
   p_glEnable(GL_SCISSOR_TEST);
   for (unsigned c = 0; c < sizeof(views) / sizeof(views[0]); ++c) {
      programs.view_draw = link_program(vs, views[c].format == GL_R32UI ? uint_fs : norm_fs,
                                        "scratch target: view");
      for (enum scratch_writer writer = WRITER_NONE; writer < WRITER_COUNT; ++writer) {
         GLuint textures[2];
         p_glGenTextures(2, textures);
         p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
         p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, SCRATCH_TEXELS, 1, SCRATCH_LAYERS);
         p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, SCRATCH_TEXELS, 1, SCRATCH_LAYERS,
                           GL_RED, GL_FLOAT, start);
         p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], views[c].format,
                         0, 1, 0, SCRATCH_LAYERS);
         p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
         p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, textures[0], 0, 0);
         p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
         p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, textures[1], 0, 0);
         p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, textures[1], 0, 1);
         p_glDrawBuffers(2, (const GLenum[2]){GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1});
         CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
               "scratch target: %s incomplete", views[c].name);
         p_glFinish();
         scratch_draw(programs.view_draw, 30.0f, 0);
         scratch_write(writer, &programs, textures[0], fbos, buffers);
         const bool drawn_after = writer != WRITER_COPY_AFTER;
         if (drawn_after)
            scratch_draw(programs.view_draw, 40.0f, 2);
         p_glFlush();
         if (writer == WRITER_NONE)
            scratch_draw(programs.view_draw, 50.0f, 3);
         float want[SCRATCH_LAYERS][SCRATCH_TEXELS];
         memcpy(want, start, sizeof(want));
         for (int layer = 0; layer < 2; ++layer) {
            want[layer][0] = 30.0f + layer;
            if (drawn_after)
               want[layer][2] = 40.0f + layer;
            if (writer == WRITER_NONE)
               want[layer][3] = 50.0f + layer;
         }
         if (writer != WRITER_NONE)
            want[0][1] = 20.0f;
         float got[SCRATCH_LAYERS][SCRATCH_TEXELS] = {{0}};
         p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED, GL_FLOAT, got);
         for (int layer = 0; layer < SCRATCH_LAYERS; ++layer)
            CHECK(!memcmp(got[layer], want[layer], sizeof(want[layer])),
                  "scratch target: %s, %s between: layer %d reads %g,%g,%g,%g, wanted %g,%g,%g,%g",
                  views[c].name, writers[writer], layer,
                  got[layer][0], got[layer][1], got[layer][2], got[layer][3],
                  want[layer][0], want[layer][1], want[layer][2], want[layer][3]);
         p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
         p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
         p_glDeleteTextures(2, textures);
      }
      p_glDeleteProgram(programs.view_draw);
   }
   p_glViewport(0, 0, W, H);
   p_glDisable(GL_SCISSOR_TEST);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "scratch target: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteProgram(programs.own_draw);
   p_glDeleteProgram(programs.store);
   p_glDeleteBuffers(2, buffers);
   p_glDeleteFramebuffers(2, fbos);
   p_glDeleteVertexArrays(1, &vao);
}

/* Copies into such a target and past it, while it is bound and nothing draws:
 * neither may bring back what was drawn to it before. */
static void
scratch_target_copies(void)
{
   enum { SOURCE, TARGET, BYSTANDER, VIEW, COUNT };
   static const char *const names[COUNT] = {"source", "target", "bystander"};
   const float one = 1.0f, zero = 0.0f;
   GLuint vao, fbo, textures[COUNT];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(COUNT, textures);
   for (int i = SOURCE; i < VIEW; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, 1, 1);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED, GL_FLOAT, i == SOURCE ? &one : &zero);
   }
   p_glTextureView(textures[VIEW], GL_TEXTURE_2D, textures[TARGET], GL_RG16, 0, 1, 0, 1);
   const GLuint program = link_program(
      "#version 150 core\nvoid main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n",
      "#version 150 core\nout vec4 color; void main() { color=vec4(0); }\n", "scratch target copies");
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[VIEW], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "scratch target copies: incomplete");
   p_glViewport(0, 0, 1, 1);
   p_glUseProgram(program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glFinish();
   for (int i = TARGET; i <= BYSTANDER; ++i)
      p_glCopyImageSubData(textures[SOURCE], GL_TEXTURE_2D, 0, 0, 0, 0, textures[i],
                           GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
   p_glFinish();
   for (int i = TARGET; i <= BYSTANDER; ++i) {
      float got = -1.0f;
      p_glBindTexture(GL_TEXTURE_2D, textures[i]);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, &got);
      CHECK(got == one, "scratch target copies: the %s holds %g, wanted 1", names[i], got);
   }
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "scratch target copies: context failed");
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(COUNT, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A geometry shader that sends one triangle to each layer of such a target. */
static void
scratch_target_layers(void)
{
   const char *vs = "#version 430 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *gs = "#version 430 core\n"
      "layout(triangles) in; layout(triangle_strip,max_vertices=9) out;\n"
      "flat out uint bits;\n"
      "void main() { for (int l=0; l<3; ++l) { for (int v=0; v<3; ++v) {\n"
      "gl_Layer=l; bits=floatBitsToUint(float(l+1)*100.0);\n"
      "gl_Position=gl_in[v].gl_Position; EmitVertex(); } EndPrimitive(); } }\n";
   const char *fs = "#version 430 core\n"
      "flat in uint bits; out uvec4 color; void main() { color=uvec4(bits); }\n";
   GLuint vao, fbo, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, SCRATCH_TEXELS, 1, SCRATCH_LAYERS);
   p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], GL_R32UI, 0, 1, 0, SCRATCH_LAYERS);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "scratch target layers: incomplete");
   const GLuint prog = link_gs_program(vs, gs, fs, "scratch target layers");
   p_glUseProgram(prog);
   p_glViewport(0, 0, SCRATCH_TEXELS, 1);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   float got[SCRATCH_LAYERS][SCRATCH_TEXELS] = {{0}};
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED, GL_FLOAT, got);
   for (int layer = 0; layer < SCRATCH_LAYERS; ++layer)
      CHECK(got[layer][1] == 100.0f * (layer + 1), "scratch target layers: layer %d reads %g, wanted %g",
            layer, got[layer][1], 100.0f * (layer + 1));
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "scratch target layers: context failed");
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteProgram(prog);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
   p_glDeleteVertexArrays(1, &vao);
}

/* A value for a clear of an R32F target through an integer view that no clear
 * of the texture itself can leave: as a float it is a denormal. */
#define SCRATCH_ONLY_BITS 7u
#define SCRATCH_ONLY_FLOAT 0x7p-149f

/* Every texel of the bound framebuffer's R32UI or RG16 target. */
static void
scratch_clear_to(GLenum format, GLuint bits)
{
   if (format == GL_R32UI)
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){bits});
   else
      p_glClearBufferfv(GL_COLOR, 0, (const GLfloat[4]){(bits & 0xffff) / 65535.0f, (bits >> 16) / 65535.0f});
}

/* Two mips of a texture take turns in its one scratch texture: under draws, and
 * under a draw and a clear. With `other`, that context draws the first mip and
 * does not submit it until the second is done. */
static void
scratch_target_mips(wink_context *original, wink_context *other, wink_surface *surface, bool clear)
{
   static const float start[2][SCRATCH_TEXELS] = {{1, 2, 3, 4}, {5, 6}};
   const char *label = clear ? "with a clear" : "of one context";
   if (other)
      label = "of two contexts";
   wink_context *const drawers[2] = {other ? other : original, original};
   GLuint textures[2], vaos[2], fbos[2];
   const GLuint prog = link_program(
      "#version 150 core\nvoid main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n",
      "#version 430 core\nuniform float value; out uvec4 color;\n"
      "void main() { color=uvec4(floatBitsToUint(value)); }\n", "scratch target mips");
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 2, GL_R32F, SCRATCH_TEXELS, 2);
   for (int level = 0; level < 2; ++level)
      p_glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, SCRATCH_TEXELS >> level, 1, GL_RED, GL_FLOAT, start[level]);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_R32UI, 0, 2, 0, 1);
   p_glFinish();
   for (int level = 0; level < 2; ++level) {
      wink_make_current(drawers[level], surface, surface);
      p_glGenVertexArrays(1, &vaos[level]);
      p_glGenFramebuffers(1, &fbos[level]);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[level]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], level);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "scratch target mips %s: incomplete", label);
   }
   for (int turn = 0; turn < 4; ++turn) {
      const int level = turn % 2;
      wink_make_current(drawers[level], surface, surface);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[level]);
      p_glBindVertexArray(vaos[level]);
      p_glViewport(0, 0, SCRATCH_TEXELS >> level, 1);
      p_glEnable(GL_SCISSOR_TEST);
      if (clear && level) {
         p_glDisable(GL_SCISSOR_TEST);
         scratch_clear_to(GL_R32UI, SCRATCH_ONLY_BITS);
         continue;
      }
      scratch_draw(prog, 30.0f + turn, turn / 2);
   }
   if (other) {
      wink_make_current(other, surface, surface);
      p_glFinish();
      wink_make_current(original, surface, surface);
   }
   const float want[2][SCRATCH_TEXELS] = {
      {30, 32, 3, 4}, {clear ? SCRATCH_ONLY_FLOAT : 31, clear ? SCRATCH_ONLY_FLOAT : 33},
   };
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   for (int level = 0; level < 2; ++level) {
      float got[2 * SCRATCH_TEXELS] = {0};
      p_glGetTexImage(GL_TEXTURE_2D, level, GL_RED, GL_FLOAT, got);
      CHECK(!memcmp(got, want[level], (SCRATCH_TEXELS >> level) * sizeof(got[0])),
            "scratch target mips %s: level %d reads %g,%g,%g,%g, wanted %g,%g,%g,%g", label, level,
            got[0], got[1], got[2], got[3], want[level][0], want[level][1], want[level][2], want[level][3]);
   }
   for (int level = 0; level < 2; ++level) {
      wink_make_current(drawers[level], surface, surface);
      p_glDisable(GL_SCISSOR_TEST);
      p_glViewport(0, 0, W, H);
      p_glUseProgram(0);
      p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
      p_glBindVertexArray(0);
      p_glDeleteFramebuffers(1, &fbos[level]);
      p_glDeleteVertexArrays(1, &vaos[level]);
      CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "scratch target mips %s: context failed", label);
   }
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(2, textures);
   p_glDeleteProgram(prog);
}

/* Two targets of 4x4 texels that have nothing to do with a scratch. One is drawn
 * right before the case, the other right after, so that all go in one batch.
 * With `first` the case starts its batch instead. */
struct bystanders {
   GLuint program, textures[2], fbos[2];
};

static void
bystander_draw(const struct bystanders *others, int which)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, others->fbos[which]);
   p_glViewport(0, 0, 4, 4);
   p_glUseProgram(others->program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
}

static const char scratch_quad_vs[] = "#version 150 core\n"
   "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0,1); }\n";

static void
bystanders_begin(struct bystanders *others, bool first)
{
   others->program = link_program(scratch_quad_vs,
      "#version 150 core\nout vec4 color; void main() { color=vec4(0,1,0,1); }\n", "scratch bystanders");
   p_glGenTextures(2, others->textures);
   p_glGenFramebuffers(2, others->fbos);
   for (int i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, others->textures[i]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
      p_glBindFramebuffer(GL_FRAMEBUFFER, others->fbos[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, others->textures[i], 0);
      p_glClearColor(0, 0, 0, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
   }
   p_glFinish();
   bystander_draw(others, 0);
   if (first)
      p_glFinish();
}

static void
bystanders_end(struct bystanders *others, const char *name)
{
   bystander_draw(others, 1);
   p_glFinish();
   for (int i = 0; i < 2; ++i) {
      GLubyte got[4] = {0};
      p_glBindFramebuffer(GL_FRAMEBUFFER, others->fbos[i]);
      p_glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
      CHECK(got[1] == 255, "%s: the draw %s it is lost", name, i ? "after" : "before");
   }
   p_glUseProgram(0);
   p_glDeleteProgram(others->program);
   p_glDeleteFramebuffers(2, others->fbos);
   p_glDeleteTextures(2, others->textures);
}

/* Two layers of one texture as two targets of different formats: each needs a
 * scratch of its own, for as long as the pass that draws them. `image` has the
 * draw read a packed image, which submits a batch while the draw is set up. */
static void
scratch_target_formats(GLenum second, bool image, bool clear, bool first)
{
   static const float start[2] = {5, 6};
   const float white[3] = {1, 1, 1};
   const bool norm = second == GL_RG16;
   char name[96], fs[800];
   const char *how = image ? "drawn with an image" : "drawn";
   snprintf(name, sizeof(name), "scratch targets r32ui and %s, %s%s", norm ? "rg16" : "r32f",
            clear ? "cleared" : how, first ? " first" : "");
   snprintf(fs, sizeof(fs), "#version 430 core\n%s"
            "layout(location=0) out uvec4 first; layout(location=1) out vec4 second;\n"
            "void main() { float v=value(); first=uvec4(floatBitsToUint(v)); second=%s; }\n",
            image ? "layout(r11f_g11f_b10f,binding=0) readonly uniform image2D packed_image;\n"
                    "float value() { return imageLoad(packed_image,ivec2(0)).r; }\n"
                  : "float value() { return 1.0; }\n",
            norm ? "vec4(unpackUnorm2x16(floatBitsToUint(v)),0,1)" : "vec4(v)");
   GLuint vao, fbo, read, textures[3];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &read);
   p_glBindTexture(GL_TEXTURE_2D, read);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R11F_G11F_B10F, 1, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGB, GL_FLOAT, white);
   p_glGenTextures(3, textures);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, 1, 1, 2);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 1, 1, 2, GL_RED, GL_FLOAT, start);
   p_glTextureView(textures[1], GL_TEXTURE_2D_ARRAY, textures[0], GL_R32UI, 0, 1, 0, 2);
   p_glTextureView(textures[2], GL_TEXTURE_2D_ARRAY, textures[0], second, 0, 1, 0, 2);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   for (int i = 0; i < 2; ++i)
      p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, textures[1 + i], 0, i);
   p_glDrawBuffers(2, (const GLenum[2]){GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1});
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", name);
   const GLuint program = link_program(scratch_quad_vs, fs, name);
   struct bystanders others;
   bystanders_begin(&others, first);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, 1, 1);
   p_glUseProgram(program);
   p_glBindImageTexture(0, read, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R11F_G11F_B10F);
   const float want[2] = {clear ? SCRATCH_ONLY_FLOAT : 1, clear && norm ? SCRATCH_ONLY_FLOAT : 1};
   if (clear) {
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){SCRATCH_ONLY_BITS});
      p_glClearBufferfv(GL_COLOR, 1, (const GLfloat[4]){norm ? SCRATCH_ONLY_BITS / 65535.0f : 1});
   } else {
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   bystanders_end(&others, name);
   float got[2] = {0};
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED, GL_FLOAT, got);
   CHECK(got[0] == want[0] && got[1] == want[1], "%s: the layers hold %g and %g, wanted %g and %g", name,
         got[0], got[1], want[0], want[1]);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &read);
   p_glDeleteTextures(3, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* One texture in more formats at once than it keeps scratches for. */
static void
scratch_target_many(void)
{
   static const struct {
      GLenum format;
      const char *type, *one;
   } views[] = {
      {GL_R32UI, "uvec4", "uvec4(0x3f800000u)"}, {GL_R32I, "ivec4", "ivec4(0x3f800000)"},
      {GL_RG16UI, "uvec4", "uvec4(0,0x3f80,0,0)"}, {GL_RG16I, "ivec4", "ivec4(0,0x3f80,0,0)"},
      {GL_RG16F, "vec4", "vec4(unpackHalf2x16(0x3f800000u),0,1)"},
      {GL_RG16, "vec4", "vec4(unpackUnorm2x16(0x3f800000u),0,1)"},
   };
   enum { VIEWS = sizeof(views) / sizeof(views[0]) };
   GLuint vao, fbo, parent, textures[VIEWS];
   GLenum attachments[VIEWS];
   char fs[1200] = "#version 430 core\n", writes[600] = "";
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(1, &parent);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, parent);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32F, 1, 1, VIEWS);
   p_glGenTextures(VIEWS, textures);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   for (int i = 0; i < VIEWS; ++i) {
      attachments[i] = GL_COLOR_ATTACHMENT0 + i;
      p_glTextureView(textures[i], GL_TEXTURE_2D_ARRAY, parent, views[i].format, 0, 1, 0, VIEWS);
      p_glFramebufferTextureLayer(GL_FRAMEBUFFER, attachments[i], textures[i], 0, i);
      snprintf(fs + strlen(fs), sizeof(fs) - strlen(fs), "layout(location=%d) out %s c%d;\n", i, views[i].type, i);
      snprintf(writes + strlen(writes), sizeof(writes) - strlen(writes), "c%d=%s;", i, views[i].one);
   }
   snprintf(fs + strlen(fs), sizeof(fs) - strlen(fs), "void main() { %s }\n", writes);
   p_glDrawBuffers(VIEWS, attachments);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "many scratch formats: incomplete");
   const GLuint program = link_program(scratch_quad_vs, fs, "many scratch formats");
   struct bystanders others;
   bystanders_begin(&others, true);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, 1, 1);
   p_glUseProgram(program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   bystanders_end(&others, "many scratch formats");
   float got[VIEWS] = {0};
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, parent);
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED, GL_FLOAT, got);
   for (int i = 0; i < VIEWS; ++i)
      CHECK(got[i] == 1, "many scratch formats: layer %d holds %g, wanted 1", i, got[i]);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "many scratch formats: context failed");
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(VIEWS, textures);
   p_glDeleteTextures(1, &parent);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* No scratch can stand in for a multisampled target. Drawing to one may do
 * nothing, but must not take other draws with it. Clearing it to zero needs none. */
static void
scratch_target_multisampled(bool clear)
{
   const char *name = clear ? "multisampled view cleared" : "multisampled view drawn";
   enum { TARGET, VIEW, RESOLVED, COUNT };
   GLuint vao, fbos[COUNT], textures[COUNT];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(COUNT, textures);
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, textures[TARGET]);
   p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 4, 4, GL_TRUE);
   p_glTextureView(textures[VIEW], GL_TEXTURE_2D_MULTISAMPLE, textures[TARGET], GL_RG16F, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[RESOLVED]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
   p_glGenFramebuffers(COUNT, fbos);
   for (int i = 0; i < COUNT; ++i) {
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               i == RESOLVED ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE, textures[i], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", name);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[TARGET]);
   p_glClearBufferfv(GL_COLOR, 0, (const GLfloat[4]){1, 1, 1, 1});
   const GLuint program = link_program(scratch_quad_vs,
      "#version 150 core\nout vec4 color; void main() { color=vec4(0); }\n", name);
   struct bystanders others;
   bystanders_begin(&others, false);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[VIEW]);
   p_glUseProgram(program);
   if (clear)
      p_glClearBufferfv(GL_COLOR, 0, (const GLfloat[4]){0});
   else
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   bystanders_end(&others, name);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[TARGET]);
   p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbos[RESOLVED]);
   p_glBlitFramebuffer(0, 0, 4, 4, 0, 0, 4, 4, GL_COLOR_BUFFER_BIT, GL_NEAREST);
   GLubyte got[4] = {0};
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[RESOLVED]);
   p_glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
   CHECK((got[0] == 0 || (got[0] == 255 && !clear)) && got[1] == got[0] && got[2] == got[0] && got[3] == got[0],
         "%s: the texture holds %d,%d,%d,%d%s", name, got[0], got[1], got[2], got[3],
         clear ? ", wanted zeros" : ", neither its old texels nor the new ones");
   p_glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(COUNT, fbos);
   p_glDeleteTextures(COUNT, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A target whose texels go through the scratch's buffers in more than one
 * step. The rows at both edges are not drawn, and have to come back. */
static void
scratch_target_large(void)
{
   enum { WIDTH = 4096, HEIGHT = 1100, EDGE = 7, WORDS = 4 * WIDTH, DRAWN = 0x3c3c };
   uint16_t *texels = malloc((size_t)WORDS * HEIGHT * sizeof(*texels));
   CHECK(texels, "large scratch target: no memory");
   if (!texels)
      return;
   for (int i = 0; i < WORDS * HEIGHT; ++i)
      texels[i] = (uint16_t)(i % 509);
   GLuint vao, fbo, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16UI, WIDTH, HEIGHT);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, HEIGHT, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, texels);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RGBA16, 0, 1, 0, 1);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "large scratch target: incomplete");
   const GLuint program = link_program(scratch_quad_vs,
      "#version 150 core\nout vec4 color; void main() { color=vec4(15420.0/65535.0); }\n",
      "large scratch target");
   struct bystanders others;
   bystanders_begin(&others, false);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glViewport(0, 0, WIDTH, HEIGHT);
   p_glUseProgram(program);
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(0, EDGE, WIDTH, HEIGHT - 2 * EDGE);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glDisable(GL_SCISSOR_TEST);
   bystanders_end(&others, "large scratch target");
   memset(texels, 0xff, (size_t)WORDS * HEIGHT * sizeof(*texels));
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, texels);
   int wrong = 0, first = -1;
   for (int i = 0; i < WORDS * HEIGHT; ++i) {
      const int row = i / WORDS;
      const bool drawn = row >= EDGE && row < HEIGHT - EDGE;
      if (texels[i] == (drawn ? DRAWN : i % 509))
         continue;
      if (!wrong++)
         first = row;
   }
   CHECK(!wrong, "large scratch target: %d words wrong, the first in row %d", wrong, first);
   free(texels);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "large scratch target: context failed");
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* Clears through an R32UI view leave their bits in textures of other formats,
 * whether the texture can be cleared to them itself or not. Without memory for
 * a scratch, those that can still do, and the others leave the texture alone. */
static void
scratch_clear_bits(void)
{
   enum { SIZE = 4, TEXELS = SIZE * SIZE };
   static const struct {
      GLenum format;
      const char *name;
      bool zeroed; /* certainly a render target, so it can be cleared to zero */
   } parents[] = {
      {GL_R32F, "r32f", true}, {GL_R32I, "r32i", true}, {GL_RG16F, "rg16f", true},
      {GL_RG16UI, "rg16ui", true}, {GL_RG16I, "rg16i", true}, {GL_RGBA8, "rgba8", true},
      {GL_SRGB8_ALPHA8, "srgb8_alpha8", true}, {GL_RGBA8UI, "rgba8ui", true}, {GL_RGBA8I, "rgba8i", true},
      {GL_RGB10_A2, "rgb10_a2", true}, {GL_RGB10_A2UI, "rgb10_a2ui", true},
      {GL_RGBA8_SNORM, "rgba8_snorm", false}, {GL_R11F_G11F_B10F, "r11f_g11f_b10f", false},
   };
   static const GLuint words[] = {
      0, 1, SCRATCH_ONLY_BITS, 0x3f800000, 0x80000000, 0xffffffff, 0x12345678, 0x7fc00000, 0x00ff00ff, 0x80ff0100,
   };
   const GLuint before = 0x40a00000;
   GLuint old[TEXELS];
   for (int i = 0; i < TEXELS; ++i)
      old[i] = before;
   GLuint fbo;
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   for (size_t p = 0; p < sizeof(parents) / sizeof(parents[0]); ++p) {
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, parents[p].format, SIZE, SIZE);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_R32UI, 0, 1, 0, 1);
      p_glBindTexture(GL_TEXTURE_2D, textures[1]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "cleared bits, %s: incomplete", parents[p].name);
      enum { WORDS = sizeof(words) / sizeof(words[0]) };
      for (int w = 0; w < 2 * WORDS; ++w) {
         const GLuint word = words[w % WORDS];
         const bool refused = w < WORDS; /* first, while there is no scratch to keep */
         const bool own = (word == 0 && parents[p].zeroed) || parents[p].format == GL_R32I ||
                          (parents[p].format == GL_R32F && word == 0x3f800000);
         p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RED_INTEGER, GL_UNSIGNED_INT, old);
#ifdef __wasi__
         wink_test_refused_creations = refused ? ~0ull : 0;
#endif
         scratch_clear_to(GL_R32UI, word);
#ifdef __wasi__
         wink_test_refused_creations = 0;
#endif
         GLuint got[TEXELS] = {0};
         p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
         int wrong = 0;
         for (int i = 0; i < TEXELS; ++i)
            wrong += got[i] != word && !(refused && !own && got[i] == before && got[0] == before);
         CHECK(!wrong, "cleared bits, %s to %08x%s: %d texels wrong, the first holds %08x", parents[p].name, word,
               refused ? " without a scratch" : "", wrong, got[0]);
      }
      p_glDeleteTextures(2, textures);
   }
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "cleared bits: context failed");
   p_glDeleteFramebuffers(1, &fbo);
}

/* Whether each channel of two texels is the same or the next value up or down. */
static bool
scratch_neighbours(const int bits[4], GLuint a, GLuint b)
{
   for (int c = 0; c < 4; a >>= bits[c], b >>= bits[c], ++c) {
      const GLuint mask = (1u << bits[c]) - 1;
      if (abs((int)(a & mask) - (int)(b & mask)) > 1)
         return false;
   }
   return true;
}

/* A clear through a float or normalized view of an R32UI texture leaves what a
 * draw through it leaves, up to the rounding: GL allows either neighbour. It
 * needs no memory. The draw is a scissored clear. */
static void
scratch_clear_rounds(void)
{
   enum { SIZE = 4, LEFT = 0, RIGHT = 3 };
   static const struct {
      GLenum format;
      const char *name;
      int bits[4];
   } views[] = {
      {GL_RGBA8, "rgba8", {8, 8, 8, 8}}, {GL_SRGB8_ALPHA8, "srgb8_alpha8", {8, 8, 8, 8}},
      {GL_RGBA8_SNORM, "rgba8_snorm", {8, 8, 8, 8}}, {GL_RGB10_A2, "rgb10_a2", {10, 10, 10, 2}},
      {GL_R11F_G11F_B10F, "r11f_g11f_b10f", {11, 11, 10}}, {GL_RG16F, "rg16f", {16, 16}},
      {GL_RG16, "rg16", {16, 16}}, {GL_RG16_SNORM, "rg16_snorm", {16, 16}},
   };
   static const GLfloat values[][4] = {
      {0, 0, 0, 0}, {1, 1, 1, 1}, {0.7f, 0.1f, 0.7f, 0.1f}, {0.3f, 0.5f, 0.3f, 0.5f},
      {0.9f, 1 / 3.0f, 0.9f, 1 / 3.0f}, {0.2f, 0.45f, 0.2f, 0.45f},
   };
   GLuint fbo;
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glEnable(GL_FRAMEBUFFER_SRGB);
   for (size_t v = 0; v < sizeof(views) / sizeof(views[0]); ++v) {
      GLuint textures[2];
      p_glGenTextures(2, textures);
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, SIZE, SIZE);
      p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], views[v].format, 0, 1, 0, 1);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "rounded clear, %s: incomplete", views[v].name);
      for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
#ifdef __wasi__
         wink_test_refused_creations = ~0ull;
#endif
         p_glClearBufferfv(GL_COLOR, 0, values[i]);
#ifdef __wasi__
         wink_test_refused_creations = 0;
#endif
         p_glEnable(GL_SCISSOR_TEST);
         p_glScissor(SIZE / 2, 0, SIZE / 2, SIZE);
         p_glClearBufferfv(GL_COLOR, 0, values[i]);
         p_glDisable(GL_SCISSOR_TEST);
         GLuint got[SIZE * SIZE] = {0};
         p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
         CHECK(scratch_neighbours(views[v].bits, got[LEFT], got[RIGHT]) && !got[LEFT] == !i && !got[RIGHT] == !i,
               "rounded clear, %s to %g,%g: a clear leaves %08x and a draw %08x", views[v].name, values[i][0],
               values[i][1], got[LEFT], got[RIGHT]);
      }
      p_glDeleteTextures(2, textures);
   }
   p_glDisable(GL_FRAMEBUFFER_SRGB);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "rounded clear: context failed");
   p_glDeleteFramebuffers(1, &fbo);
}

#ifdef __wasi__
/* A texture of R32F, and two targets that see it in other formats. */
struct refused_scratch {
   GLuint vao, program, textures[3], fbos[2];
};

static void
refused_scratch_begin(struct refused_scratch *r, GLenum format)
{
   enum { SIZE = 16 };
   static float start[SIZE * SIZE];
   for (int i = 0; i < SIZE * SIZE; ++i)
      start[i] = 5;
   const bool norm = format == GL_RG16;
   const GLenum views[2] = {format, GL_R32I};
   p_glGenVertexArrays(1, &r->vao);
   p_glBindVertexArray(r->vao);
   r->program = link_program(scratch_quad_vs,
      norm ? "#version 430 core\nout vec4 color; void main() { color=vec4(unpackUnorm2x16(0x3f800000u),0,1); }\n"
           : "#version 430 core\nout uvec4 color; void main() { color=uvec4(0x3f800000u); }\n", "refused scratch");
   p_glGenTextures(3, r->textures);
   p_glBindTexture(GL_TEXTURE_2D, r->textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, SIZE, SIZE);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RED, GL_FLOAT, start);
   p_glGenFramebuffers(2, r->fbos);
   for (int i = 0; i < 2; ++i) {
      p_glTextureView(r->textures[1 + i], GL_TEXTURE_2D, r->textures[0], views[i], 0, 1, 0, 1);
      p_glBindFramebuffer(GL_FRAMEBUFFER, r->fbos[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->textures[1 + i], 0);
      CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "refused scratch: incomplete");
   }
   p_glViewport(0, 0, SIZE, SIZE);
   p_glFinish();
}

static void
refused_scratch_holds(const struct refused_scratch *r, float want, const char *name)
{
   float got[16 * 16] = {0};
   p_glBindTexture(GL_TEXTURE_2D, r->textures[0]);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, got);
   CHECK(got[0] == want && got[255] == want, "%s: the texture holds %g and %g, wanted %g", name, got[0], got[255], want);
}

static void
refused_scratch_end(struct refused_scratch *r, const char *name)
{
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glDeleteProgram(r->program);
   p_glDeleteFramebuffers(2, r->fbos);
   p_glDeleteTextures(3, r->textures);
   p_glDeleteVertexArrays(1, &r->vao);
}

/* WebGPU refuses the `nth` object of the first scratch, but hands one out. That
 * scratch must not come back once the texture was a target in another format
 * meanwhile. With `settled`, the error is known before anything else is drawn. */
static void
scratch_target_refused(GLenum format, unsigned nth, bool clear, bool settled)
{
   char name[96];
   snprintf(name, sizeof(name), "%s scratch, object %u refused, %s%s", format == GL_RG16 ? "rg16" : "r32ui", nth,
            clear ? "cleared" : "drawn", settled ? " later" : "");
   struct refused_scratch r;
   refused_scratch_begin(&r, format);
   struct bystanders others;
   if (!settled)
      bystanders_begin(&others, false);
   p_glBindFramebuffer(GL_FRAMEBUFFER, r.fbos[0]);
   wink_test_refused_creations = 1ull << nth;
   scratch_clear_to(format, SCRATCH_ONLY_BITS);
   /* A device that stores 16-bit channels as they are converts nothing. */
   CHECK(!wink_test_refused_creations || nth >= 2, "%s: the scratch has no such object", name);
   wink_test_refused_creations = 0;
   if (settled)
      refused_scratch_holds(&r, SCRATCH_ONLY_FLOAT, name);
   p_glBindFramebuffer(GL_FRAMEBUFFER, r.fbos[1]);
   p_glClearBufferiv(GL_COLOR, 0, (const GLint[4]){-5});
   if (settled) {
      p_glFinish();
      bystanders_begin(&others, false);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, r.fbos[0]);
   p_glViewport(0, 0, 16, 16);
   if (clear) {
      scratch_clear_to(format, SCRATCH_ONLY_BITS);
   } else {
      p_glUseProgram(r.program);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   bystanders_end(&others, name);
   refused_scratch_holds(&r, clear ? SCRATCH_ONLY_FLOAT : 1, name);
   refused_scratch_end(&r, name);
}

/* Early fragment tests beside a storage write give each triangle of a draw a pass
 * of its own, and each pass fills the scratch and copies it back. Without one of
 * those, a pixel may miss its triangle. The triangles before it have run, and
 * later draws go on. */
static void
scratch_target_split(unsigned nth)
{
   enum { PIXELS = 2 };
   /* What fills or drains the scratch of which triangle is the order of these. */
   static const GLuint shaded[] = {0, 2, 1, 2};
   char name[64];
   snprintf(name, sizeof(name), "split draw, conversion %u refused", nth);
   GLuint count = 0;
   const GLuint zeros[PIXELS] = {0};
   GLuint vao, fbo, counter, textures[3], got[PIXELS] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &counter);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, counter);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_DRAW);
   p_glGenTextures(3, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, PIXELS, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, PIXELS, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RG16, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[2]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, PIXELS, 1);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, textures[2], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", name);
   const GLuint program = link_program("#version 430 core\n"
      "void main() { int v=gl_VertexID%3; vec2 p=vec2(v==1,v==2 ? 3 : -1);\n"
      "gl_Position=vec4(p.x+float(gl_VertexID/3)-1.0,p.y,0,1); }\n",
      "#version 430 core\nlayout(early_fragment_tests) in; out vec4 color;\n"
      "layout(std430,binding=0) buffer Counter { uint count; };\n"
      "void main() { atomicAdd(count,1u); color=vec4(1,0,0,1); }\n", name);
   struct bystanders others;
   bystanders_begin(&others, false);
   for (int turn = 0; turn < 2; ++turn) {
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glViewport(0, 0, PIXELS, 1);
      p_glClearBufferfv(GL_DEPTH, 0, (const GLfloat[1]){1});
      p_glEnable(GL_DEPTH_TEST);
      p_glDepthFunc(GL_LESS);
      p_glUseProgram(program);
      refused_conversions = turn ? 0 : 1ull << nth;
      p_glDrawArrays(GL_TRIANGLES, 0, 6);
      p_glDisable(GL_DEPTH_TEST);
      if (!turn) {
         bystanders_end(&others, name);
         CHECK(!refused_conversions, "%s: no conversion was asked for", name);
         refused_conversions = 0;
      }
      p_glBindTexture(GL_TEXTURE_2D, textures[0]);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      for (int i = 0; i < PIXELS; ++i)
         CHECK(got[i] == 0xffff || (!turn && !got[i]), "%s: pixel %d is %08x%s", name, i, got[i],
               turn ? " after the next draw" : "");
      p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
      p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(count), &count);
      CHECK(count == shaded[nth] + (turn ? PIXELS : 0), "%s: %u pixels shaded after draw %d, wanted %u", name, count,
            turn, shaded[nth] + (turn ? PIXELS : 0));
   }
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glDeleteBuffers(1, &counter);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(3, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* Formats that can be views of each other. The last two have an alpha, which
 * the driver can't tell from the one it adds to GL_RGB16F and GL_RGB32F. */
static const struct clear_family {
   const char *name;
   GLenum bits, numbers; /* the views that are cleared: unsigned integers, and floats or normalized */
   GLenum layout;
   int channels, bytes; /* bytes of a channel */
   GLenum parents[9];
} clear_families[] = {
   {"rgb8", GL_RGB8UI, GL_RGB8, GL_RGB_INTEGER, 3, 1, {GL_RGB8, GL_SRGB8, GL_RGB8_SNORM, GL_RGB8UI, GL_RGB8I}},
   {"rgb16", GL_RGB16UI, GL_RGB16F, GL_RGB_INTEGER, 3, 2, {GL_RGB16F, GL_RGB16, GL_RGB16_SNORM, GL_RGB16UI, GL_RGB16I}},
   {"rgb32", GL_RGB32UI, GL_RGB32F, GL_RGB_INTEGER, 3, 4, {GL_RGB32F, GL_RGB32UI, GL_RGB32I}},
   {"r8", GL_R8UI, GL_R8, GL_RED_INTEGER, 1, 1, {GL_R8, GL_R8_SNORM, GL_R8UI, GL_R8I}},
   {"r16", GL_R16UI, GL_R16F, GL_RED_INTEGER, 1, 2,
    {GL_R16F, GL_R16, GL_R16_SNORM, GL_R16UI, GL_R16I, GL_RG8, GL_RG8_SNORM, GL_RG8UI, GL_RG8I}},
   {"r32", GL_R32UI, GL_R32F, GL_RED_INTEGER, 1, 4,
    {GL_R32F, GL_R32UI, GL_R32I, GL_RG16F, GL_RG16, GL_RG16_SNORM, GL_RG16UI, GL_RG16I, GL_R11F_G11F_B10F}},
   {"rg32", GL_RG32UI, GL_RG32F, GL_RG_INTEGER, 2, 4, {GL_RG32F, GL_RG32UI, GL_RG32I}},
   {"rgba16", GL_RGBA16UI, GL_RGBA16F, GL_RGBA_INTEGER, 4, 2, {GL_RGBA16F}},
   {"rgba32", GL_RGBA32UI, GL_RGBA32F, GL_RGBA_INTEGER, 4, 4, {GL_RGBA32F}},
};

static void
clear_to_numbers(GLenum format, const GLfloat value[4])
{
   GLint type = 0;
   p_glGetInternalformativ(GL_TEXTURE_2D, format, GL_INTERNALFORMAT_RED_TYPE, 1, &type);
   if (type == GL_UNSIGNED_INT)
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){value[0], value[1], value[2], value[3]});
   else if (type == GL_INT)
      p_glClearBufferiv(GL_COLOR, 0, (const GLint[4]){value[0], value[1], value[2], value[3]});
   else
      p_glClearBufferfv(GL_COLOR, 0, value);
}

/* These can be stored with 32-bit channels, and then they are no targets in
 * another format, with a scratch or without. */
static bool
may_be_stored_wider(GLenum format)
{
   return format == GL_R16 || format == GL_RG16 || format == GL_RGB16 ||
          format == GL_R16_SNORM || format == GL_RG16_SNORM || format == GL_RGB16_SNORM;
}

/* One clear through a view, without memory for a scratch and with it, and one
 * of the texture itself to the same numbers, which is all there was without a
 * scratch before. Where those numbers have the right bits, the clear must not
 * need the memory. Elsewhere it may leave the texture alone. */
static bool
scratch_clear_refused(const struct clear_family *f, GLenum parent, GLenum format, const GLfloat value[4])
{
   /* In this order, because a scratch that was made is kept. */
   enum { WITHOUT, WITH, ITSELF, WAYS, SIZE = 4, WORDS = SIZE * SIZE * 4 };
   GLuint textures[3], fbos[2], old[WORDS], got[WAYS][WORDS] = {{0}};
   /* The upload has the view's own type. Mesa converts any other to the
    * texture's format instead of the view's. */
   static const GLenum types[] = {[1] = GL_UNSIGNED_BYTE, [2] = GL_UNSIGNED_SHORT, [4] = GL_UNSIGNED_INT};
   GLubyte upload[sizeof(old)];
   for (int i = 0; i < WORDS; ++i) {
      old[i] = 0x40;
      memcpy(upload + i * f->bytes, &old[i], f->bytes);
   }
   p_glGenTextures(3, textures);
   p_glGenFramebuffers(2, fbos);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, parent, SIZE, SIZE);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], format, 0, 1, 0, 1);
   p_glTextureView(textures[2], GL_TEXTURE_2D, textures[0], f->bits, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, textures[2]);
   bool complete = true;
   for (int i = 0; i < 2; ++i) {
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
      complete &= p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
   }
   for (int way = 0; complete && way < WAYS; ++way) {
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, f->layout, types[f->bytes], upload);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[way != ITSELF]);
      wink_test_refused_creations = way == WITHOUT ? ~0ull : 0;
      clear_to_numbers(way == ITSELF ? parent : format, value);
      wink_test_refused_creations = 0;
      p_glGetTexImage(GL_TEXTURE_2D, 0, f->layout, GL_UNSIGNED_INT, got[way]);
   }
   const int channels = SIZE * SIZE * f->channels;
   bool cleared = format != f->bits || may_be_stored_wider(parent);
   for (int i = 0; complete && !cleared && got[WITH][i] == (GLuint)value[i % f->channels]; ++i)
      cleared = i == channels - 1;
   CHECK(cleared || !complete, "%s 0x%04x cleared through 0x%04x to %g,%g,%g,%g with a scratch: %x,%x,%x,%x", f->name,
         parent, format, value[0], value[1], value[2], value[3], got[WITH][0], got[WITH][1], got[WITH][2],
         got[WITH][3]);
   const size_t bytes = channels * sizeof(GLuint);
   const bool numbers_right = !memcmp(got[ITSELF], got[WITH], bytes);
   const bool as_before = !memcmp(got[WITHOUT], old, bytes) || !memcmp(got[WITHOUT], got[ITSELF], bytes);
   CHECK(!memcmp(got[WITHOUT], got[WITH], bytes) || (as_before && !numbers_right),
         "%s 0x%04x cleared through 0x%04x to %g,%g,%g,%g: %x,%x,%x without a scratch and %x,%x,%x with one",
         f->name, parent, format, value[0], value[1], value[2], value[3], got[WITHOUT][0], got[WITHOUT][1],
         got[WITHOUT][2], got[WITH][0], got[WITH][1], got[WITH][2]);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteFramebuffers(2, fbos);
   p_glDeleteTextures(3, textures);
   return complete;
}

static void
scratch_clears_refused(const struct clear_family *f)
{
   static const GLfloat values[][4] = {{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 1}, {0.5f, 5, 7, 0}};
   enum { PAIRS = 2 * sizeof(f->parents) / sizeof(f->parents[0]), VALUES = sizeof(values) / sizeof(values[0]) };
   p_glEnable(GL_FRAMEBUFFER_SRGB);
   for (int pair = 0; pair < PAIRS && f->parents[pair / 2]; ++pair) {
      const GLenum parent = f->parents[pair / 2], format = pair & 1 ? f->numbers : f->bits;
      bool complete = true;
      for (int v = 0; complete && v < VALUES; ++v)
         complete = scratch_clear_refused(f, parent, format, values[v]);
      if (!complete)
         note("skipped, not a render target on this device: %s 0x%04x cleared through 0x%04x", f->name, parent, format);
   }
   p_glDisable(GL_FRAMEBUFFER_SRGB);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s cleared without a scratch: context failed", f->name);
}

/* Attempts that fail leave nothing behind, not even while another context has a
 * batch open that is older than they are. */
static void
scratch_target_refused_often(wink_context *original, wink_surface *surface)
{
   const char *const name = "scratches refused often";
   wink_context *other = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, name);
   if (!other)
      return;
   wink_make_current(original, surface, surface);
   struct refused_scratch r;
   refused_scratch_begin(&r, GL_R32UI);
   wink_make_current(other, surface, surface);
   GLuint vao;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   struct bystanders others;
   bystanders_begin(&others, false);
   wink_make_current(original, surface, surface);
   p_glBindFramebuffer(GL_FRAMEBUFFER, r.fbos[0]);
   /* Two attempts for each clear, and each gets a buffer and no texture. */
   wink_test_refused_creations = 0xaaaaaaaaaaaaaaaaull;
   scratch_clear_to(GL_R32UI, SCRATCH_ONLY_BITS);
   /* Only from here: the first one also lets go of what the context still held. */
   const uint64_t kept = gex_wgpu_doomed_bytes;
   for (int i = 1; i < 16; ++i)
      scratch_clear_to(GL_R32UI, SCRATCH_ONLY_BITS);
   CHECK(!wink_test_refused_creations, "%s: %llx is left to refuse", name,
         (unsigned long long)wink_test_refused_creations);
   wink_test_refused_creations = 0;
   CHECK(gex_wgpu_doomed_bytes == kept, "%s: %llu bytes wait to be destroyed, and %llu did before", name,
         (unsigned long long)gex_wgpu_doomed_bytes, (unsigned long long)kept);
   refused_scratch_holds(&r, 5, name);
   p_glBindFramebuffer(GL_FRAMEBUFFER, r.fbos[0]);
   scratch_clear_to(GL_R32UI, SCRATCH_ONLY_BITS);
   refused_scratch_holds(&r, SCRATCH_ONLY_FLOAT, name);
   wink_make_current(other, surface, surface);
   bystanders_end(&others, name);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   wink_make_current(original, surface, surface);
   refused_scratch_end(&r, name);
   wink_context_destroy(other);
}
#endif

/* -32768 and -32767 are both -1 in an RGBA16_SNORM target. A draw beside a texel
 * that has them must leave each as it was. */
static void
scratch_target_words(void)
{
   static const uint16_t beside[4] = {0x8000, 0x8001, 0x7fff, 0x8000};
   const char *name = "scratch target words";
   uint16_t words[8] = {0};
   memcpy(words + 4, beside, sizeof(beside));
   GLuint vao, fbo, textures[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenTextures(2, textures);
   p_glBindTexture(GL_TEXTURE_2D, textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16I, 2, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA_INTEGER, GL_SHORT, words);
   p_glTextureView(textures[1], GL_TEXTURE_2D, textures[0], GL_RGBA16_SNORM, 0, 1, 0, 1);
   p_glGenFramebuffers(1, &fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", name);
   const GLuint program = link_program(scratch_quad_vs,
      "#version 150 core\nout vec4 color; void main() { color=vec4(-1.0,1.0,0.0,-1.0); }\n", name);
   p_glViewport(0, 0, 2, 1);
   p_glUseProgram(program);
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(0, 0, 1, 1);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glDisable(GL_SCISSOR_TEST);
   memset(words, 0, sizeof(words));
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_SHORT, words);
   CHECK(words[0] == 0x8001 && words[1] == 0x7fff && words[2] == 0 && words[3] == 0x8001,
         "%s: drew %04x,%04x,%04x,%04x", name, words[0], words[1], words[2], words[3]);
   CHECK(!memcmp(words + 4, beside, sizeof(beside)), "%s: left %04x,%04x,%04x,%04x beside it", name,
         words[4], words[5], words[6], words[7]);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(2, textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* Two texels of a 32-bit texture, behind a signed 16-bit view as the target. */
struct signed_target {
   GLuint vao, fbo, textures[2];
};

static void
signed_target_begin(struct signed_target *t, GLenum internal, const char *name)
{
   p_glGenVertexArrays(1, &t->vao);
   p_glBindVertexArray(t->vao);
   p_glGenTextures(2, t->textures);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, internal, 2, 1);
   p_glTextureView(t->textures[1], GL_TEXTURE_2D, t->textures[0], GL_RG16_SNORM, 0, 1, 0, 1);
   p_glGenFramebuffers(1, &t->fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", name);
   p_glViewport(0, 0, 2, 1);
}

static void
signed_target_end(struct signed_target *t, const char *name)
{
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", name);
   p_glUseProgram(0);
   p_glDeleteFramebuffers(1, &t->fbo);
   p_glDeleteTextures(2, t->textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &t->vao);
}

/* Blending takes both words for -1 as -1. What was -1 and still is keeps its
 * word, and a sum just below -1 is -1 as well. */
static void
scratch_target_blended(void)
{
   static const struct {
      GLuint before[2];
      float added;
      GLuint after[2];
   } cases[] = {
      {{0x8000, 0x8001}, 257.0f / 16777216.0f, {0x8002, 0x8002}},
      {{0x8001, 0x8000}, -1.0f / 8388608.0f, {0x8001, 0x8000}},
   };
   const char *name = "scratch target blended";
   struct signed_target target;
   signed_target_begin(&target, GL_R32UI, name);
   const GLuint program = link_program(scratch_quad_vs,
      "#version 150 core\nuniform vec4 added; out vec4 color; void main() { color=added; }\n", name);
   p_glUseProgram(program);
   p_glEnable(GL_BLEND);
   p_glBlendFunc(GL_ONE, GL_ONE);
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      GLuint got[2] = {0};
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, cases[i].before);
      p_glUniform4f(p_glGetUniformLocation(program, "added"), cases[i].added, 0, 0, 0);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      CHECK(!memcmp(got, cases[i].after, sizeof(got)), "%s: %08x and %08x plus %g are %08x and %08x, wanted %08x and %08x",
            name, cases[i].before[0], cases[i].before[1], cases[i].added, got[0], got[1], cases[i].after[0],
            cases[i].after[1]);
   }
   p_glDisable(GL_BLEND);
   signed_target_end(&target, name);
   p_glDeleteProgram(program);
}

/* A clear just below -1 leaves the word that a clear to -1 does. */
static void
scratch_target_cleared_below(void)
{
   const char *name = "scratch target cleared below -1";
   const GLubyte zeros[8] = {0};
   GLuint words = 0, got[2] = {0};
   struct signed_target target;
   signed_target_begin(&target, GL_SRGB8_ALPHA8, name);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, zeros);
   p_glGenTextures(1, &words);
   p_glTextureView(words, GL_TEXTURE_2D, target.textures[0], GL_R32UI, 0, 1, 0, 1);
   p_glClearBufferfv(GL_COLOR, 0, (const GLfloat[4]){-0x1.000002p0f, 0, 0, 0});
   p_glBindTexture(GL_TEXTURE_2D, words);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   CHECK(got[0] == 0x8001 && got[1] == 0x8001, "%s: %08x and %08x, wanted 00008001", name, got[0], got[1]);
   p_glDeleteTextures(1, &words);
   signed_target_end(&target, name);
}

/* A shader that fetches the target sees nothing below -1. */
static void
scratch_target_fetched(void)
{
   const char *name = "scratch target fetched";
   static const GLuint before[2] = {0x8000, 0x8001}, after[2] = {0x40008000, 0x40008001};
   GLint extensions = 0;
   bool offered = false;
   p_glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
   for (GLint i = 0; i < extensions; ++i)
      offered |= !strcmp((const char *)p_glGetStringi(GL_EXTENSIONS, i), "GL_EXT_shader_framebuffer_fetch");
   if (!offered) {
      note("%s: skipped, no framebuffer fetch", name);
      return;
   }
   GLuint got[2] = {0};
   struct signed_target target;
   signed_target_begin(&target, GL_R32UI, name);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, before);
   const GLuint program = link_program("#version 300 es\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0,1); }\n",
      "#version 300 es\n#extension GL_EXT_shader_framebuffer_fetch : require\nprecision highp float;\n"
      "layout(location=0) inout vec4 color; void main() { color.g=color.r < -1.0 ? 1.0 : 0.5; }\n", name);
   p_glUseProgram(program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   if (!memcmp(got, before, sizeof(got)))
      note("%s: skipped, the driver does not fetch through this view", name);
   else
      CHECK(!memcmp(got, after, sizeof(got)), "%s: %08x and %08x, wanted %08x and %08x", name, got[0], got[1], after[0],
            after[1]);
   signed_target_end(&target, name);
   p_glDeleteProgram(program);
}

/* A target whose view is in another format, sampled through that same view. Each
 * draw reads the texel to its left and writes its word plus one. */
struct sampled_target {
   const char *name;
   GLenum internal, format, type, view;
   const char *declared, *one;
   GLuint vao, fbo, textures[2], program;
};

enum { SAMPLED_TEXELS = 4 };

static void
sampled_target_begin(struct sampled_target *t)
{
   char fs[256];
   snprintf(fs, sizeof(fs), "#version 150 core\n%s\n"
            "void main() { color=texelFetch(tex,ivec2(gl_FragCoord.xy)-ivec2(1,0),0)+%s; }\n", t->declared, t->one);
   t->program = link_program(scratch_quad_vs, fs, t->name);
   p_glGenVertexArrays(1, &t->vao);
   p_glBindVertexArray(t->vao);
   p_glGenTextures(2, t->textures);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[0]);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, t->internal, SAMPLED_TEXELS, 1);
   p_glTextureView(t->textures[1], GL_TEXTURE_2D, t->textures[0], t->view, 0, 1, 0, 1);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[1]);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glGenFramebuffers(1, &t->fbo);
   p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->textures[1], 0);
   CHECK(p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "%s: incomplete", t->name);
   p_glViewport(0, 0, SAMPLED_TEXELS, 1);
   p_glUseProgram(t->program);
}

static void
sampled_target_upload(const struct sampled_target *t, GLuint first)
{
   const GLuint words[SAMPLED_TEXELS] = {first};
   p_glBindTexture(GL_TEXTURE_2D, t->textures[0]);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SAMPLED_TEXELS, 1, t->format, t->type, words);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[1]);
}

static void
sampled_target_draw(int texel)
{
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(texel, 0, 1, 1);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glDisable(GL_SCISSOR_TEST);
}

static void
sampled_target_holds(const struct sampled_target *t, const GLuint want[SAMPLED_TEXELS], const char *when)
{
   GLuint got[SAMPLED_TEXELS] = {0};
   p_glBindTexture(GL_TEXTURE_2D, t->textures[0]);
   p_glGetTexImage(GL_TEXTURE_2D, 0, t->format, t->type, got);
   p_glBindTexture(GL_TEXTURE_2D, t->textures[1]);
   CHECK(!memcmp(got, want, sizeof(got)), "%s %s: %08x,%08x,%08x,%08x, wanted %08x,%08x,%08x,%08x", t->name, when,
         got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
}

static void
sampled_target_end(struct sampled_target *t)
{
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "%s: context failed", t->name);
   p_glUseProgram(0);
   p_glDeleteProgram(t->program);
   p_glDeleteFramebuffers(1, &t->fbo);
   p_glDeleteTextures(2, t->textures);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &t->vao);
}

#define SAMPLED_NORM "uniform sampler2D tex; out vec4 color;", "vec4(1.0/65535.0,0,0,0)"

/* The driver gives such a view a copy of its own, by a copy of the bytes or, for
 * the second one, by a pass. */
static void
scratch_target_sampled(void)
{
   struct sampled_target targets[] = {
      {"sampled target, r32ui over r32f", GL_R32F, GL_RED, GL_FLOAT, GL_R32UI,
       "uniform usampler2D tex; out uvec4 color;", "1u"},
      {"sampled target, rg16 over r32f", GL_R32F, GL_RED, GL_FLOAT, GL_RG16, SAMPLED_NORM},
   };
   const GLuint first = 0x40a00000; /* 5.0 */
   for (unsigned i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
      sampled_target_begin(&targets[i]);
      sampled_target_upload(&targets[i], first);
      for (int texel = 1; texel < SAMPLED_TEXELS; ++texel) {
         sampled_target_draw(texel);
         p_glTextureBarrier();
      }
      sampled_target_holds(&targets[i], (const GLuint[]){first, first + 1, first + 2, first + 3}, "after three draws");
      sampled_target_end(&targets[i]);
   }
}

#ifdef __wasi__
/* When WebGPU refuses to bring that copy up to date, the draw is left out. With the
 * old texels it would write them back into the target. */
static void
scratch_target_sampled_refused(void)
{
   struct sampled_target target = {"sampled target, rg16 over rgba8", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_RG16,
                                   SAMPLED_NORM};
   const GLuint old = 0x11111111, first = 0x22222222;
   sampled_target_begin(&target);
   sampled_target_upload(&target, old);
   sampled_target_draw(1);
   sampled_target_holds(&target, (const GLuint[SAMPLED_TEXELS]){old, old + 1}, "at first");
   sampled_target_upload(&target, first);
   refused_conversions = 1;
   sampled_target_draw(1);
   CHECK(!refused_conversions, "%s: no conversion was asked for", target.name);
   refused_conversions = 0;
   sampled_target_holds(&target, (const GLuint[SAMPLED_TEXELS]){first}, "without its copy");
   sampled_target_draw(1);
   sampled_target_holds(&target, (const GLuint[SAMPLED_TEXELS]){first, first + 1}, "after that");
   sampled_target_end(&target);
}
#endif
#undef SAMPLED_NORM

/* What cannot use the scratch that the texture already has. */
static void
scratch_target_batches(void)
{
   for (int variant = 0; variant < 4; ++variant) {
      const GLenum second = variant & 1 ? GL_RG16 : GL_R32F;
      const bool first = variant & 2;
      scratch_target_formats(second, false, false, first);
      scratch_target_formats(second, true, false, first);
      scratch_target_formats(second, false, true, first);
   }
   scratch_target_many();
   scratch_target_multisampled(false);
   scratch_target_multisampled(true);
   scratch_target_large();
   scratch_target_words();
   scratch_target_blended();
   scratch_target_cleared_below();
   scratch_target_fetched();
   scratch_target_sampled();
   scratch_clear_bits();
   scratch_clear_rounds();
#ifdef __wasi__
   for (size_t f = 0; f < sizeof(clear_families) / sizeof(clear_families[0]); ++f)
      scratch_clears_refused(&clear_families[f]);
   scratch_target_sampled_refused();
   for (unsigned nth = 0; nth < 4; ++nth)
      scratch_target_split(nth);
   for (int variant = 0; variant < 4; ++variant) {
      for (unsigned nth = 0; nth < 2; ++nth)
         scratch_target_refused(GL_R32UI, nth, variant & 1, variant & 2);
      for (unsigned nth = 0; nth < 4; ++nth)
         scratch_target_refused(GL_RG16, nth, variant & 1, variant & 2);
   }
#endif
}

static void
scratch_target_replaced(wink_context *original, wink_surface *surface)
{
   scratch_target_mips(original, NULL, surface, false);
   scratch_target_mips(original, NULL, surface, true);
   wink_context *other = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "scratch target mips");
   if (!other)
      return;
   wink_make_current(original, surface, surface);
   scratch_target_mips(original, other, surface, false);
   wink_context_destroy(other);
#ifdef __wasi__
   scratch_target_refused_often(original, surface);
#endif
}

/* What draws leave in a square target whose pixels are the units of the
 * vertices. A pixel holds the number a check gave it, or its primitive's from
 * one on, and zero where nothing is drawn. A check that does not know the
 * number asks for STATE_DRAWN. */
enum { STATE_SIDE = 64, STATE_DRAWN = 254, STATE_ANY = 255 };
struct state_scene {
   GLuint numbered, vao, target, attachments[2];
   GLuint positions, moves, indices;
   bool exact; /* see count_agrees */
   GLubyte want[STATE_SIDE][STATE_SIDE];
};

static const char *const state_vertex =
   "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
   "layout(location=0) in vec2 pos; layout(location=1) in vec2 move;\n"
   "void main() { gl_Position=vec4((pos+move)/32.0-1.0,0,1); }";

static void
state_positions(const struct state_scene *s, const GLfloat (*at)[2], unsigned count)
{
   p_glBindBuffer(GL_ARRAY_BUFFER, s->positions);
   p_glBufferData(GL_ARRAY_BUFFER, count * sizeof(at[0]), at, GL_STREAM_DRAW);
}

/* The next draw starts with an empty target and expectation. */
static void
state_clear(struct state_scene *s, GLubyte want)
{
   p_glClear(GL_COLOR_BUFFER_BIT);
   memset(s->want, want, sizeof(s->want));
}

static void
state_expect(struct state_scene *s, int x, int y, int width, int height, GLubyte number)
{
   for (int row = y; row < y + height; ++row)
      memset(&s->want[row][x], number, (size_t)width);
}

static void
state_compare(const struct state_scene *s, const char *what)
{
   static GLubyte px[STATE_SIDE][STATE_SIDE][4];
   int wrong = 0, first = 0;
   p_glReadPixels(0, 0, STATE_SIDE, STATE_SIDE, GL_RGBA, GL_UNSIGNED_BYTE, px);
   for (int i = STATE_SIDE * STATE_SIDE - 1; i >= 0; --i) {
      const GLubyte want = s->want[i / STATE_SIDE][i % STATE_SIDE];
      const GLubyte got = px[i / STATE_SIDE][i % STATE_SIDE][0];
      if (want == STATE_ANY || want == got || (want == STATE_DRAWN && got))
         continue;
      ++wrong;
      first = i;
   }
   const int x = first % STATE_SIDE, y = first / STATE_SIDE;
   CHECK(!wrong, "draw state, %s: %d pixels wrong, the first at %d, %d is %u and not %u", what, wrong, x, y,
         px[y][x][0], s->want[y][x]);
}

/* Polygons drawn as points draw every corner, whatever the size of an index. */
static void
unfilled_points(struct state_scene *s)
{
   static const GLfloat corners[6][2] = {{8.5f, 8.5f}, {24.5f, 8.5f}, {8.5f, 24.5f},
                                         {40.5f, 8.5f}, {56.5f, 8.5f}, {40.5f, 24.5f}};
   static const GLushort narrow[6] = {0, 1, 2, 3, 4, 5};
   static const GLuint wide[6] = {0, 1, 2, 3, 4, 5};
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   state_positions(s, corners, 6);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   polygon_mode(GL_FRONT_AND_BACK, GL_POINT);
   for (unsigned i = 0; i < 2; ++i) {
      state_clear(s, 0);
      for (unsigned corner = 0; corner < 6; ++corner)
         state_expect(s, (int)corners[corner][0], (int)corners[corner][1], 1, 1, STATE_ANY);
      p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, i ? sizeof(wide) : sizeof(narrow), i ? (const void *)wide : narrow,
                     GL_STATIC_DRAW);
      p_glDrawElements(GL_TRIANGLES, 6, i ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, NULL);
      state_compare(s, i ? "points of polygons, 32-bit indices" : "points of polygons, 16-bit indices");
      for (unsigned corner = 0; corner < 6; ++corner) {
         GLubyte px[4] = {0};
         p_glReadPixels((int)corners[corner][0], (int)corners[corner][1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
         CHECK(px[0], "draw state, points of polygons, %u-bit indices: corner %u is missing", i ? 32 : 16, corner);
      }
   }
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
}

/* What a query counted over some draws, in pixels. Each draw covers a square
 * at the target's corner, whose side is 0 where the depth test fails. */
static GLuint
count_draws(GLuint query, const int *sides, unsigned count)
{
   p_glBeginQuery(GL_SAMPLES_PASSED, query);
   for (unsigned i = 0; i < count; ++i) {
      const int side = sides[i] ? sides[i] : STATE_SIDE;
      p_glScissor(0, 0, side, side);
      p_glDepthFunc(sides[i] ? GL_ALWAYS : GL_NEVER);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   p_glEndQuery(GL_SAMPLES_PASSED);
   GLuint samples = 0;
   p_glGetQueryObjectuiv(query, GL_QUERY_RESULT, &samples);
   return samples;
}

/* WebGPU promises only whether a pass let any sample through, and on Metal a
 * browser says no more than that. */
static bool
count_agrees(GLuint counted, GLuint want, bool exact)
{
   return exact ? counted == want : !counted == !want;
}

/* A query counts every draw between its begin and its end. */
static void
counted_draws(struct state_scene *s)
{
   enum { MANY = 1100 }; /* more passes than the driver keeps counts for */
   static const GLfloat whole[3][2] = {{0, 0}, {128, 0}, {0, 128}};
   static int ones[MANY];
   for (unsigned i = 0; i < MANY; ++i)
      ones[i] = 1;
   const struct {
      const char *name;
      const int *sides;
      unsigned count, want;
   } sets[] = {
      {"one draw", (const int[]){8}, 1, 64},
      {"a miss after a pass", (const int[]){8, 0}, 2, 64},
      {"three passes", (const int[]){8, 4, 2}, 3, 84},
      {"only a miss", (const int[]){0}, 1, 0},
      {"no draw", NULL, 0, 0},
      {"many draws", ones, MANY, MANY},
   };
   GLuint queries[2], samples[2] = {0};
   p_glGenQueries(2, queries);
   state_positions(s, whole, 3);
   p_glEnable(GL_SCISSOR_TEST);
   p_glEnable(GL_DEPTH_TEST);
   s->exact = count_draws(queries[0], sets[0].sides, 1) != 1;
   if (!s->exact)
      note("draw state: samples are counted as yes or no");
   for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); ++i) {
      const GLuint counted = count_draws(queries[i % 2], sets[i].sides, sets[i].count);
      CHECK(count_agrees(counted, sets[i].want, s->exact), "draw state, counted samples, %s: %u and not %u", sets[i].name,
            counted, sets[i].want);
   }
   p_glDisable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   for (unsigned i = 0; i < 2; ++i) {
      p_glBeginQuery(GL_SAMPLES_PASSED, queries[i]);
      for (int side = 2; side < 5; ++side) {
         p_glScissor(0, 0, side, 1 + (int)i);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      }
      p_glEndQuery(GL_SAMPLES_PASSED);
   }
   for (unsigned i = 2; i-- > 0;)
      p_glGetQueryObjectuiv(queries[i], GL_QUERY_RESULT, &samples[i]);
   CHECK(count_agrees(samples[0], 9, s->exact) && count_agrees(samples[1], 18, s->exact),
         "draw state, counted samples, two queries: %u and %u, not 9 and 18", samples[0], samples[1]);
   p_glDisable(GL_SCISSOR_TEST);
   p_glDeleteQueries(2, queries);
}

/* Clears the target, or without some channels or outside a scissor. Leaves the
 * scissor on, around a square of this side. */
static void
clear_in_query(bool masked, bool cut, int side)
{
   if (masked)
      p_glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
   p_glScissor(0, 0, side / 2, side / 2);
   if (cut)
      p_glEnable(GL_SCISSOR_TEST);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
   p_glEnable(GL_SCISSOR_TEST);
   p_glScissor(0, 0, side, side);
}

/* A clear adds nothing to a query, however Mesa draws it. */
static void
cleared_in_query(const struct state_scene *s)
{
   enum { SIDE = 8 };
   static const struct { const char *name; bool masked, cut; } clears[] = {
      {"a whole clear", false, false}, {"a masked clear", true, false}, {"a clear of a part", false, true}};
   static const GLfloat whole[3][2] = {{0, 0}, {128, 0}, {0, 128}};
   GLuint queries[2];
   p_glGenQueries(2, queries);
   state_positions(s, whole, 3);
   p_glEnable(GL_DEPTH_TEST);
   for (unsigned i = 0; i < 2 * sizeof(clears) / sizeof(clears[0]); ++i) {
      const GLenum target = i % 2 ? GL_ANY_SAMPLES_PASSED : GL_SAMPLES_PASSED;
      for (GLuint hit = 0; hit < 2; ++hit) {
         p_glBeginQuery(target, queries[i % 2]);
         clear_in_query(clears[i / 2].masked, clears[i / 2].cut, SIDE);
         p_glDepthFunc(hit ? GL_ALWAYS : GL_NEVER);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glDisable(GL_SCISSOR_TEST);
         p_glEndQuery(target);
         const GLuint want = hit * (i % 2 ? 1 : SIDE * SIDE);
         GLuint counted = 0;
         p_glGetQueryObjectuiv(queries[i % 2], GL_QUERY_RESULT, &counted);
         CHECK(count_agrees(counted, want, s->exact || i % 2), "draw state, %s after %s in a query: %s is %u and not %u",
               hit ? "a draw" : "a miss", clears[i / 2].name, i % 2 ? "any sample" : "samples", counted, want);
      }
   }
   p_glDisable(GL_DEPTH_TEST);
   p_glDepthFunc(GL_LESS);
   p_glDeleteQueries(2, queries);
}

/* Primitives count from zero wherever in the buffers a draw starts. */
static void
first_primitive(struct state_scene *s)
{
   static const struct { const char *name; GLenum mode; GLint first; GLsizei count; } sets[] = {
      {"first point", GL_POINTS, 2, 1}, {"first line", GL_LINES, 3, 2}, {"first triangle", GL_TRIANGLES, 3, 3},
      {"first triangle, not after whole ones", GL_TRIANGLES, 1, 3},
   };
   static const GLfloat corners[6][2] = {{8.5f, 8.5f}, {56.5f, 8.5f}, {8.5f, 56.5f},
                                         {8.5f, 8.5f}, {56.5f, 8.5f}, {8.5f, 56.5f}};
   state_positions(s, corners, 6);
   for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); ++i) {
      state_clear(s, STATE_ANY);
      if (sets[i].mode == GL_POINTS)
         state_expect(s, 8, 56, 1, 1, 1);
      else
         state_expect(s, 24, sets[i].mode == GL_LINES ? 8 : 16, 1, 1, 1);
      p_glDrawArrays(sets[i].mode, sets[i].first, sets[i].count);
      state_compare(s, sets[i].name);
   }
}

/* An instance moves by this much where a check asks for it, and not at all
 * elsewhere. */
static const GLfloat state_moves[3][2] = {{0, 0}, {3, 16}, {-2, 32}};

static void
state_move_instances(bool on)
{
   if (on) {
      p_glEnableVertexAttribArray(1);
      return;
   }
   /* The value starts as another attribute's where the two share a slot. */
   p_glDisableVertexAttribArray(1);
   p_glVertexAttrib2f(1, 0, 0);
}

/* Wide points that every instance moves, and their numbers in each. */
static void
wide_point_instances(struct state_scene *s, bool indexed)
{
   enum { FIRST = 1, POINTS = 3, SIZE = 3 };
   static const GLfloat at[FIRST + POINTS][2] = {{4.5f, 60.5f}, {8.5f, 8.5f}, {24.5f, 8.5f}, {40.5f, 8.5f}};
   static const GLushort indices[POINTS] = {1, 2, 3};
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   state_positions(s, at, FIRST + POINTS);
   state_clear(s, 0);
   for (unsigned i = 0; i < 3 * POINTS; ++i)
      state_expect(s, (int)(at[FIRST + i % POINTS][0] + state_moves[i / POINTS][0]) - 1,
                   (int)(at[FIRST][1] + state_moves[i / POINTS][1]) - 1, SIZE, SIZE, (GLubyte)(1 + i % POINTS));
   state_move_instances(true);
   point_size(SIZE);
   if (indexed) {
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
      p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
      p_glDrawElementsInstanced(GL_POINTS, POINTS, GL_UNSIGNED_SHORT, NULL, 3);
   } else {
      p_glDrawArraysInstanced(GL_POINTS, FIRST, POINTS, 3);
   }
   point_size(1);
   state_move_instances(false);
   state_compare(s, indexed ? "wide points of instances, indexed" : "wide points of instances");
}

/* A shader that places its vertices by number, eight pixels apart, where the
 * other attributes and the primitive number make the driver change the draw. */
static void
numbered_vertices(struct state_scene *s)
{
   enum { WIDTH = 3 };
   static const GLfloat unused[8][2] = {{0, 0}};
   static const GLushort later[2] = {2, 5};
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   const GLuint row = link_program(
      "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
      "layout(location=0) in vec2 pos; layout(location=1) in vec2 move;\n"
      "void main() { gl_Position=vec4((vec2(gl_VertexID*8+4,8)+0.5+pos+move)/32.0-1.0,0,1); }",
      "#version 150\nout vec4 color; void main() { color=vec4(1.0/255.0); }", "vertices in a row");
   const GLuint square = link_program(
      "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
      "layout(location=0) in vec2 pos;\n"
      "void main() { int corner=gl_VertexID%4; bool upper=gl_VertexID>=4;\n"
      " gl_Position=vec4(pos+vec2(corner%2,corner/2)*(upper ? 1.0 : 2.0)-(upper ? 0.0 : 1.0),0,1); }",
      "#version 150\nout vec4 color; void main() { color=vec4(float(gl_PrimitiveID+1)/255.0); }",
      "vertices of a square");
   state_positions(s, unused, 8);
   p_glUseProgram(square);
   state_clear(s, STATE_ANY);
   state_expect(s, 0, 0, STATE_SIDE / 2, STATE_SIDE / 2, 0);
   state_expect(s, STATE_SIDE / 2 + 2, STATE_SIDE / 2 + 2, 8, 8, STATE_DRAWN);
   p_glDrawArrays(GL_TRIANGLES, 4, 3);
   state_compare(s, "numbered vertices of a later triangle");
   state_clear(s, STATE_DRAWN);
   p_glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 2);
   state_compare(s, "numbered vertices of strips");
   p_glUseProgram(row);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(later), later, GL_STATIC_DRAW);
   point_size(WIDTH);
   for (unsigned moved = 0; moved < 2; ++moved) {
      state_clear(s, 0);
      for (unsigned i = 0; i < 4; ++i) {
         const GLfloat *move = state_moves[moved ? i / 2 : 0];
         const int x = later[i % 2] * 8 + 4 + (int)move[0], y = 8 + (int)move[1];
         state_expect(s, x - 1, y - 1, WIDTH, WIDTH, STATE_ANY);
         state_expect(s, x, y, 1, 1, 1);
      }
      state_move_instances(moved);
      p_glDrawElementsInstanced(GL_POINTS, 2, GL_UNSIGNED_SHORT, NULL, 2);
      state_move_instances(false);
      state_compare(s, moved ? "numbered points that instances move" : "numbered points of instances");
   }
   state_clear(s, 0);
   state_expect(s, 2 * 8 + 3, 7, WIDTH, WIDTH, 1);
   p_glDrawArraysInstanced(GL_POINTS, 2, 1, 2);
   state_compare(s, "numbered wide points without indices");
   point_size(1);
   line_width(WIDTH);
   for (unsigned indexed = 0; indexed < 2; ++indexed) {
      state_clear(s, 0);
      state_expect(s, 2 * 8 + 4, 7, indexed ? 3 * 8 : 8, WIDTH, 1);
      if (indexed)
         p_glDrawElementsInstanced(GL_LINES, 2, GL_UNSIGNED_SHORT, NULL, 2);
      else
         p_glDrawArraysInstanced(GL_LINES, 2, 2, 2);
      state_compare(s, indexed ? "numbered wide lines, indexed" : "numbered wide lines");
   }
   line_width(1);
   p_glUseProgram(s->numbered);
   p_glDeleteProgram(square);
   p_glDeleteProgram(row);
}

/* Transform feedback gets the vertices a program drew, once for each instance,
 * and the queries their primitives, whatever the driver draws in their place. */
static void
captured_draws(struct state_scene *s)
{
   enum { MOST = 6 };
   static const struct {
      const char *name;
      GLenum mode;
      unsigned vertices; /* of a primitive */
      GLint first;
      GLsizei count, instances;
      int size;
      bool moved;
      GLfloat want[MOST];
      unsigned written;
   } sets[] = {
      {"a later triangle", GL_TRIANGLES, 3, 3, 3, 1, 1, false, {3, 4, 5}, 3},
      {"triangles of instances", GL_TRIANGLES, 3, 3, 3, 2, 1, false, {3, 4, 5, 3, 4, 5}, 6},
      {"wide lines of instances", GL_LINES, 2, 0, 2, 3, 3, false, {0, 1, 0, 1, 0, 1}, 6},
      {"wide lines with an attribute of instances", GL_LINES, 2, 0, 2, 1, 3, true, {0, 1}, 2},
      {"wide points of instances", GL_POINTS, 1, 1, 2, 3, 3, true, {1, 2, 1, 2, 1, 2}, 6},
   };
   static const char *const varying = "captured";
   static const GLfloat numbers[6][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}};
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   const GLuint program = link_program(
      "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
      "layout(location=0) in vec2 pos; layout(location=1) in vec2 move; out float captured;\n"
      "void main() { captured=pos.x; gl_Position=vec4((pos*8.0+move)/32.0-1.0,0,1); }",
      "#version 150\nout vec4 color; void main() { color=vec4(float(gl_PrimitiveID+1)/255.0); }",
      "captured draws");
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   GLuint queries[2], buffer;
   p_glGenQueries(2, queries);
   p_glGenBuffers(1, &buffer);
   state_positions(s, numbers, 6);
   p_glUseProgram(program);
   for (unsigned i = 0; i < 2 * sizeof(sets) / sizeof(sets[0]); ++i) {
      GLfloat got[MOST] = {0};
      GLuint generated = 0, written = 0;
      const unsigned set = i / 2;
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
      p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_DYNAMIC_COPY);
      point_size((GLfloat)sets[set].size);
      line_width((GLfloat)sets[set].size);
      state_move_instances(sets[set].moved);
      if (i % 2)
         p_glEnable(GL_RASTERIZER_DISCARD);
      p_glBeginQuery(GL_PRIMITIVES_GENERATED, queries[0]);
      p_glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
      p_glBeginTransformFeedback(sets[set].mode);
      p_glDrawArraysInstanced(sets[set].mode, sets[set].first, sets[set].count, sets[set].instances);
      p_glEndTransformFeedback();
      p_glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
      p_glEndQuery(GL_PRIMITIVES_GENERATED);
      p_glDisable(GL_RASTERIZER_DISCARD);
      p_glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated);
      p_glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
      p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
      CHECK(!memcmp(got, sets[set].want, sizeof(got)), "draw state, captured, %s%s: %g %g %g %g %g %g", sets[set].name,
            i % 2 ? ", nothing drawn" : "", got[0], got[1], got[2], got[3], got[4], got[5]);
      const unsigned primitives = sets[set].written / sets[set].vertices;
      CHECK(generated == primitives && written == primitives,
            "draw state, captured, %s%s: %u primitives generated and %u written, not %u", sets[set].name,
            i % 2 ? ", nothing drawn" : "", generated, written, primitives);
   }
   state_move_instances(false);
   point_size(1);
   line_width(1);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glUseProgram(s->numbered);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteQueries(2, queries);
   p_glDeleteProgram(program);
}

/* Numbered shapes in every way a draw can name their vertices: with and without
 * indices, from the first vertex, a later one or a lower base vertex, and in one
 * or two instances that may move. The driver draws many of these another way
 * than it is asked to. Vertices that no draw should use are in a far corner. */
static void
shapes_of_draws(struct state_scene *s)
{
   enum { UNUSED = 3, VERTICES = 6, WIDTH = 3, FAR = 52 };
   enum { FROM_FIRST, FROM_LATER, FROM_LOWER, STARTS };
   static const struct {
      const char *name;
      GLenum mode;
      GLsizei count;
      GLfloat at[VERTICES][2];
      int inside[2][4]; /* pixels of the two primitives */
   } shapes[] = {
      {"points", GL_POINTS, 2, {{8.5f, 8.5f}, {20.5f, 8.5f}}, {{8, 8, 1, 1}, {20, 8, 1, 1}}},
      {"lines", GL_LINES, 4, {{4.25f, 8.5f}, {12.25f, 8.5f}, {16.25f, 8.5f}, {24.25f, 8.5f}},
       {{4, 7, 8, WIDTH}, {16, 7, 8, WIDTH}}},
      {"a line strip", GL_LINE_STRIP, 3, {{4.25f, 8.5f}, {12.25f, 8.5f}, {20.25f, 8.5f}},
       {{4, 7, 8, WIDTH}, {12, 7, 8, WIDTH}}},
      {"triangles", GL_TRIANGLES, 6, {{4, 4}, {14, 4}, {4, 14}, {16, 4}, {26, 4}, {16, 14}},
       {{5, 5, 3, 3}, {17, 5, 3, 3}}},
      {"a triangle strip", GL_TRIANGLE_STRIP, 4, {{4, 8}, {14, 4}, {14, 12}, {24, 8}}, {{10, 7, 3, 2}, {15, 7, 3, 2}}},
      {"a triangle fan", GL_TRIANGLE_FAN, 4, {{14, 4}, {4, 8}, {14, 12}, {24, 8}}, {{10, 7, 3, 2}, {15, 7, 3, 2}}},
   };
   static const char *const starts[STARTS] = {"", ", later", ", lower base"};
   static const GLfloat unused[UNUSED][2] = {{56.5f, 56.5f}, {62.5f, 56.5f}, {56.5f, 62.5f}};
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   point_size(WIDTH);
   line_width(WIDTH);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   for (unsigned i = 0; i < sizeof(shapes) / sizeof(shapes[0]) * 2 * STARTS * 4; ++i) {
      const unsigned shape = i / (2 * STARTS * 4), start = i / 4 % STARTS;
      const bool indexed = i / (4 * STARTS) % 2, moved = i % 4 > 1;
      const GLsizei count = shapes[shape].count, instances = 1 + i % 2;
      if (start == FROM_LOWER && !indexed)
         continue;
      const int first = start == FROM_LATER ? UNUSED : 0, lower = start == FROM_LOWER;
      GLfloat at[2 * UNUSED + VERTICES][2];
      GLushort indices[VERTICES];
      for (unsigned v = 0; v < sizeof(at) / sizeof(at[0]); ++v)
         memcpy(at[v], unused[v % UNUSED], sizeof(at[v]));
      /* Indices name the vertices from the last to the first. */
      for (int v = 0; v < count; ++v) {
         const int slot = indexed ? count - 1 - v : v;
         memcpy(at[first + slot], shapes[shape].at[v], sizeof(at[0]));
         indices[v] = (GLushort)(slot + lower);
      }
      state_positions(s, at, sizeof(at) / sizeof(at[0]));
      p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, count * (GLsizeiptr)sizeof(indices[0]), indices, GL_STREAM_DRAW);
      state_clear(s, STATE_ANY);
      state_expect(s, FAR, FAR, STATE_SIDE - FAR, STATE_SIDE - FAR, 0);
      for (GLsizei primitive = 0; primitive < 2 * instances; ++primitive) {
         const int *in = shapes[shape].inside[primitive % 2];
         const GLfloat *move = state_moves[moved ? primitive / 2 : 0];
         state_expect(s, in[0] + (int)move[0], in[1] + (int)move[1], in[2], in[3], (GLubyte)(1 + primitive % 2));
      }
      state_move_instances(moved);
      if (indexed)
         p_glDrawElementsInstancedBaseVertex(shapes[shape].mode, count, GL_UNSIGNED_SHORT, NULL, instances, first - lower);
      else
         p_glDrawArraysInstanced(shapes[shape].mode, first, count, instances);
      state_move_instances(false);
      char name[96];
      snprintf(name, sizeof(name), "%s%s%s, %s%s", shapes[shape].name, indexed ? ", indexed" : "", starts[start],
               instances > 1 ? "two instances" : "one instance", moved ? ", moved" : "");
      state_compare(s, name);
   }
   point_size(1);
   line_width(1);
}

/* An instance that is culled is captured like any other. */
static void
captured_culled_instances(struct state_scene *s)
{
   enum { MOST = 6 };
   static const GLfloat numbers[3][2] = {{0, 0}, {1, 0}, {2, 0}}, want[MOST] = {0, 1, 2, 10, 11, 12};
   static const char *const varying = "captured";
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   const GLuint program = link_program(
      "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
      "layout(location=0) in vec2 pos; layout(location=1) in vec2 move; out float captured;\n"
      "void main() { bool turned=move.y>0.0; captured=pos.x+(turned ? 10.0 : 0.0);\n"
      " vec2 at=vec2(pos.x==1.0 ? 0.5 : -0.5, pos.x==2.0 ? 0.5 : -0.5); gl_Position=vec4(turned ? at.yx : at,0,1); }",
      "#version 150\nout vec4 color; void main() { color=vec4(1); }", "captured culled instances");
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   GLuint buffer;
   p_glGenBuffers(1, &buffer);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
   state_positions(s, numbers, 3);
   p_glUseProgram(program);
   p_glEnable(GL_CULL_FACE);
   state_move_instances(true);
   for (unsigned points = 0; points < 2; ++points) {
      GLfloat got[MOST] = {0};
      p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_DYNAMIC_COPY);
      polygon_mode(GL_FRONT_AND_BACK, points ? GL_POINT : GL_FILL);
      p_glBeginTransformFeedback(GL_TRIANGLES);
      p_glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 2);
      p_glEndTransformFeedback();
      p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
      CHECK(!memcmp(got, want, sizeof(got)), "draw state, captured, a culled instance%s: %g %g %g %g %g %g",
            points ? " of points" : "", got[0], got[1], got[2], got[3], got[4], got[5]);
   }
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   state_move_instances(false);
   p_glDisable(GL_CULL_FACE);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glUseProgram(s->numbered);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteProgram(program);
}

/* Lines three pixels wide, and their numbers in each instance. */
static void
wide_lines(struct state_scene *s, unsigned instances)
{
   enum { LINES = 3, WIDTH = 3 };
   static const GLfloat ends[2 * LINES][2] = {{4.25f, 4.5f}, {28.25f, 4.5f}, {32.25f, 4.5f},
                                              {56.25f, 4.5f}, {4.25f, 12.5f}, {28.25f, 12.5f}};
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   state_positions(s, ends, 2 * LINES);
   state_clear(s, 0);
   for (unsigned i = 0; i < instances * LINES; ++i) {
      const GLfloat *at = ends[2 * (i % LINES)], *move = state_moves[i / LINES];
      state_expect(s, (int)(at[0] + move[0]), (int)(at[1] + move[1]) - 1, 24, WIDTH, (GLubyte)(1 + i % LINES));
   }
   state_move_instances(instances > 1);
   line_width(WIDTH);
   p_glDrawArraysInstanced(GL_LINES, 0, 2 * LINES, (GLsizei)instances);
   line_width(1);
   state_move_instances(false);
   state_compare(s, instances > 1 ? "wide lines of instances" : "wide lines");
}

/* Not in the core headers. */
enum { STATE_LINE_STIPPLE = 0x0B24 };

static void
state_stipple(GLint repeat, GLushort pattern)
{
   void (*line_stipple)(GLint, GLushort) = (void (*)(GLint, GLushort))wink_get_proc_address("glLineStipple");
   if (repeat)
      line_stipple(repeat, pattern);
   if (repeat)
      p_glEnable(STATE_LINE_STIPPLE);
   else
      p_glDisable(STATE_LINE_STIPPLE);
}

/* Whether the pattern has the pixel this many pixels into a line. */
static bool
stipple_has(int along, int repeat, GLushort pattern)
{
   return pattern >> (along / repeat % 16) & 1;
}

/* Each bit of a stipple counts for as many pixels as the program asks for. */
static void
stipple_repeats(struct state_scene *s)
{
   static const GLfloat ends[2][2] = {{4.25f, 8.5f}, {60.25f, 8.5f}};
   static const int repeats[] = {1, 2, 5, 256};
   state_positions(s, ends, 2);
   for (unsigned i = 0; i < sizeof(repeats) / sizeof(repeats[0]); ++i) {
      char what[40];
      snprintf(what, sizeof(what), "stipple with each bit %d times", repeats[i]);
      state_clear(s, 0);
      for (int x = 4; x < 60; ++x)
         state_expect(s, x, 8, 1, 1, stipple_has(x - 4, repeats[i], 0x5335));
      state_stipple(repeats[i], 0x5335);
      p_glDrawArrays(GL_LINES, 0, 2);
      state_stipple(0, 0);
      state_compare(s, what);
   }
}

/* The pixels of a stippled diagonal, which another line may go on with. */
static void
expect_stippled_diagonal(struct state_scene *s, int from, int next, int to, int repeat, bool strip)
{
   for (int x = from; x < to; ++x)
      if (stipple_has(x - from, repeat, 0x5555))
         state_expect(s, x, x, 1, 1, (GLubyte)(strip && x >= next ? 2 : 1));
}

/* A stipple counts the pixels of a line's longer axis, and through a strip. */
static void
stipple_along_diagonal(struct state_scene *s)
{
   enum { REPEAT = 4 };
   static const GLfloat ends[3][2] = {{4.25f, 4.25f}, {24.25f, 24.25f}, {60.25f, 60.25f}};
   static const GLushort whole[2] = {0, 2};
   state_positions(s, ends, 3);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(whole), whole, GL_STATIC_DRAW);
   for (unsigned strip = 0; strip < 2; ++strip) {
      state_clear(s, 0);
      expect_stippled_diagonal(s, 4, 24, 60, REPEAT, strip);
      state_stipple(REPEAT, 0x5555);
      if (strip)
         p_glDrawArrays(GL_LINE_STRIP, 0, 3);
      else
         p_glDrawElements(GL_LINES, 2, GL_UNSIGNED_SHORT, NULL);
      state_stipple(0, 0);
      state_compare(s, strip ? "stipple along a diagonal strip" : "stipple along a diagonal");
   }
}

/* Loops know which draw of several they belong to, and where it starts. */
static void
loop_parameters(struct state_scene *s)
{
   enum { CORNERS = 4, LOOPS = 2 };
   static const GLfloat corners[LOOPS * CORNERS][2] = {
      {4.5f, 4.5f}, {24.5f, 4.5f}, {24.5f, 24.5f}, {4.5f, 24.5f},
      {36.5f, 4.5f}, {56.5f, 4.5f}, {56.5f, 24.5f}, {36.5f, 24.5f}};
   static const GLushort indices[CORNERS] = {0, 1, 2, 3};
   static const GLsizei counts[LOOPS] = {CORNERS, CORNERS};
   static const GLint firsts[LOOPS] = {0, CORNERS};
   static const void *const offsets[LOOPS] = {NULL, NULL};
   static const struct { const char *name, *value; GLubyte want[LOOPS]; } sets[] = {
      {"base vertex", "gl_BaseVertexARB", {1, 1 + CORNERS}}, {"draw number", "gl_DrawIDARB", {1, 2}}};
   void (*multi_draw)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei, const GLint *) =
      (void (*)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei, const GLint *))
         wink_get_proc_address("glMultiDrawElementsBaseVertex");
   state_positions(s, corners, LOOPS * CORNERS);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
   for (unsigned i = 0; i < 2 * sizeof(sets) / sizeof(sets[0]); ++i) {
      char vertex[512], what[80];
      snprintf(vertex, sizeof(vertex),
               "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
               "#extension GL_ARB_shader_draw_parameters : require\n"
               "layout(location=0) in vec2 pos; out float value;\n"
               "void main() { value=float(%s+1)/255.0; gl_Position=vec4(pos/32.0-1.0,0,1); }", sets[i / 2].value);
      const GLuint program = link_program(
         vertex, "#version 150\nin float value; out vec4 color; void main() { color=vec4(value); }", "loop parameters");
      p_glUseProgram(program);
      state_clear(s, STATE_ANY);
      for (unsigned loop = 0; loop < LOOPS; ++loop)
         state_expect(s, (int)corners[loop * CORNERS][0], 14, 1, 1, sets[i / 2].want[loop]);
      /* The first bit lasts the whole way round, and is not the whole pattern. */
      if (i % 2)
         state_stipple(256, 1);
      if (i / 2)
         p_glMultiDrawArrays(GL_LINE_LOOP, firsts, counts, LOOPS);
      else
         multi_draw(GL_LINE_LOOP, counts, GL_UNSIGNED_SHORT, offsets, LOOPS, firsts);
      state_stipple(0, 0);
      snprintf(what, sizeof(what), "%s of %sloops", sets[i / 2].name, i % 2 ? "stippled " : "");
      state_compare(s, what);
      p_glDeleteProgram(program);
   }
   p_glUseProgram(s->numbered);
}

/* A loop with nothing in it draws nothing and leaves later draws alone. */
static void
empty_loops(struct state_scene *s)
{
   enum { RESTART = 0xffff };
   static const GLfloat whole[3][2] = {{0, 0}, {128, 0}, {0, 128}};
   static const GLushort nothing[2] = {RESTART, RESTART};
   static const GLsizei counts[2] = {2, 0};
   static const void *const offsets[2] = {NULL, NULL};
   void (*restart_index)(GLuint) = (void (*)(GLuint))wink_get_proc_address("glPrimitiveRestartIndex");
   void (*multi_draw)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei) =
      (void (*)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei))
         wink_get_proc_address("glMultiDrawElements");
   state_positions(s, whole, 3);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->indices);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(nothing), nothing, GL_STATIC_DRAW);
   restart_index(RESTART);
   p_glEnable(GL_PRIMITIVE_RESTART);
   state_stipple(1, 0xaaaa);
   for (unsigned several = 0; several < 2; ++several) {
      state_clear(s, 0);
      if (several)
         multi_draw(GL_LINE_LOOP, counts, GL_UNSIGNED_SHORT, offsets, 2);
      else
         p_glDrawElements(GL_LINE_LOOP, 2, GL_UNSIGNED_SHORT, NULL);
      state_compare(s, several ? "empty loops of several draws" : "an empty loop");
   }
   state_stipple(0, 0);
   p_glDisable(GL_PRIMITIVE_RESTART);
   state_clear(s, 1);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   state_compare(s, "a triangle after empty loops");
}

/* A square target to draw to, empty. */
static void
culled_target(int side, GLuint *target, GLuint *texture)
{
   p_glGenTextures(1, texture);
   p_glBindTexture(GL_TEXTURE_2D, *texture);
   p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, side, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   p_glGenFramebuffers(1, target);
   p_glBindFramebuffer(GL_FRAMEBUFFER, *target);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *texture, 0);
   p_glViewport(0, 0, side, side);
   p_glClearColor(0, 0, 0, 0);
   p_glClear(GL_COLOR_BUFFER_BIT);
}

/* A primitive whose instance is culled still runs its vertex shader, and one
 * that gl_CullDistance drops is still counted and captured. The first is a
 * triangle drawn as points, the second one with an attribute for each instance.
 * And what the distance keeps is drawn, also where it starts later. */
static void
culled_draws(void)
{
   enum { VERTICES = 6, SIDE = 8 };
   static const char *const vertex =
      "#version 430 core\n#extension GL_ARB_cull_distance : require\n"
      "layout(location=0) in float n; layout(location=1) in float instance; out float captured; uniform int wanted;\n"
      "layout(std430,binding=0) buffer Stored { uint stored[]; };\n"
      "void main() { int corner=int(n)%%3; vec2 at=vec2(corner==1 ? 0.5 : -0.5, corner==2 ? 0.5 : -0.5);\n"
      " captured=n; gl_Position=vec4(instance>0.0 ? at.yx : at,0,1);\n%s }";
   static const char *const fragment =
      "#version 430 core\nout vec4 color; void main() { color=vec4(float(gl_PrimitiveID+1)/255.0); }";
   static const char *const varying = "captured";
   static const GLfloat numbers[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
   char source[900];
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   snprintf(source, sizeof(source), vertex, " stored[int(instance)*3+corner]=uint(instance)*10u+uint(n)+1u;");
   const GLuint stores = link_program(source, fragment, "stores of culled instances");
   snprintf(source, sizeof(source), vertex, " gl_CullDistance[0]=n>=float(wanted) && instance==0.0 ? 1.0 : -1.0;");
   const GLuint drops = link_program(source, fragment, "dropped triangles");
   p_glTransformFeedbackVaryings(drops, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(drops);
   GLuint vao, buffers[3], queries[2], target, texture, stored[VERTICES] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(3, buffers);
   p_glGenQueries(2, queries);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(numbers), numbers, GL_STATIC_DRAW);
   for (GLuint i = 0; i < 2; ++i) {
      p_glVertexAttribPointer(i, 1, GL_FLOAT, GL_FALSE, 0, NULL);
      p_glVertexAttribDivisor(i, i);
      p_glEnableVertexAttribArray(i);
   }
   culled_target(SIDE, &target, &texture);

   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffers[1]);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(stored), stored, GL_DYNAMIC_COPY);
   p_glUseProgram(stores);
   p_glEnable(GL_CULL_FACE);
   polygon_mode(GL_FRONT_AND_BACK, GL_POINT);
   p_glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 2);
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   p_glDisable(GL_CULL_FACE);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(stored), stored);
   for (unsigned i = 0; i < VERTICES; ++i)
      CHECK(stored[i] == i / 3 * 10 + i % 3 + 1, "a culled instance: vertex %u of instance %u stored %u", i % 3, i / 3,
            stored[i]);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);

   p_glUseProgram(drops);
   p_glUniform1i(p_glGetUniformLocation(drops, "wanted"), VERTICES);
   p_glEnable(GL_RASTERIZER_DISCARD);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]);
   for (unsigned captures = 0; captures < 2; ++captures) {
      GLfloat got[3] = {0};
      GLuint generated = 0, written = 0;
      p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_DYNAMIC_COPY);
      p_glBeginQuery(GL_PRIMITIVES_GENERATED, queries[0]);
      p_glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
      if (captures)
         p_glBeginTransformFeedback(GL_TRIANGLES);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      if (captures)
         p_glEndTransformFeedback();
      p_glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
      p_glEndQuery(GL_PRIMITIVES_GENERATED);
      p_glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated);
      p_glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
      p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
      CHECK(generated == 1 && written == captures, "a dropped triangle%s: %u generated and %u written",
            captures ? ", captured" : "", generated, written);
      CHECK(!captures || (got[0] == 0 && got[1] == 1 && got[2] == 2), "a dropped triangle: captured %g %g %g", got[0],
            got[1], got[2]);
   }
   p_glDisable(GL_RASTERIZER_DISCARD);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);

   /* The driver numbers it in a copy, and vertices 0 to 2 would be dropped. It
    * drops nothing with an attribute for each instance. */
   GLubyte px[4] = {0};
   p_glDisableVertexAttribArray(1);
   p_glClearColor(0, 0, 0, 0);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glUniform1i(p_glGetUniformLocation(drops, "wanted"), 3);
   p_glDrawArrays(GL_TRIANGLES, 3, 3);
   p_glReadPixels(SIDE / 2 - 1, SIDE / 2 - 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(px[0] == 1, "a kept triangle that starts later: %u and not 1", px[0]);

   /* The corners as wide points: all of them, then without the first. */
   static const GLint pixels[3][2] = {{1, 1}, {5, 1}, {1, 5}};
   point_size(3);
   for (unsigned dropped = 0; dropped < 2; ++dropped) {
      p_glUniform1i(p_glGetUniformLocation(drops, "wanted"), 3 + dropped);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArrays(GL_POINTS, 3, 3);
      for (unsigned i = 0; i < 3; ++i) {
         p_glReadPixels(pixels[i][0], pixels[i][1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
         CHECK((px[0] != 0) == (i >= dropped), "wide point %u with %u dropped: %u", i, dropped, px[0]);
         CHECK(dropped || px[0] == i + 1, "wide point %u has number %u", i, px[0]);
      }
   }
   point_size(1);

   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(1, &target);
   p_glDeleteTextures(1, &texture);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteQueries(2, queries);
   p_glDeleteBuffers(3, buffers);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(stores);
   p_glDeleteProgram(drops);
}

/* An indexed draw that gl_CullDistance may drop is counted and captured all the
 * same when its triangles are numbered. The driver draws the dropped one while
 * something records it, and gives both kept ones the same number, so only that
 * the kept ones are drawn is looked at. */
static void
recorded_culled_draws(void)
{
   enum { SIDE = 32, FIRST = 3, MOST = 6 };
   static const GLfloat numbers[FIRST + MOST] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
   static const GLushort indices[MOST] = {3, 4, 5, 6, 7, 8};
   static const char *const varying = "captured";
   const GLuint program = link_program(
      "#version 430 core\n#extension GL_ARB_cull_distance : require\n"
      "layout(location=0) in float n; out float captured; uniform bool dropped;\n"
      "void main() { int corner=int(n)%3; captured=float(corner);\n"
      " gl_Position=vec4(n<6.0 ? -0.9 : 0.1,-0.5,0,1)+vec4(corner==1 ? 0.8 : 0.0,corner==2 ? 0.8 : 0.0,0,0);\n"
      " gl_CullDistance[0]=dropped ? 2.5-n : 1.0; }",
      "#version 430 core\nout vec4 color; void main() { color=vec4(float(gl_PrimitiveID+1)/255.0); }",
      "recorded culled draws");
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   GLuint vao, buffers[3], queries[2], target, texture;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(3, buffers);
   p_glGenQueries(2, queries);
   p_glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(numbers), numbers, GL_STATIC_DRAW);
   p_glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(0);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
   p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
   culled_target(SIDE, &target, &texture);
   p_glUseProgram(program);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]);
   for (unsigned i = 0; i < 8; ++i) {
      const bool dropped = i & 1, captures = i & 2, drawn = i & 4;
      const GLuint triangles = dropped ? 1 : 2;
      GLfloat got[MOST] = {0};
      GLuint generated = 0, written = 0;
      GLubyte left[4] = {0}, right[4] = {0};
      char what[80];
      snprintf(what, sizeof(what), "recorded, %s triangles%s%s", dropped ? "dropped" : "kept",
               captures ? ", captured" : "", drawn ? "" : ", nothing drawn");
      p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_DYNAMIC_COPY);
      p_glUniform1i(p_glGetUniformLocation(program, "dropped"), dropped);
      p_glClear(GL_COLOR_BUFFER_BIT);
      if (!drawn)
         p_glEnable(GL_RASTERIZER_DISCARD);
      p_glBeginQuery(GL_PRIMITIVES_GENERATED, queries[0]);
      p_glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
      if (captures)
         p_glBeginTransformFeedback(GL_TRIANGLES);
      p_glDrawElements(GL_TRIANGLES, (GLsizei)triangles * 3, GL_UNSIGNED_SHORT, NULL);
      if (captures)
         p_glEndTransformFeedback();
      p_glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
      p_glEndQuery(GL_PRIMITIVES_GENERATED);
      p_glDisable(GL_RASTERIZER_DISCARD);
      p_glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated);
      p_glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
      p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
      p_glReadPixels(4, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
      p_glReadPixels(20, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);
      CHECK(generated == triangles && written == (captures ? triangles : 0), "%s: %u generated and %u written", what,
            generated, written);
      const unsigned last = triangles * 3 - 3;
      CHECK(!captures || (got[last] == 0 && got[last + 1] == 1 && got[last + 2] == 2), "%s: captured %g %g %g", what,
            got[last], got[last + 1], got[last + 2]);
      CHECK(dropped || !drawn || (left[0] && right[0]), "%s: drew %u and %u", what, left[0], right[0]);
   }
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(1, &target);
   p_glDeleteTextures(1, &texture);
   p_glDeleteQueries(2, queries);
   p_glDeleteBuffers(3, buffers);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(program);
}

/* The points of instances are where gl_VertexID puts them when a shader writes
 * gl_CullDistance too, which drops none of them here. */
static void
culled_point_instances(void)
{
   enum { SIDE = 32, ROW = 8 };
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   const GLuint program = link_program(
      "#version 430 core\n#extension GL_ARB_cull_distance : require\n"
      "void main() { gl_Position=vec4((4.5+float(gl_VertexID)*4.0)/16.0-1.0,8.5/16.0-1.0,0,1);\n"
      " gl_PointSize=1.0; gl_CullDistance[0]=1.0; }",
      "#version 430 core\nout vec4 color; void main() { color=vec4(1); }", "culled point instances");
   GLuint vao, target, texture;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   culled_target(SIDE, &target, &texture);
   p_glUseProgram(program);
   for (unsigned written = 0; written < 2; ++written) {
      GLubyte px[SIDE][4];
      point_size(3);
      if (written)
         p_glEnable(GL_PROGRAM_POINT_SIZE);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glDrawArraysInstanced(GL_POINTS, 3, 2, 2);
      p_glDisable(GL_PROGRAM_POINT_SIZE);
      point_size(1);
      p_glReadPixels(0, ROW, SIDE, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(!px[4][0] && !px[8][0] && px[16][0] && px[20][0], "points of instances with a cull distance%s: %u %u %u %u",
            written ? ", written size" : "", px[4][0], px[8][0], px[16][0], px[20][0]);
   }
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(1, &target);
   p_glDeleteTextures(1, &texture);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(program);
}

/* The shaders before and after a geometry shader store once for what they run
 * for, also where its triangle is cut and drawn as edges or corners. A clear
 * in the queries counts for nothing. */
static void
unfilled_stores(void)
{
   enum { SIDE = 64 };
   static const struct { GLenum mode, cull; GLuint samples; const char *name; } draws[] = {
      {GL_FILL, GL_NONE, 0, "a filled triangle"},
      {GL_POINT, GL_NONE, 4, "corners"},
      {GL_LINE, GL_NONE, 0, "edges"},
      {GL_POINT, GL_BACK, 4, "corners in front"},
      {GL_POINT, GL_FRONT, 0, "culled corners"},
   };
   static const GLenum targets[2] = {GL_PRIMITIVES_GENERATED, GL_SAMPLES_PASSED};
   const GLuint program = link_gs_program(
      "#version 430 core\nlayout(std430,binding=0) buffer Vertices { uint vertices; };\n"
      "void main() { atomicAdd(vertices,1u); gl_Position=vec4(vec2(8.5+16.0*float(gl_VertexID==1),4.5+16.0*float(gl_VertexID==2))"
      "/32.0-1.0,0,1); }",
      "#version 430 core\nlayout(triangles) in; layout(triangle_strip, max_vertices=4) out;\n"
      "void main() { for (int i=0; i<3; ++i) { gl_Position=gl_in[i].gl_Position; gl_ClipDistance[0]=i==1 ? -1.0 : 1.0;"
      " EmitVertex(); } }",
      "#version 430 core\nlayout(std430,binding=1) buffer Fragments { uint fragments; }; out vec4 color;\n"
      "void main() { atomicAdd(fragments,1u); color=vec4(1); }", "unfilled stores");
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   GLuint vao, target, texture, buffers[2], queries[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(2, buffers);
   p_glGenQueries(2, queries);
   culled_target(SIDE, &target, &texture);
   p_glUseProgram(program);
   p_glEnable(GL_CLIP_DISTANCE0);
   bool exact = true;
   for (unsigned draw = 0; draw < sizeof(draws) / sizeof(draws[0]); ++draw) {
      GLuint stored[2] = {0}, counted[2] = {0};
      for (unsigned i = 0; i < 2; ++i) {
         p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
         p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(stored[i]), &stored[i], GL_DYNAMIC_COPY);
         p_glBeginQuery(targets[i], queries[i]);
      }
      p_glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      polygon_mode(GL_FRONT_AND_BACK, draws[draw].mode);
      if (draws[draw].cull) {
         p_glEnable(GL_CULL_FACE);
         p_glCullFace(draws[draw].cull);
      }
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glDisable(GL_CULL_FACE);
      p_glCullFace(GL_BACK);
      p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
      for (unsigned i = 0; i < 2; ++i) {
         p_glEndQuery(targets[i]);
         p_glGetQueryObjectuiv(queries[i], GL_QUERY_RESULT, &counted[i]);
         p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
         p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(stored[i]), &stored[i]);
      }
      const GLenum mode = draws[draw].mode;
      const bool fits = mode == GL_POINT ? stored[1] == draws[draw].samples : stored[1] > 0;
      CHECK(stored[0] == 3 && counted[0] == 1, "unfilled stores, %s: %u vertices, %u triangles", draws[draw].name, stored[0],
            counted[0]);
      /* This one only shows how samples are counted. SwiftShader counts those that the plane cuts away too. */
      if (mode == GL_FILL)
         exact = counted[1] != 1;
      CHECK(fits && count_agrees(counted[1], stored[1], exact && mode != GL_FILL),
            "unfilled stores, %s: %u fragments, %u samples", draws[draw].name, stored[1], counted[1]);
   }
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   p_glDisable(GL_CLIP_DISTANCE0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   for (unsigned i = 0; i < 2; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(1, &target);
   p_glDeleteTextures(1, &texture);
   p_glDeleteQueries(2, queries);
   p_glDeleteBuffers(2, buffers);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(program);
}

/* A vertex shader's stores happen for wide lines of instances as well. */
static void
wide_line_stores(void)
{
   enum { VERTICES = 2 };
   const GLuint program = link_program(
      "#version 430 core\nlayout(std430,binding=0) buffer Stored { uint stored[]; };\n"
      "void main() { stored[gl_VertexID]=uint(gl_VertexID)+7u; gl_Position=vec4(float(gl_VertexID)-0.5,0,0,1); }",
      "#version 430 core\nout vec4 color; void main() { color=vec4(1); }", "wide line stores");
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   GLuint vao, buffer, stored[VERTICES] = {0};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenBuffers(1, &buffer);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(stored), stored, GL_DYNAMIC_COPY);
   p_glUseProgram(program);
   line_width(3);
   p_glDrawArraysInstanced(GL_LINES, 0, VERTICES, 2);
   line_width(1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(stored), stored);
   CHECK(stored[0] == 7 && stored[1] == 8, "wide lines of instances: stored %u and %u, not 7 and 8", stored[0],
         stored[1]);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteVertexArrays(1, &vao);
   p_glDeleteProgram(program);
}

/* The inside, an edge and a corner of a triangle, this far to the right. */
static void
expect_unfilled_face(struct state_scene *s, int x, GLenum mode, bool culled)
{
   state_expect(s, x + 12, 8, 1, 1, !culled && mode == GL_FILL);
   if (mode != GL_FILL)
      state_expect(s, x + 16, 4, 1, 1, !culled && mode == GL_LINE);
   if (mode == GL_POINT)
      state_expect(s, x + 8, 4, 1, 1, !culled);
}

/* Polygon mode and culling belong to the triangles a geometry shader puts
 * out. This one puts out the triangle it takes, and then a copy turned to its
 * other face, half the target to the right. */
static void
unfilled_geometry(struct state_scene *s)
{
   static const GLfloat corners[3][2] = {{8.5f, 4.5f}, {24.5f, 4.5f}, {8.5f, 20.5f}};
   static const struct { GLenum front, back, cull; const char *name; } sets[] = {
      {GL_LINE, GL_LINE, GL_NONE, "edges of a geometry shader's triangles"},
      {GL_POINT, GL_POINT, GL_NONE, "corners of a geometry shader's triangles"},
      {GL_FILL, GL_LINE, GL_NONE, "edges of a geometry shader's back faces"},
      {GL_LINE, GL_POINT, GL_NONE, "edges and corners of a geometry shader's faces"},
      {GL_LINE, GL_LINE, GL_BACK, "edges of a geometry shader's culled triangles"},
      {GL_POINT, GL_POINT, GL_FRONT, "corners of a geometry shader's culled triangles"},
   };
   static const char *const fragment = "#version 150\nout vec4 color; void main() { color=vec4(1.0/255.0); }";
   const GLuint faces = link_gs_program(
      state_vertex,
      "#version 150\nlayout(triangles) in; layout(triangle_strip, max_vertices=6) out;\n"
      "void main() {\n"
      "  for (int i=0; i<3; ++i) { gl_Position=gl_in[i].gl_Position; EmitVertex(); }\n"
      "  EndPrimitive();\n"
      "  for (int i=2; i>=0; --i) { gl_Position=gl_in[i].gl_Position+vec4(1,0,0,0); EmitVertex(); }\n"
      "}", fragment, "unfilled geometry");
   const GLuint edge = link_gs_program(
      state_vertex,
      "#version 150\nlayout(triangles) in; layout(line_strip, max_vertices=2) out;\n"
      "void main() { for (int i=0; i<2; ++i) { gl_Position=gl_in[i].gl_Position; EmitVertex(); } }",
      fragment, "unfilled geometry lines");
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   state_positions(s, corners, 3);
   p_glUseProgram(faces);
   for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); ++i) {
      state_clear(s, STATE_ANY);
      expect_unfilled_face(s, 0, sets[i].front, sets[i].cull == GL_FRONT);
      expect_unfilled_face(s, STATE_SIDE / 2, sets[i].back, sets[i].cull == GL_BACK);
      polygon_mode(GL_FRONT, sets[i].front);
      polygon_mode(GL_BACK, sets[i].back);
      if (sets[i].cull) {
         p_glEnable(GL_CULL_FACE);
         p_glCullFace(sets[i].cull);
      }
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glDisable(GL_CULL_FACE);
      p_glCullFace(GL_BACK);
      state_compare(s, sets[i].name);
   }
   /* Lines that come out have no polygon mode. */
   state_clear(s, STATE_ANY);
   state_expect(s, 16, 4, 1, 1, 1);
   state_expect(s, 8, 12, 1, 1, 0);
   polygon_mode(GL_FRONT_AND_BACK, GL_POINT);
   p_glUseProgram(edge);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   state_compare(s, "a geometry shader's lines from triangles");
   p_glUseProgram(s->numbered);
   p_glDeleteProgram(faces);
   p_glDeleteProgram(edge);
}

/* A program of one stage. */
static GLuint
stage_program(GLenum stage, const char *source, const char *label)
{
   GLuint (*create)(GLenum, GLsizei, const char *const *) =
      (GLuint (*)(GLenum, GLsizei, const char *const *))wink_get_proc_address("glCreateShaderProgramv");
   const GLuint program = create(stage, 1, &source);
   GLint linked = 0;
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   if (!linked) {
      char log[512] = "";
      p_glGetProgramInfoLog(program, sizeof(log), NULL, log);
      note("FAIL %s: stage 0x%x: %s", label, stage, log);
      ++failures;
   }
   return program;
}

enum { FLAT_TRIANGLE = 3, FLAT_CHECKS = 5, FLAT_NUMBER = 20, FLAT_STEP = 10, FLAT_UNREAD = 1, FLAT_EMPTY = -1 };

enum flat_source { FLAT_LINKED, FLAT_PIPELINE, FLAT_VERTEX, FLAT_SOURCES };

/* What goes on besides the picture: a count of primitives, and also a capture. */
enum flat_record { FLAT_PLAIN, FLAT_COUNTED, FLAT_CAPTURED };

/* The plane goes through the middle of column 16. */
#define FLAT_CUT "gl_ClipDistance[0]=16.5/32.0-mod(gl_Position.x+1.0,1.0);"
#define FLAT_INSIDE "gl_ClipDistance[0]=1.0;"
#define FLAT_OUTSIDE "gl_ClipDistance[0]=-1.0;"
#define FLAT_DROPPED "gl_CullDistance[0]=-1.0;"
#define FLAT_KEPT "gl_CullDistance[0]=i==1 ? 1.0 : -1.0;"

/* What a geometry shader makes of a triangle, and the vertices that the pixels
 * take their numbers from under GL_FIRST_VERTEX_CONVENTION and
 * GL_LAST_VERTEX_CONVENTION, or FLAT_EMPTY where nothing is. The shader could
 * put out one vertex more. */
struct flat_case {
   const char *name, *out;
   int vertices;
   GLenum front, back;
   GLfloat size;
   const char *distance;
   enum flat_record record;
   bool unread;
   struct {
      int x, y, first, last;
   } checks[FLAT_CHECKS];
   /* What a triangle that comes in puts on the target where something is captured, 0 if that is not checked. */
   int samples;
};

#define FLAT_EDGES {{16, 4, 0, 2}, {16, 12, 0, 2}, {8, 12, 0, 2}}
#define FLAT_CORNERS {{8, 4, 0, 2}, {24, 4, 0, 2}, {8, 20, 0, 2}, {16, 4, FLAT_EMPTY, FLAT_EMPTY}}
#define FLAT_CUT_EDGES {{12, 4, 0, 2}, {16, 8, 0, 2}, {8, 12, 0, 2}, {20, 4, FLAT_EMPTY, FLAT_EMPTY}}
#define FLAT_CUT_CORNERS {{8, 4, 0, 2}, {8, 20, 0, 2}, {16, 4, 0, 2}, {16, 12, 0, 2}, {24, 4, FLAT_EMPTY, FLAT_EMPTY}}
#define FLAT_NO_EDGES {{16, 4, FLAT_EMPTY, FLAT_EMPTY}, {16, 12, FLAT_EMPTY, FLAT_EMPTY}, {8, 12, FLAT_EMPTY, FLAT_EMPTY}}
#define FLAT_NO_CORNERS {{8, 4, FLAT_EMPTY, FLAT_EMPTY}, {24, 4, FLAT_EMPTY, FLAT_EMPTY}, {8, 20, FLAT_EMPTY, FLAT_EMPTY}}

static const struct flat_case flat_cases[] = {
   {"triangles", "triangle_strip", FLAT_TRIANGLE, GL_FILL, GL_FILL, 1, NULL, FLAT_PLAIN, false, {{12, 8, 0, 2}}},
   {"triangles, unread", "triangle_strip", FLAT_TRIANGLE, GL_FILL, GL_FILL, 1, NULL, FLAT_PLAIN, true, {{12, 8, 0, 0}}},
   {"strips", "triangle_strip", 4, GL_FILL, GL_FILL, 1, NULL, FLAT_PLAIN, false, {{12, 8, 0, 2}, {20, 16, 1, 3}}},
   {"wide lines", "line_strip", 2, GL_FILL, GL_FILL, 3, NULL, FLAT_PLAIN, false, {{16, 5, 0, 1}}},
   {"wide points", "points", 1, GL_FILL, GL_FILL, 3, NULL, FLAT_PLAIN, false, {{9, 5, 0, 0}}},
   {"edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, NULL, FLAT_PLAIN, false, FLAT_EDGES},
   {"wide edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 3, NULL, FLAT_PLAIN, false,
    {{16, 5, 0, 2}, {16, 13, 0, 2}, {9, 12, 0, 2}}},
   {"corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, NULL, FLAT_PLAIN, false, FLAT_CORNERS},
   {"wide corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 3, NULL, FLAT_PLAIN, false,
    {{9, 5, 0, 2}, {25, 5, 0, 2}, {9, 21, 0, 2}}},
   {"edges of the front", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_FILL, 1, NULL, FLAT_PLAIN, false, FLAT_EDGES},
   {"corners of the front", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_FILL, 1, NULL, FLAT_PLAIN, false, FLAT_CORNERS},
   {"fronts with edges behind", "triangle_strip", FLAT_TRIANGLE, GL_FILL, GL_LINE, 1, NULL, FLAT_PLAIN, false, {{12, 8, 0, 2}}},
   {"cut edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_CUT, FLAT_PLAIN, false, FLAT_CUT_EDGES},
   {"cut corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_CUT, FLAT_PLAIN, false, FLAT_CUT_CORNERS},
   {"wide cut corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 3, FLAT_CUT, FLAT_PLAIN, false,
    {{9, 5, 0, 2}, {9, 21, 0, 2}, {17, 5, 0, 2}, {17, 13, 0, 2}, {25, 5, FLAT_EMPTY, FLAT_EMPTY}}},
   {"edges inside a plane", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_INSIDE, FLAT_PLAIN, false, FLAT_EDGES},
   {"corners inside a plane", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_INSIDE, FLAT_PLAIN, false, FLAT_CORNERS},
   {"edges outside a plane", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_OUTSIDE, FLAT_PLAIN, false, FLAT_NO_EDGES},
   {"corners outside a plane", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_OUTSIDE, FLAT_PLAIN, false,
    FLAT_NO_CORNERS},
   {"dropped edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_DROPPED, FLAT_PLAIN, false, FLAT_NO_EDGES},
   {"dropped corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_DROPPED, FLAT_PLAIN, false, FLAT_NO_CORNERS},
   {"kept edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_KEPT, FLAT_PLAIN, false, FLAT_EDGES},
   {"kept corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_KEPT, FLAT_PLAIN, false, FLAT_CORNERS},
   {"counted edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, NULL, FLAT_COUNTED, false, FLAT_EDGES},
   {"counted corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, NULL, FLAT_COUNTED, false, FLAT_CORNERS},
   {"captured edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, NULL, FLAT_CAPTURED, false, FLAT_EDGES},
   {"captured corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, NULL, FLAT_CAPTURED, false, FLAT_CORNERS},
   {"captured cut edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_CUT, FLAT_CAPTURED, false, FLAT_CUT_EDGES},
   {"captured cut corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_CUT, FLAT_CAPTURED, false,
    FLAT_CUT_CORNERS},
   {"captured dropped edges", "triangle_strip", FLAT_TRIANGLE, GL_LINE, GL_LINE, 1, FLAT_DROPPED, FLAT_CAPTURED, false,
    FLAT_NO_EDGES},
   {"captured outside corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, FLAT_OUTSIDE, FLAT_CAPTURED, false,
    FLAT_NO_CORNERS},
   /* The plane goes through the second vertex. */
   {"captured touched corners", "triangle_strip", FLAT_TRIANGLE, GL_POINT, GL_POINT, 1, "gl_ClipDistance[0]=float(i-1);",
    FLAT_CAPTURED, false, {{8, 4, FLAT_EMPTY, FLAT_EMPTY}, {24, 4, 0, 2}, {8, 20, 0, 2}, {8, 12, 0, 2}}, 4},
   {"captured strip corners", "triangle_strip", 4, GL_POINT, GL_FILL, 1, FLAT_INSIDE, FLAT_CAPTURED, false,
    {{8, 4, 0, 2}, {24, 4, 1, 3}, {8, 20, 1, 3}, {24, 20, 1, 3}}, 6},
   {"captured wide strip corners", "triangle_strip", 4, GL_POINT, GL_FILL, 3, FLAT_INSIDE, FLAT_CAPTURED, false,
    {{9, 5, 0, 2}, {25, 5, 1, 3}, {9, 21, 1, 3}, {25, 21, 1, 3}}, 54},
};

static bool
flat_case_drops(const struct flat_case *c)
{
   return c->distance && strstr(c->distance, "gl_CullDistance");
}

/* Whether a case can be made with these shaders. A pipeline would need another
 * way to name what is captured, and the draws of a vertex shader that
 * something records or gl_CullDistance drops have checks of their own.
 *
 * Without a geometry shader, corners and the edges of only one face do not
 * take the value of the provoking vertex, and edges outside a plane are
 * drawn. */
static bool
flat_case_applies(const struct flat_case *c, enum flat_source source)
{
   switch (source) {
   case FLAT_PIPELINE: return c->record != FLAT_CAPTURED;
   case FLAT_VERTEX:
      if (c->front == GL_POINT || (c->front == GL_LINE && c->back == GL_FILL) ||
          (c->distance && !strcmp(c->distance, FLAT_OUTSIDE)))
         return false;
      return c->vertices == FLAT_TRIANGLE && !c->unread && !c->record && !flat_case_drops(c);
   default:            return true;
   }
}

struct flat_programs {
   GLuint pipeline, programs[3];
};

struct flat_texts {
   char vertex[900], geometry[1200], fragment[500];
};

#define FLAT_HEADER \
   "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n" \
   "#extension GL_ARB_separate_shader_objects : require\n"

static void
flat_texts(const struct flat_case *c, enum flat_source source, struct flat_texts *t)
{
   const bool geometric = source != FLAT_VERTEX;
   const char *const distance = c->distance ? c->distance : "";
   const char *block = c->distance ? " float gl_ClipDistance[1];" : "";
   if (flat_case_drops(c))
      block = " float gl_CullDistance[1];";
   snprintf(t->vertex, sizeof(t->vertex),
            FLAT_HEADER
            "layout(location=0) in vec2 pos; out gl_PerVertex { vec4 gl_Position;%s };\n%s\n"
            "void main() { gl_Position=vec4(pos/32.0-1.0,0,1); %s %s }",
            geometric ? "" : block, geometric ? "" : "layout(location=0) flat out int value;", geometric ? "" : distance,
            geometric ? "" : "value=20+10*(gl_VertexID/3)+gl_VertexID%3;");
   snprintf(t->geometry, sizeof(t->geometry),
            FLAT_HEADER
            "%slayout(triangles) in; layout(%s, max_vertices=%d) out;\n"
            "in gl_PerVertex { vec4 gl_Position; } gl_in[]; out gl_PerVertex { vec4 gl_Position;%s };\n"
            "layout(location=0) flat out int value;\n"
            "void main() {\n"
            "  for (int i=0; i<%d; ++i) {\n"
            "    gl_Position=i<3 ? gl_in[i].gl_Position : gl_in[1].gl_Position+gl_in[2].gl_Position-gl_in[0].gl_Position;\n"
            "    %s value=%d+%d*gl_PrimitiveIDIn+i; gl_PrimitiveID=value; EmitVertex();\n"
            "  }\n"
            "}", flat_case_drops(c) ? "#extension GL_ARB_cull_distance : require\n" : "", c->out, c->vertices + 1, block,
            c->vertices, distance, FLAT_NUMBER, FLAT_STEP);
   const char *number = geometric ? "float(gl_PrimitiveID==value ? value : 99)" : "float(value)";
   if (c->unread)
      number = "1.0";
   snprintf(t->fragment, sizeof(t->fragment),
            FLAT_HEADER "layout(location=0) flat in int value; out vec4 color; void main() { color=vec4(%s/255.0); }", number);
}

/* Installs the shaders of a case, in one program or in a pipeline of three. */
static struct flat_programs
flat_programs_use(const struct flat_case *c, enum flat_source source, const char *what)
{
   static const GLenum stages[3] = {GL_VERTEX_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
   static const GLbitfield bits[3] = {GL_VERTEX_SHADER_BIT, GL_GEOMETRY_SHADER_BIT, GL_FRAGMENT_SHADER_BIT};
   static const char *const varying = "value";
   struct flat_texts t;
   flat_texts(c, source, &t);
   struct flat_programs p = {0};
   if (source != FLAT_PIPELINE) {
      p.programs[0] = source == FLAT_VERTEX ? link_program(t.vertex, t.fragment, what)
                                            : link_gs_program(t.vertex, t.geometry, t.fragment, what);
      if (c->record == FLAT_CAPTURED) {
         p_glTransformFeedbackVaryings(p.programs[0], 1, &varying, GL_INTERLEAVED_ATTRIBS);
         p_glLinkProgram(p.programs[0]);
      }
      p_glUseProgram(p.programs[0]);
      return p;
   }
   void (*gen_pipelines)(GLsizei, GLuint *) = (void (*)(GLsizei, GLuint *))wink_get_proc_address("glGenProgramPipelines");
   void (*bind_pipeline)(GLuint) = (void (*)(GLuint))wink_get_proc_address("glBindProgramPipeline");
   void (*use_stages)(GLuint, GLbitfield, GLuint) =
      (void (*)(GLuint, GLbitfield, GLuint))wink_get_proc_address("glUseProgramStages");
   const char *const texts[3] = {t.vertex, t.geometry, t.fragment};
   gen_pipelines(1, &p.pipeline);
   p_glUseProgram(0);
   bind_pipeline(p.pipeline);
   for (unsigned stage = 0; stage < 3; ++stage) {
      p.programs[stage] = stage_program(stages[stage], texts[stage], what);
      use_stages(p.pipeline, bits[stage], p.programs[stage]);
   }
   return p;
}

static void
flat_programs_free(const struct flat_programs *p)
{
   void (*bind_pipeline)(GLuint) = (void (*)(GLuint))wink_get_proc_address("glBindProgramPipeline");
   void (*delete_pipelines)(GLsizei, const GLuint *) =
      (void (*)(GLsizei, const GLuint *))wink_get_proc_address("glDeleteProgramPipelines");
   p_glUseProgram(0);
   bind_pipeline(0);
   delete_pipelines(1, &p->pipeline);
   for (unsigned stage = 0; stage < 3; ++stage)
      p_glDeleteProgram(p->programs[stage]);
}

static void
flat_expect(struct state_scene *s, const struct flat_case *c, bool first)
{
   state_clear(s, STATE_ANY);
   for (int check = 0; check < 2 * FLAT_CHECKS; ++check) {
      const int at = check % FLAT_CHECKS, primitive = check / FLAT_CHECKS;
      if (!c->checks[at].x)
         continue;
      const int from = first ? c->checks[at].first : c->checks[at].last;
      GLubyte want = (GLubyte)(FLAT_NUMBER + primitive * FLAT_STEP + from);
      if (c->unread)
         want = FLAT_UNREAD;
      if (from == FLAT_EMPTY)
         want = 0;
      state_expect(s, c->checks[at].x + primitive * STATE_SIDE / 2, c->checks[at].y, 1, 1, want);
   }
}

/* Draws two triangles. What is counted and captured are the geometry shader's
 * triangles, however they are drawn and whatever is left of them. */
static void
flat_draw(const struct flat_case *c, bool first, bool exact, const char *what)
{
   enum { INPUTS = 2, MOST = INPUTS * 2 * FLAT_TRIANGLE, TAIL = 2 * FLAT_TRIANGLE, UNTOUCHED = -7 };
   /* The vertices of a strip's triangles, under the first and the last convention. */
   static const int corners[2][2 * FLAT_TRIANGLE] = {{0, 1, 2, 2, 1, 3}, {0, 1, 2, 1, 3, 2}};
   static const GLenum targets[3] = {GL_PRIMITIVES_GENERATED, GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, GL_SAMPLES_PASSED};
   const bool captures = c->record == FLAT_CAPTURED;
   if (c->record == FLAT_PLAIN) {
      p_glDrawArrays(GL_TRIANGLES, 0, INPUTS * FLAT_TRIANGLE);
      return;
   }
   const int triangles = c->vertices - 2, values = triangles * FLAT_TRIANGLE;
   GLint want[MOST + TAIL], got[MOST + TAIL];
   for (int i = 0; i < MOST + TAIL; ++i) {
      want[i] = got[i] = UNTOUCHED;
      if (captures && i < INPUTS * values)
         want[i] = FLAT_NUMBER + i / values * FLAT_STEP + corners[first][i % values];
   }
   GLuint queries[3], results[3] = {0}, buffer;
   p_glGenQueries(3, queries);
   p_glGenBuffers(1, &buffer);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
   p_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(got), got, GL_DYNAMIC_COPY);
   for (int i = 0; i < 3; ++i)
      p_glBeginQuery(targets[i], queries[i]);
   if (captures)
      p_glBeginTransformFeedback(GL_TRIANGLES);
   p_glDrawArrays(GL_TRIANGLES, 0, INPUTS * FLAT_TRIANGLE);
   if (captures)
      p_glEndTransformFeedback();
   for (int i = 0; i < 3; ++i) {
      p_glEndQuery(targets[i]);
      p_glGetQueryObjectuiv(queries[i], GL_QUERY_RESULT, &results[i]);
   }
   p_glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(got), got);
   p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   p_glDeleteBuffers(1, &buffer);
   p_glDeleteQueries(3, queries);
   const GLuint made = (GLuint)(INPUTS * triangles);
   CHECK(results[0] == made && results[1] == (captures ? made : 0), "draw state, %s: %u triangles generated and %u written",
         what, results[0], results[1]);
   CHECK(!c->samples || count_agrees(results[2], (GLuint)(INPUTS * c->samples), exact), "draw state, %s: %u samples", what,
         results[2]);
   int at = 0;
   while (at < MOST + TAIL - 1 && got[at] == want[at])
      ++at;
   CHECK(got[at] == want[at], "draw state, %s: captured value %d is %d and not %d", what, at, got[at], want[at]);
}

/* A primitive takes its flat values from its first or last vertex, also where a
 * polygon is drawn as edges or corners. Every vertex has a number of its own,
 * which gl_PrimitiveID and an int varying hold. */
static void
flat_value_draw(struct state_scene *s, const struct flat_case *c, enum flat_source source, bool first)
{
   static const char *const sources[FLAT_SOURCES] = {"a geometry shader", "a geometry shader in a pipeline",
                                                     "a vertex shader"};
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   void (*provoking)(GLenum) = (void (*)(GLenum))wink_get_proc_address("glProvokingVertex");
   void (*line_width)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glLineWidth");
   void (*point_size)(GLfloat) = (void (*)(GLfloat))wink_get_proc_address("glPointSize");
   char what[120];
   snprintf(what, sizeof(what), "%s of %s, %s vertex", c->name, sources[source], first ? "first" : "last");
   const struct flat_programs programs = flat_programs_use(c, source, what);
   flat_expect(s, c, first);
   if (c->distance && !flat_case_drops(c))
      p_glEnable(GL_CLIP_DISTANCE0);
   polygon_mode(GL_FRONT, c->front);
   polygon_mode(GL_BACK, c->back);
   line_width(c->size);
   point_size(c->size);
   provoking(first ? GL_FIRST_VERTEX_CONVENTION : GL_LAST_VERTEX_CONVENTION);
   flat_draw(c, first, s->exact, what);
   provoking(GL_LAST_VERTEX_CONVENTION);
   line_width(1);
   point_size(1);
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   p_glDisable(GL_CLIP_DISTANCE0);
   state_compare(s, what);
   flat_programs_free(&programs);
   p_glUseProgram(s->numbered);
}

/* Corners of polygons that a clip plane has to do with. A vertex shader gives
 * vertex `i` of instance `n` its flat number and distance, and draws the
 * triangles itself or hands them to a geometry shader. */
struct clip_case {
   const char *name, *number, *distance;
   GLenum topology, front, back;
   int count, instances;
   bool reads;
   /* The pixels, -1 where only a geometry shader's draw is checked and with what. */
   struct {
      int x, y, vertex, geometry;
   } checks[5];
   /* With a geometry shader. */
   GLuint samples;
};

static const struct clip_case clip_cases[] = {
   {"the odd triangle of a strip", "10*(i+1)", "1.0", GL_TRIANGLE_STRIP, GL_POINT, GL_FILL, 4, 1, false,
    {{24, 20, 40, 40}, {8, 4, -1, 30}}, 6},
   {"an instance outside a plane", "30", "float(n)-0.5", GL_TRIANGLES, GL_POINT, GL_POINT, 3, 2, false,
    {{8, 4, 30, 30}, {24, 4, 30, 30}, {8, 20, 30, 30}}, 3},
   {"a cut triangle over a whole one", "10+10*(i/3)", "i==4 ? -1.0 : 1.0", GL_TRIANGLES, GL_POINT, GL_POINT, 6, 1, false,
    {{8, 4, 20, 20}, {8, 20, 20, 20}, {16, 4, -1, 20}, {16, 12, -1, 20}, {24, 4, 10, 10}}, 7},
   {"a whole triangle over a cut one", "10+10*(i/3)", "i==1 ? -1.0 : 1.0", GL_TRIANGLES, GL_POINT, GL_POINT, 6, 1, false,
    {{8, 4, 20, 20}, {8, 20, 20, 20}, {16, 4, -1, 10}, {16, 12, -1, 10}, {24, 4, 20, 20}}, 7},
   {"a shader that reads the distance", "30", "i==1 ? 1.0 : 2.0", GL_TRIANGLES, GL_POINT, GL_POINT, 3, 1, true,
    {{8, 4, 60, 60}, {24, 4, 30, 30}, {8, 20, 60, 60}}, 3},
};

static void
clip_case_draw(struct state_scene *s, const struct clip_case *c, bool geometric)
{
   static const GLfloat square[4][2] = {{8.5f, 4.5f}, {24.5f, 4.5f}, {8.5f, 20.5f}, {24.5f, 20.5f}};
   static const GLfloat twice[6][2] = {{8.5f, 4.5f}, {24.5f, 4.5f}, {8.5f, 20.5f}, {8.5f, 4.5f}, {24.5f, 4.5f}, {8.5f, 20.5f}};
   void (*polygon_mode)(GLenum, GLenum) = (void (*)(GLenum, GLenum))wink_get_proc_address("glPolygonMode");
   char vertex[700], fragment[300], what[120];
   snprintf(what, sizeof(what), "%s, %s shader", c->name, geometric ? "geometry" : "vertex");
   snprintf(vertex, sizeof(vertex),
            "#version 150\n#extension GL_ARB_explicit_attrib_location : require\n"
            "layout(location=0) in vec2 pos; %s\n"
            "void main() { int i=gl_VertexID, n=gl_InstanceID; gl_Position=vec4(pos/32.0-1.0,0,1); %s=%s; %s=%s; }",
            geometric ? "flat out int given; out float away;" : "flat out int value;", geometric ? "given" : "value",
            c->number, geometric ? "away" : "gl_ClipDistance[0]", c->distance);
   snprintf(fragment, sizeof(fragment),
            "#version 150\nflat in int value; out vec4 color; void main() { color=vec4(float(value)%s/255.0); }",
            c->reads ? "*gl_ClipDistance[0]" : "");
   const GLuint program = !geometric ? link_program(vertex, fragment, what) : link_gs_program(
      vertex,
      "#version 150\nlayout(triangles) in; layout(triangle_strip, max_vertices=4) out;\n"
      "flat in int given[]; in float away[]; flat out int value;\n"
      "void main() { for (int i=0; i<3; ++i) {\n"
      "  gl_Position=gl_in[i].gl_Position; value=given[i]; gl_ClipDistance[0]=away[i]; EmitVertex(); } }",
      fragment, what);
   GLuint query, samples = 0;
   if (c->count == 6)
      state_positions(s, twice, 6);
   else
      state_positions(s, square, 4);
   state_clear(s, STATE_ANY);
   for (unsigned i = 0; i < 5 && c->checks[i].x; ++i) {
      const int want = geometric ? c->checks[i].geometry : c->checks[i].vertex;
      if (want >= 0)
         state_expect(s, c->checks[i].x, c->checks[i].y, 1, 1, (GLubyte)want);
   }
   p_glUseProgram(program);
   p_glEnable(GL_CLIP_DISTANCE0);
   polygon_mode(GL_FRONT, c->front);
   polygon_mode(GL_BACK, c->back);
   p_glGenQueries(1, &query);
   p_glBeginQuery(GL_SAMPLES_PASSED, query);
   p_glDrawArraysInstanced(c->topology, 0, c->count, c->instances);
   p_glEndQuery(GL_SAMPLES_PASSED);
   p_glGetQueryObjectuiv(query, GL_QUERY_RESULT, &samples);
   polygon_mode(GL_FRONT_AND_BACK, GL_FILL);
   p_glDisable(GL_CLIP_DISTANCE0);
   state_compare(s, what);
   CHECK(!geometric || count_agrees(samples, c->samples, s->exact), "draw state, %s: %u samples and not %u", what,
         samples, c->samples);
   p_glUseProgram(s->numbered);
   p_glDeleteQueries(1, &query);
   p_glDeleteProgram(program);
}

static void
flat_values(struct state_scene *s, enum flat_source source)
{
   static const GLfloat corners[6][2] = {{8.5f, 4.5f}, {24.5f, 4.5f}, {8.5f, 20.5f},
                                         {40.5f, 4.5f}, {56.5f, 4.5f}, {40.5f, 20.5f}};
   state_positions(s, corners, 6);
   for (unsigned i = 0; i < sizeof(flat_cases) / sizeof(flat_cases[0]) * 2; ++i)
      if (flat_case_applies(&flat_cases[i / 2], source))
         flat_value_draw(s, &flat_cases[i / 2], source, i % 2);
}

static void
draw_state(void)
{
   static struct state_scene s;
   s.numbered = link_program(
      state_vertex,
      "#version 150\nout vec4 color; void main() { color=vec4(float(gl_PrimitiveID+1)/255.0,0,0,1); }",
      "draw state");
   p_glGenTextures(2, s.attachments);
   p_glGenFramebuffers(1, &s.target);
   p_glBindFramebuffer(GL_FRAMEBUFFER, s.target);
   for (unsigned i = 0; i < 2; ++i) {
      p_glBindTexture(GL_TEXTURE_2D, s.attachments[i]);
      p_glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_DEPTH_COMPONENT24 : GL_RGBA8, STATE_SIDE, STATE_SIDE, 0,
                     i ? GL_DEPTH_COMPONENT : GL_RGBA, i ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, NULL);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, i ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               s.attachments[i], 0);
   }
   GLuint buffers[3];
   p_glGenBuffers(3, buffers);
   s.positions = buffers[0];
   s.moves = buffers[1];
   s.indices = buffers[2];
   p_glGenVertexArrays(1, &s.vao);
   p_glBindVertexArray(s.vao);
   p_glBindBuffer(GL_ARRAY_BUFFER, s.moves);
   p_glBufferData(GL_ARRAY_BUFFER, sizeof(state_moves), state_moves, GL_STATIC_DRAW);
   p_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glVertexAttribDivisor(1, 1);
   state_move_instances(false);
   p_glBindBuffer(GL_ARRAY_BUFFER, s.positions);
   p_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
   p_glEnableVertexAttribArray(0);
   p_glUseProgram(s.numbered);
   p_glViewport(0, 0, STATE_SIDE, STATE_SIDE);
   p_glClearColor(0, 0, 0, 0);
   unfilled_points(&s);
   counted_draws(&s);
   cleared_in_query(&s);
   first_primitive(&s);
   wide_point_instances(&s, false);
   wide_point_instances(&s, true);
   numbered_vertices(&s);
   shapes_of_draws(&s);
   captured_draws(&s);
   captured_culled_instances(&s);
   wide_lines(&s, 1);
   wide_lines(&s, 3);
   stipple_repeats(&s);
   stipple_along_diagonal(&s);
   loop_parameters(&s);
   empty_loops(&s);
   unfilled_geometry(&s);
   for (enum flat_source source = 0; source < FLAT_SOURCES; ++source)
      flat_values(&s, source);
   for (unsigned i = 0; i < sizeof(clip_cases) / sizeof(clip_cases[0]) * 2; ++i)
      clip_case_draw(&s, &clip_cases[i / 2], i % 2);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteVertexArrays(1, &s.vao);
   p_glDeleteBuffers(3, buffers);
   p_glDeleteFramebuffers(1, &s.target);
   p_glDeleteTextures(2, s.attachments);
   p_glDeleteProgram(s.numbered);
   const GLenum error = p_glGetError();
   CHECK(error == GL_NO_ERROR, "draw state: GL error 0x%x", error);
}

/* A shader that has atomics on an image writes it through a buffer, while
 * everything else uses its texture. These tests write single texels in every
 * way there is and compare the whole image with what GL says it holds. */
enum {
   HALF_WIDTH = 4,
   HALF_HEIGHT = 2,
   HALF_LAYERS = 3,
   HALF_LEVELS = 2,
   HALF_BASE = HALF_WIDTH * HALF_HEIGHT * HALF_LAYERS,
   HALF_TEXELS = HALF_BASE + HALF_WIDTH / 2 * HALF_LAYERS,
   HALF_SPARE_CONTEXTS = 31,
};

enum half_writer {
   HALF_UPLOAD,
   HALF_CLEAR,
   HALF_COPY,
   HALF_DRAW,
   HALF_DRAW_VIEW,       /* through a framebuffer of another format class */
   HALF_STORE,
   HALF_STORE_VIEW,      /* through an image unit of another format class */
   HALF_STORE_FRAGMENT,
   HALF_SWAP,            /* these four go through the buffer */
   HALF_SWAP_FRAGMENT,
   HALF_SWAP_VERTEX,
   HALF_SWAP_GEOMETRY,
   HALF_WRITERS,
};

enum half_reader {
   HALF_GET,
   HALF_READ_PIXELS,
   HALF_COPY_OUT,
   HALF_FETCH,
   HALF_FETCH_FRAGMENT,
   HALF_FETCH_VIEW,      /* a view of another format class that was read before */
   HALF_FETCH_NEW_VIEW,
   HALF_LOAD,
   HALF_ADD_ZERO,        /* through the buffer */
   HALF_READERS,
};

static const char *const half_writer_names[HALF_WRITERS] = {
   "an upload", "a clear", "a copy", "a draw", "a draw through a view",
   "a store", "a store through a view", "a fragment store", "an atomic",
   "a fragment atomic", "a vertex atomic", "a geometry atomic",
};
static const char *const half_reader_names[HALF_READERS] = {
   "glGetTexImage", "glReadPixels", "a copy", "a fetch", "a fragment fetch",
   "a fetch through a view", "a fetch through a new view", "a load", "an atomic",
};

struct half_texel {
   int level, layer, x, y;
};

/* What the contexts of a share group share. */
struct half_image {
   /* One or two. The texels of a level that isn't there read as zero. */
   int levels, texels;
   GLuint texture, view, copy, source, results;
   GLuint writers[HALF_WRITERS], readers[HALF_READERS], refused;
   uint32_t want[HALF_TEXELS];
   uint32_t value;
};

/* And what each has to have for itself. */
struct half_context {
   GLuint vao, target, target_texture;
};

static struct half_texel
half_texel_at(int index)
{
   if (index < HALF_BASE)
      return (struct half_texel){0, index / (HALF_WIDTH * HALF_HEIGHT), index % HALF_WIDTH,
                                 index / HALF_WIDTH % HALF_HEIGHT};
   index -= HALF_BASE;
   return (struct half_texel){1, index / (HALF_WIDTH / 2), index % (HALF_WIDTH / 2), 0};
}

/* Another texel of the same layer. */
static int
half_neighbour(int index)
{
   const int start = index < HALF_BASE ? 0 : HALF_BASE;
   const int layer = index < HALF_BASE ? HALF_WIDTH * HALF_HEIGHT : HALF_WIDTH / 2;
   const int at = index - start;
   return start + at / layer * layer + (at + 1) % layer;
}

#define HALF_TRIANGLE "vec4(vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0, 0.0, 1.0)"
#define HALF_WHERE "uniform ivec3 at;\nuniform uint value;\n"
#define HALF_IMAGE "layout(r32ui, binding = 0) "
#define HALF_SWAP_ONE "imageAtomicExchange(image, at, value);"
#define HALF_COMPUTE "#version 430 core\nlayout(local_size_x = 1) in;\n"
#define HALF_RESULTS \
   "layout(std430, binding = 0) buffer Results { uint texels[30]; };\n"
#define HALF_AT \
   "ivec4 texel(int i) { return i < 24 ? ivec4(i % 4, i / 4 % 2, i / 8, 0)" \
   " : ivec4((i - 24) % 2, 0, (i - 24) / 2, 1); }\n"

static const char half_vs[] =
   "#version 430 core\nvoid main() { gl_Position = " HALF_TRIANGLE "; }\n";

static GLuint
half_geometry_program(void)
{
   const GLuint program = p_glCreateProgram();
   const GLuint shaders[] = {
      compile(GL_VERTEX_SHADER, half_vs),
      compile(GL_GEOMETRY_SHADER, "#version 430 core\nlayout(points) in;\n"
              "layout(points, max_vertices = 1) out;\n" HALF_WHERE HALF_IMAGE
              "uniform uimage2DArray image;\n"
              "void main() { " HALF_SWAP_ONE " gl_Position = gl_in[0].gl_Position; EmitVertex(); }\n"),
      compile(GL_FRAGMENT_SHADER, "#version 430 core\nout uvec4 color;\nvoid main() { color = uvec4(0); }\n"),
   };
   for (unsigned i = 0; i < sizeof(shaders) / sizeof(shaders[0]); ++i) {
      p_glAttachShader(program, shaders[i]);
      p_glDeleteShader(shaders[i]);
   }
   p_glLinkProgram(program);
   GLint linked = 0;
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   CHECK(linked, "packed halves: the geometry program did not link");
   return program;
}

static void
half_programs(struct half_image *image)
{
   static const char draw_fs[] =
      "#version 430 core\nuniform uint value;\nout uvec4 color;\nvoid main() { color = uvec4(value); }\n";
   static const char draw_view_fs[] =
      "#version 430 core\nuniform uint value;\nout vec4 color;\n"
      "void main() { color = vec4(uintBitsToFloat(value)); }\n";
   static const char store_fs[] =
      "#version 430 core\n" HALF_WHERE HALF_IMAGE "writeonly uniform uimage2DArray image;\n"
      "out uvec4 color;\nvoid main() { color = uvec4(0); imageStore(image, at, uvec4(value)); }\n";
   static const char swap_fs[] =
      "#version 430 core\n" HALF_WHERE HALF_IMAGE "uniform uimage2DArray image;\n"
      "out uvec4 color;\nvoid main() { color = uvec4(0); " HALF_SWAP_ONE " }\n";
   static const char swap_vs[] =
      "#version 430 core\n" HALF_WHERE HALF_IMAGE "uniform uimage2DArray image;\n"
      "void main() { " HALF_SWAP_ONE " gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
   static const char plain_fs[] =
      "#version 430 core\nout uvec4 color;\nvoid main() { color = uvec4(0); }\n";
   static const char fetch_fs[] =
      "#version 430 core\nuniform usampler2DArray source;\nout uvec4 color;\n" HALF_AT
      "void main() { ivec4 t = texel(int(gl_FragCoord.x)); color = texelFetch(source, t.xyz, t.w); }\n";
   image->writers[HALF_DRAW] = link_program(half_vs, draw_fs, "packed halves draw");
   image->writers[HALF_DRAW_VIEW] = link_program(half_vs, draw_view_fs, "packed halves view draw");
   image->writers[HALF_STORE_FRAGMENT] = link_program(half_vs, store_fs, "packed halves fragment store");
   image->writers[HALF_SWAP_FRAGMENT] = link_program(half_vs, swap_fs, "packed halves fragment atomic");
   image->writers[HALF_SWAP_VERTEX] = link_program(swap_vs, plain_fs, "packed halves vertex atomic");
   image->writers[HALF_SWAP_GEOMETRY] = half_geometry_program();
   image->writers[HALF_STORE] = view_compute_program(
      HALF_COMPUTE HALF_WHERE HALF_IMAGE "writeonly uniform uimage2DArray image;\n"
      "void main() { imageStore(image, at, uvec4(value)); }\n");
   image->writers[HALF_STORE_VIEW] = view_compute_program(
      HALF_COMPUTE HALF_WHERE "layout(r32f, binding = 0) writeonly uniform image2DArray image;\n"
      "void main() { imageStore(image, at, vec4(uintBitsToFloat(value))); }\n");
   image->writers[HALF_SWAP] = view_compute_program(
      HALF_COMPUTE HALF_WHERE HALF_IMAGE "uniform uimage2DArray image;\n"
      "void main() { " HALF_SWAP_ONE " }\n");
   image->readers[HALF_FETCH_FRAGMENT] = link_program(half_vs, fetch_fs, "packed halves fragment fetch");
   image->readers[HALF_FETCH] = view_compute_program(
      HALF_COMPUTE HALF_RESULTS HALF_AT "uniform usampler2DArray source;\n"
      "void main() { for (int i = 0; i < 30; ++i) { ivec4 t = texel(i);"
      " texels[i] = texelFetch(source, t.xyz, t.w).r; } }\n");
   image->readers[HALF_FETCH_VIEW] = view_compute_program(
      HALF_COMPUTE HALF_RESULTS HALF_AT "uniform sampler2DArray source;\n"
      "void main() { for (int i = 0; i < 30; ++i) { ivec4 t = texel(i);"
      " texels[i] = floatBitsToUint(texelFetch(source, t.xyz, t.w).r); } }\n");
   image->readers[HALF_LOAD] = view_compute_program(
      HALF_COMPUTE HALF_RESULTS HALF_AT HALF_IMAGE "readonly uniform uimage2DArray base;\n"
      "layout(r32ui, binding = 1) readonly uniform uimage2DArray mip;\n"
      "void main() { for (int i = 0; i < 30; ++i) { ivec4 t = texel(i);"
      " texels[i] = i < 24 ? imageLoad(base, t.xyz).r : imageLoad(mip, t.xyz).r; } }\n");
   image->refused = view_compute_program(
      HALF_COMPUTE "uniform usampler2DArray source;\n" HALF_IMAGE "uniform uimage2DArray all;\n"
      "layout(r32ui, binding = 1) uniform uimage2D one;\n"
      "void main() { uint v = texelFetch(source, ivec3(0), 0).r;\n"
      "imageAtomicAdd(all, ivec3(0), v); imageAtomicAdd(one, ivec2(1, 0), v); }\n");
   image->readers[HALF_ADD_ZERO] = view_compute_program(
      HALF_COMPUTE HALF_RESULTS HALF_AT HALF_IMAGE "uniform uimage2DArray base;\n"
      "layout(r32ui, binding = 1) uniform uimage2DArray mip;\n"
      "void main() { for (int i = 0; i < 24; ++i) texels[i] = imageAtomicAdd(base, texel(i).xyz, 0u);\n"
      "for (int i = 24; i < 30; ++i) texels[i] = imageAtomicAdd(mip, texel(i).xyz, 0u); }\n");
}

static GLuint
half_texture(int levels)
{
   GLuint texture;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, levels, GL_R32UI, HALF_WIDTH, HALF_HEIGHT, HALF_LAYERS);
   /* With a linear filter an integer texture is incomplete, even for texelFetch. */
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   return texture;
}

static GLuint
half_view(GLuint texture, int levels)
{
   GLuint view;
   p_glGenTextures(1, &view);
   p_glTextureView(view, GL_TEXTURE_2D_ARRAY, texture, GL_R32F, 0, levels, 0, HALF_LAYERS);
   return view;
}

static void
half_upload_all(const struct half_image *image)
{
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, HALF_WIDTH, HALF_HEIGHT, HALF_LAYERS,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, image->want);
   if (image->levels == 1)
      return;
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 1, 0, 0, 0, HALF_WIDTH / 2, 1, HALF_LAYERS,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, image->want + HALF_BASE);
}

static void
half_image_create(struct half_image *image, int levels)
{
   memset(image, 0, sizeof(*image));
   image->levels = levels;
   image->texels = levels == 1 ? HALF_BASE : HALF_TEXELS;
   /* Ordinary floats, whichever format reads them. */
   image->value = 0x3f800000u;
   for (int i = 0; i < image->texels; ++i)
      image->want[i] = ++image->value;
   image->texture = half_texture(levels);
   image->copy = half_texture(levels);
   half_upload_all(image);
   image->view = half_view(image->texture, levels);
   p_glGenTextures(1, &image->source);
   p_glBindTexture(GL_TEXTURE_2D, image->source);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 1, 1);
   p_glGenBuffers(1, &image->results);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, image->results);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(image->want), NULL, GL_DYNAMIC_DRAW);
   half_programs(image);
}

static void
half_image_destroy(struct half_image *image)
{
   for (int i = 0; i < HALF_WRITERS; ++i)
      p_glDeleteProgram(image->writers[i]);
   for (int i = 0; i < HALF_READERS; ++i)
      p_glDeleteProgram(image->readers[i]);
   p_glDeleteProgram(image->refused);
   p_glDeleteBuffers(1, &image->results);
   p_glDeleteTextures(1, &image->source);
   p_glDeleteTextures(1, &image->view);
   p_glDeleteTextures(1, &image->copy);
   p_glDeleteTextures(1, &image->texture);
}

static void
half_context_create(struct half_context *context)
{
   p_glGenVertexArrays(1, &context->vao);
   p_glBindVertexArray(context->vao);
   p_glGenFramebuffers(1, &context->target);
   p_glGenTextures(1, &context->target_texture);
   p_glActiveTexture(GL_TEXTURE0);
   p_glBindTexture(GL_TEXTURE_2D, context->target_texture);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, HALF_TEXELS, 1);
   p_glDisable(GL_DEPTH_TEST);
}

static void
half_context_destroy(struct half_context *context)
{
   for (int i = 0; i < HALF_LEVELS; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glUseProgram(0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &context->target);
   p_glDeleteTextures(1, &context->target_texture);
   p_glBindVertexArray(0);
   p_glViewport(0, 0, W, H);
   p_glDeleteVertexArrays(1, &context->vao);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed halves: context failed");
}

/* Draws that write nothing but an image go here. */
static void
half_attach_target(const struct half_context *context, int width)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, context->target);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, context->target_texture, 0);
   p_glViewport(0, 0, width, 1);
}

static void
half_attach_texel(const struct half_context *context, GLuint texture, struct half_texel at)
{
   p_glBindFramebuffer(GL_FRAMEBUFFER, context->target);
   p_glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, at.level, at.layer);
   p_glViewport(0, 0, HALF_WIDTH >> at.level, HALF_HEIGHT >> at.level);
   p_glScissor(at.x, at.y, 1, 1);
}

static void
half_use_program(GLuint program, struct half_texel at, uint32_t value)
{
   p_glUseProgram(program);
   p_glUniform3i(p_glGetUniformLocation(program, "at"), at.x, at.y, at.layer);
   p_glUniform1ui(p_glGetUniformLocation(program, "value"), value);
}

static void
half_write_by_command(const struct half_image *image, const struct half_context *context,
                      enum half_writer writer, struct half_texel at, uint32_t value)
{
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
   if (writer == HALF_UPLOAD) {
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
      p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, at.level, at.x, at.y, at.layer, 1, 1, 1,
                        GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
      return;
   }
   if (writer == HALF_COPY) {
      p_glBindTexture(GL_TEXTURE_2D, image->source);
      p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
      p_glCopyImageSubData(image->source, GL_TEXTURE_2D, 0, 0, 0, 0, image->texture, GL_TEXTURE_2D_ARRAY,
                           at.level, at.x, at.y, at.layer, 1, 1, 1);
      return;
   }
   half_attach_texel(context, writer == HALF_DRAW_VIEW ? image->view : image->texture, at);
   p_glEnable(GL_SCISSOR_TEST);
   if (writer == HALF_CLEAR) {
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){value, 0, 0, 0});
   } else {
      half_use_program(image->writers[writer], at, value);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   p_glDisable(GL_SCISSOR_TEST);
}

static void
half_write_by_shader(const struct half_image *image, const struct half_context *context,
                     enum half_writer writer, struct half_texel at, uint32_t value)
{
   const bool view = writer == HALF_STORE_VIEW;
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glBindImageTexture(0, view ? image->view : image->texture, at.level, GL_TRUE, 0,
                        GL_READ_WRITE, view ? GL_R32F : GL_R32UI);
   half_use_program(image->writers[writer], at, value);
   if (writer == HALF_STORE || view || writer == HALF_SWAP) {
      p_glDispatchCompute(1, 1, 1);
      return;
   }
   half_attach_target(context, 1);
   const bool points = writer == HALF_SWAP_VERTEX || writer == HALF_SWAP_GEOMETRY;
   p_glDrawArrays(points ? GL_POINTS : GL_TRIANGLES, 0, points ? 1 : 3);
}

static void
half_write(struct half_image *image, const struct half_context *context,
           enum half_writer writer, int index)
{
   const struct half_texel at = half_texel_at(index);
   image->want[index] = ++image->value;
   if (writer < HALF_STORE)
      half_write_by_command(image, context, writer, at, image->value);
   else
      half_write_by_shader(image, context, writer, at, image->value);
}

static void
half_get(GLuint texture, int levels, uint32_t got[HALF_TEXELS])
{
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   if (levels > 1)
      p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, got + HALF_BASE);
}

static void
half_read_pixels(const struct half_image *image, const struct half_context *context,
                 uint32_t got[HALF_TEXELS])
{
   for (int index = 0; index < image->texels;) {
      const struct half_texel at = half_texel_at(index);
      const int width = HALF_WIDTH >> at.level, height = HALF_HEIGHT >> at.level;
      half_attach_texel(context, image->texture, at);
      p_glReadPixels(0, 0, width, height, GL_RED_INTEGER, GL_UNSIGNED_INT, got + index);
      index += width * height;
   }
}

static void
half_draw_fetch(const struct half_image *image, const struct half_context *context)
{
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
   half_attach_target(context, HALF_TEXELS);
   p_glUseProgram(image->readers[HALF_FETCH_FRAGMENT]);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* WebGPU can't bind one buffer writable twice over the same bytes, so this is
 * dropped, but only after the image it samples was prepared for it. */
static void
half_refused_dispatch(const struct half_image *image)
{
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
   p_glBindImageTexture(0, image->copy, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
   p_glBindImageTexture(1, image->copy, 0, GL_FALSE, 1, GL_READ_WRITE, GL_R32UI);
   p_glUseProgram(image->refused);
   p_glDispatchCompute(1, 1, 1);
}

static void
half_read_by_dispatch(const struct half_image *image, enum half_reader reader,
                      uint32_t got[HALF_TEXELS])
{
   const bool viewed = reader == HALF_FETCH_VIEW || reader == HALF_FETCH_NEW_VIEW;
   const GLuint fresh = reader == HALF_FETCH_NEW_VIEW ? half_view(image->texture, image->levels) : 0;
   GLuint sampled = image->texture;
   if (viewed)
      sampled = fresh ? fresh : image->view;
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, sampled);
   for (int level = 0; level < HALF_LEVELS; ++level)
      p_glBindImageTexture(level, level < image->levels ? image->texture : 0, level, GL_TRUE, 0,
                           GL_READ_WRITE, GL_R32UI);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, image->results);
   p_glUseProgram(image->readers[viewed ? HALF_FETCH_VIEW : reader]);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, HALF_TEXELS * sizeof(got[0]), got);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   if (fresh)
      p_glDeleteTextures(1, &fresh);
}

static void
half_read(const struct half_image *image, const struct half_context *context,
          enum half_reader reader, uint32_t got[HALF_TEXELS])
{
   switch (reader) {
   case HALF_GET:
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      half_get(image->texture, image->levels, got);
      return;
   case HALF_READ_PIXELS:
      p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
      half_read_pixels(image, context, got);
      return;
   case HALF_COPY_OUT:
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      for (int level = 0; level < image->levels; ++level)
         p_glCopyImageSubData(image->texture, GL_TEXTURE_2D_ARRAY, level, 0, 0, 0,
                              image->copy, GL_TEXTURE_2D_ARRAY, level, 0, 0, 0,
                              HALF_WIDTH >> level, HALF_HEIGHT >> level, HALF_LAYERS);
      half_get(image->copy, image->levels, got);
      return;
   case HALF_FETCH_FRAGMENT:
      half_draw_fetch(image, context);
      p_glReadPixels(0, 0, HALF_TEXELS, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      return;
   default:
      half_read_by_dispatch(image, reader, got);
   }
}

/* Whether a reader finds what was written. If not, the image starts again
 * from what it should hold, so that the next failure is one of its own. */
static bool
half_holds(const struct half_image *image, const struct half_context *context,
           enum half_reader reader, const char *label, const char *writes)
{
   uint32_t got[HALF_TEXELS] = {0};
   half_read(image, context, reader, got);
   int bad = 0;
   while (bad < HALF_TEXELS && got[bad] == image->want[bad])
      ++bad;
   if (bad == HALF_TEXELS)
      return true;
   const struct half_texel at = half_texel_at(bad);
   CHECK(false, "packed halves%s: after %s, %s finds %08x at %d,%d of layer %d, level %d, wanted %08x",
         label, writes, half_reader_names[reader], got[bad], at.x, at.y, at.layer, at.level,
         image->want[bad]);
   half_upload_all(image);
   return false;
}

/* Two writes to one layer, and then a look at the whole image. */
static void
packed_halves(int levels)
{
   const char *label = levels == 1 ? " of one level" : "";
   struct half_image image;
   struct half_context context;
   half_image_create(&image, levels);
   half_context_create(&context);
   int index = 0;
   for (int round = 0; round < HALF_WRITERS * HALF_WRITERS * HALF_READERS; ++round) {
      const enum half_writer first = round / HALF_READERS / HALF_WRITERS;
      const enum half_writer second = round / HALF_READERS % HALF_WRITERS;
      char writes[96];
      snprintf(writes, sizeof(writes), "%s and %s", half_writer_names[first], half_writer_names[second]);
      half_write(&image, &context, first, index);
      half_write(&image, &context, second, half_neighbour(index));
      half_holds(&image, &context, round % HALF_READERS, label, writes);
      index = (index + 7) % image.texels;
   }

   /* Shaders that keep using the buffer need no copy between them. The last
    * reader above used it for every layer. */
   half_holds(&image, &context, HALF_FETCH, label, "all of them");
   half_write(&image, &context, HALF_SWAP, 0);
   const uint64_t before = wink_test_packed_copies();
   for (int turn = 0; turn < 20; ++turn)
      half_write(&image, &context, turn & 1 ? HALF_SWAP : HALF_SWAP_FRAGMENT, turn % 8);
   const unsigned copies = (unsigned)(wink_test_packed_copies() - before);
   CHECK(copies == 0, "packed halves%s: 20 atomics in a row made %u copies", label, copies);
   half_holds(&image, &context, HALF_FETCH, label, "20 atomics");
   const unsigned after = (unsigned)(wink_test_packed_copies() - before);
   /* A fetch from an image with one level can use the buffer as well. */
   CHECK(after == (levels > 1), "packed halves%s: one layer took %u copies", label, after);

   half_context_destroy(&context);
   half_image_destroy(&image);
}

/* Two draws of one pass write different texels of one level, one through the
 * buffer and one through the texture. No barrier is needed between them. */
static void
packed_halves_in_one_pass(int levels)
{
   struct half_image image;
   struct half_context context;
   half_image_create(&image, levels);
   half_context_create(&context);
   for (int turn = 0; turn < 2 * HALF_READERS; ++turn) {
      const int index = turn % HALF_BASE;
      const enum half_writer order[2] = {
         turn & 1 ? HALF_STORE_FRAGMENT : HALF_SWAP_FRAGMENT,
         turn & 1 ? HALF_SWAP_FRAGMENT : HALF_STORE_FRAGMENT,
      };
      for (int unit = 0; unit < 2; ++unit)
         p_glBindImageTexture(unit, image.texture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
      half_attach_target(&context, 1);
      for (int draw = 0; draw < 2; ++draw) {
         const int target = draw ? half_neighbour(index) : index;
         const GLuint program = image.writers[order[draw]];
         image.want[target] = ++image.value;
         half_use_program(program, half_texel_at(target), image.value);
         p_glUniform1i(p_glGetUniformLocation(program, "image"), order[draw] == HALF_STORE_FRAGMENT);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      }
      half_holds(&image, &context, turn / 2, " of one pass",
                 turn & 1 ? "a fragment store and a fragment atomic" : "a fragment atomic and a fragment store");
   }
   half_context_destroy(&context);
   half_image_destroy(&image);
}

/* Clears and copies between draws are recorded into the batch. An image with a
 * buffer must not change that: a scene can clear one thousands of times. */
static void
packed_halves_in_the_batch(void)
{
   enum { TURNS = 7, LAYER = HALF_WIDTH * HALF_HEIGHT };
   struct half_image image;
   struct half_context context;
   half_image_create(&image, 2);
   half_context_create(&context);
   uint64_t submits = 0;
   for (int turn = 0; turn < TURNS; ++turn) {
      if (turn == 1)
         submits = gex_wgpu_queue_submits;
      const int layer = turn % HALF_LAYERS, first = layer * LAYER;
      const uint32_t kept = ++image.value, dropped = ++image.value;
      half_write(&image, &context, HALF_SWAP_FRAGMENT, first + turn % LAYER);
      p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
      half_attach_texel(&context, image.texture, half_texel_at(first));
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){kept, 0, 0, 0});
      p_glCopyImageSubData(image.texture, GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, image.copy, GL_TEXTURE_2D_ARRAY,
                           0, 0, 0, layer, HALF_WIDTH, HALF_HEIGHT, 1);
      p_glClearBufferuiv(GL_COLOR, 0, (const GLuint[4]){dropped, 0, 0, 0});
      p_glCopyImageSubData(image.copy, GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, image.texture, GL_TEXTURE_2D_ARRAY,
                           0, 0, 0, layer, HALF_WIDTH, HALF_HEIGHT, 1);
      for (int i = 0; i < LAYER; ++i)
         image.want[first + i] = kept;
      half_write(&image, &context, HALF_SWAP_FRAGMENT, first + (turn + 1) % LAYER);
   }
   const unsigned made = (unsigned)(gex_wgpu_queue_submits - submits);
   CHECK(made == 0, "packed halves: %d turns of clears and copies took %u submits", TURNS - 1, made);
   half_holds(&image, &context, HALF_GET, "", "clears and copies");
   half_context_destroy(&context);
   half_image_destroy(&image);
}

/* A blit of the whole level, upside down. */
static void
packed_blit_flipped(const struct store_scene *s, GLuint from, GLuint to)
{
   store_attach(s, s->fbo, from);
   store_attach(s, s->other_fbo, to);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, s->fbo);
   p_glBlitFramebuffer(0, 0, s->w, s->h, 0, s->h, s->w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

/* The same for mip levels and flipped blits, which take a format that can be
 * filtered. */
static void
packed_mips_and_blits_in_the_batch(const struct store_format *f)
{
   enum { TURNS = 4 };
   struct store_scene s = {.f = f, .w = STORE_W, .h = STORE_H};
   const GLbitfield barrier = GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT;
   GLuint vao, canvas;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(1, &s.canvas);
   p_glGenFramebuffers(1, &s.fbo);
   p_glGenFramebuffers(1, &s.other_fbo);
   canvas = store_texture(&(struct store_format){.internal = GL_RGBA8}, 1);
   store_attach(&s, s.canvas, canvas);
   s.t = store_texture(f, 2);
   s.other = store_texture(f, 1);
   const GLuint prog = store_program(STORE_FRAGMENT, f, "image2D", "p");
   p_glBindImageTexture(0, s.t, 0, GL_FALSE, 0, GL_WRITE_ONLY, f->internal);
   uint64_t submits = 0;
   for (int turn = 0; turn < TURNS; ++turn) {
      if (turn == 1)
         submits = gex_wgpu_queue_submits;
      p_glBindFramebuffer(GL_FRAMEBUFFER, s.canvas);
      store_draw(prog, STORE_FRAGMENT, 0.5f, STORE_ALL, s.w, s.h);
      p_glMemoryBarrier(barrier);
      p_glBindTexture(GL_TEXTURE_2D, s.t);
      p_glGenerateMipmap(GL_TEXTURE_2D);
      store_draw(prog, STORE_FRAGMENT, 0.75f, STORE_EVEN, s.w, s.h);
      store_draw(prog, STORE_FRAGMENT, 0.25f, STORE_ODD, s.w, s.h);
      p_glMemoryBarrier(barrier);
      packed_blit_flipped(&s, s.t, s.other);
      p_glBindFramebuffer(GL_FRAMEBUFFER, s.canvas);
      store_draw(prog, STORE_FRAGMENT, 0.5f, STORE_ALL, s.w, s.h);
      p_glMemoryBarrier(barrier);
      packed_blit_flipped(&s, s.other, s.t);
   }
   const unsigned made = (unsigned)(gex_wgpu_queue_submits - submits);
   CHECK(made == 0, "packed halves, %s: %d turns of mip levels and blits took %u submits", f->name, TURNS - 1, made);
   store_expect("flipped twice", GL_TEXTURE_2D, &s, 0, 0.75f, 0.25f);
   s.level = 1;
   s.w /= 2;
   s.h /= 2;
   store_expect("mip level", GL_TEXTURE_2D, &s, 0, 0.5f, 0.5f);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glViewport(0, 0, W, H);
   p_glDeleteFramebuffers(3, (const GLuint[]){s.canvas, s.fbo, s.other_fbo});
   p_glDeleteTextures(3, (const GLuint[]){canvas, s.t, s.other});
   p_glDeleteProgram(prog);
   p_glDeleteVertexArrays(1, &vao);
}

/* One context writes and submits. Then it leaves a draw that samples the image
 * in its open batch, or only what a refused dispatch needed. A second context
 * has to see the write all the same. */
static void
packed_halves_between(wink_context *contexts[2], wink_surface *surface, int levels, const char *label)
{
   struct half_image image;
   struct half_context own[2];
   for (int i = 0; i < 2; ++i) {
      wink_make_current(contexts[i], surface, surface);
      if (i == 0)
         half_image_create(&image, levels);
      half_context_create(&own[i]);
      p_glFlush();
   }
   int index = 0;
   for (int round = 0; round < HALF_WRITERS * HALF_READERS; ++round) {
      const enum half_writer writer = round / HALF_READERS;
      const int from = round & 1;
      wink_make_current(contexts[from], surface, surface);
      half_write(&image, &own[from], writer, index);
      p_glFlush();
      if (round & 2)
         half_refused_dispatch(&image);
      else
         half_draw_fetch(&image, &own[from]);
      wink_make_current(contexts[!from], surface, surface);
      if (!half_holds(&image, &own[!from], round % HALF_READERS, label, half_writer_names[writer]))
         p_glFlush();
      index = (index + 7) % image.texels;
   }
   for (int i = 1; i >= 0; --i) {
      wink_make_current(contexts[i], surface, surface);
      half_context_destroy(&own[i]);
      if (i == 0)
         half_image_destroy(&image);
   }
}

static void
packed_halves_shared(wink_context *original, wink_surface *surface)
{
   wink_context *spare[HALF_SPARE_CONTEXTS] = {NULL};
   /* Past 32 contexts the driver can't tell all their batches apart. */
   for (int crowded = 0; crowded < 2; ++crowded) {
      for (int i = 0; crowded && i < HALF_SPARE_CONTEXTS; ++i)
         spare[i] = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "packed halves");
      wink_context *pair[2] = {
         shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "packed halves"),
         shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "packed halves"),
      };
      for (int levels = 1; pair[0] && pair[1] && levels <= HALF_LEVELS; ++levels)
         packed_halves_between(pair, surface, levels, crowded ? " of 34 contexts" : " of two contexts");
      wink_make_current(original, surface, surface);
      for (int i = 0; i < 2; ++i)
         if (pair[i])
            wink_context_destroy(pair[i]);
   }
   for (int i = 0; i < HALF_SPARE_CONTEXTS; ++i)
      if (spare[i])
         wink_context_destroy(spare[i]);
}

/* One image in the vertex shader of one draw and in the fragment shader of the
 * next, or the other way round. The vertex shader's stores run in a dispatch
 * before the draw, and what the draw itself loads comes from the texture. The
 * fragment shader writes to the buffer. */
static void
packed_image_turns(void)
{
   static const char read_vs[] = "#version 430 core\n"
      "layout(rgba8ui, binding = 0) uniform uimage2D image;\n"
      "void main() {\n"
      "  vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;\n"
      "  imageStore(image, ivec2(1, 0), uvec4(9u));\n"
      "  gl_Position = vec4(imageLoad(image, ivec2(0)).r == 7u ? corner : vec2(3.0), 0.0, 1.0);\n"
      "}\n";
   static const char write_fs[] = "#version 430 core\n"
      "layout(rgba8ui, binding = 0) uniform uimage2D image;\nout vec4 color;\n"
      "void main() { color = vec4(0.0, 0.0, 1.0, 1.0);"
      " imageStore(image, ivec2(2, 0), imageLoad(image, ivec2(2, 0)) + 1u); }\n";
   static const char red_fs[] = "#version 430 core\nout vec4 color;\nvoid main() { color = vec4(1.0, 0.0, 0.0, 1.0); }\n";
   enum { TURNS = 6 };
   static const uint8_t texels[4][4] = {{7}};
   GLuint image, vao;
   p_glGenTextures(1, &image);
   p_glBindTexture(GL_TEXTURE_2D, image);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8UI, 4, 1);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 1, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, texels);
   const GLuint programs[2] = {link_program(read_vs, red_fs, "packed turns read"),
                               link_program(half_vs, write_fs, "packed turns write")};
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glDisable(GL_DEPTH_TEST);
   p_glViewport(0, 0, W, H);
   p_glScissor(0, 0, 1, 1);
   p_glBindImageTexture(0, image, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA8UI);
   for (int turn = 0; turn < TURNS; ++turn) {
      p_glClearColor(0.0f, 1.0f, 0.0f, 1.0f);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      for (int draw = 0; draw < 2; ++draw) {
         const int writes = (turn + draw) & 1;
         p_glUseProgram(programs[writes]);
         if (writes)
            p_glEnable(GL_SCISSOR_TEST);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
         p_glDisable(GL_SCISSOR_TEST);
      }
      uint8_t px[4];
      read_center(px, W, H);
      CHECK(near(px, 255, 0, 0), "packed turns: turn %d shows %u,%u,%u", turn, px[0], px[1], px[2]);
   }
   uint8_t got[4][4] = {{0}};
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, got);
   CHECK(got[0][0] == 7 && got[1][0] == 9 && got[2][0] == TURNS && got[3][0] == 0,
         "packed turns: the image holds %u, %u, %u and %u, not 7, 9, %d and 0", got[0][0], got[1][0],
         got[2][0], got[3][0], TURNS);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed turns: context failed");
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glUseProgram(0);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   for (int i = 0; i < 2; ++i)
      p_glDeleteProgram(programs[i]);
   p_glDeleteTextures(1, &image);
}

/* The other shapes a texture has, views that start inside one, and texels that
 * are stored wider than GL counts them. */
enum { SHAPE_SIZE = 4, SHAPE_DEPTH = 6, SHAPE_WORDS = SHAPE_SIZE * SHAPE_SIZE * SHAPE_DEPTH };

struct half_shape {
   const char *name;
   GLenum target, internal, format, type;
   const char *image, *at;
   int rows;
   int skipped; /* layers of the texture before the ones the shader's view has */
};

struct half_step {
   struct half_texel at;
   bool upload;
};

static int
half_shape_word(const struct half_shape *shape, struct half_texel at)
{
   return (at.layer * shape->rows + at.y) * SHAPE_SIZE + at.x;
}

static void
half_shape_upload(const struct half_shape *shape, struct half_texel at, int width, int height,
                  const uint32_t *words)
{
   if (shape->target == GL_TEXTURE_1D_ARRAY)
      p_glTexSubImage2D(shape->target, 0, at.x, at.layer, width, 1, shape->format, shape->type, words);
   else if (shape->target == GL_TEXTURE_CUBE_MAP)
      p_glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + at.layer, 0, at.x, at.y, width, height,
                        shape->format, shape->type, words);
   else
      p_glTexSubImage3D(shape->target, 0, at.x, at.y, at.layer, width, height, 1,
                        shape->format, shape->type, words);
}

static GLuint
half_shape_texture(const struct half_shape *shape, const uint32_t words[SHAPE_WORDS])
{
   GLuint texture;
   p_glGenTextures(1, &texture);
   p_glBindTexture(shape->target, texture);
   if (shape->target == GL_TEXTURE_1D_ARRAY)
      p_glTexStorage2D(shape->target, 1, shape->internal, SHAPE_SIZE, SHAPE_DEPTH);
   else if (shape->target == GL_TEXTURE_CUBE_MAP)
      p_glTexStorage2D(shape->target, 1, shape->internal, SHAPE_SIZE, SHAPE_SIZE);
   else
      p_glTexStorage3D(shape->target, 1, shape->internal, SHAPE_SIZE, shape->rows, SHAPE_DEPTH);
   for (int layer = 0; layer < SHAPE_DEPTH; ++layer) {
      const struct half_texel at = {.layer = layer};
      half_shape_upload(shape, at, SHAPE_SIZE, shape->rows, words + half_shape_word(shape, at));
   }
   return texture;
}

/* The driver keeps a 16-bit image that is only written in a texture, so this one
 * is read as well. What it reads adds nothing. */
static GLuint
half_shape_program(const struct half_shape *shape)
{
   const bool norm = shape->internal == GL_RG16;
   char source[512];
   snprintf(source, sizeof(source),
            HALF_COMPUTE HALF_WHERE "layout(%s, binding = 0) uniform %s image;\n"
            "void main() { %s(image, %s, %s); }\n",
            norm ? "rg16" : "r32ui", shape->image, norm ? "imageStore" : "imageAtomicExchange", shape->at,
            norm ? "vec4(unpackUnorm2x16(value + uint(imageLoad(image, at).x * 0.5)), 0.0, 1.0)" : "value");
   return view_compute_program(source);
}

static void
half_shape_get(const struct half_shape *shape, uint32_t got[SHAPE_WORDS])
{
   if (shape->target != GL_TEXTURE_CUBE_MAP) {
      p_glGetTexImage(shape->target, 0, shape->format, shape->type, got);
      return;
   }
   for (int face = 0; face < SHAPE_DEPTH; ++face)
      p_glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, shape->format, shape->type,
                      got + face * SHAPE_SIZE * SHAPE_SIZE);
}

static void
packed_half_shape(const struct half_shape *shape)
{
   /* Two texels of a layer by the shader with an upload to it in between, and
    * then an upload that nothing but the read follows. */
   static const struct half_step steps[] = {
      {{0, 3, 1, 0}, false}, {{0, 3, 2, 0}, true}, {{0, 3, 3, 0}, false},
      {{0, 5, 0, 0}, false}, {{0, 5, 1, 0}, true},
   };
   uint32_t want[SHAPE_WORDS], got[SHAPE_WORDS] = {0};
   for (int i = 0; i < SHAPE_WORDS; ++i)
      want[i] = 0x01000100u + i;
   const GLuint program = half_shape_program(shape);
   const GLuint texture = half_shape_texture(shape, want);
   GLuint view = texture;
   if (shape->skipped) {
      p_glGenTextures(1, &view);
      p_glTextureView(view, shape->target, texture, shape->internal, 0, 1, shape->skipped,
                      SHAPE_DEPTH - shape->skipped);
   }
   p_glBindImageTexture(0, view, 0, GL_TRUE, 0, GL_READ_WRITE, shape->internal);
   for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
      struct half_texel at = steps[i].at;
      uint32_t *word = &want[half_shape_word(shape, at)];
      *word = 0x02000200u + i;
      if (steps[i].upload) {
         half_shape_upload(shape, at, 1, 1, word);
         continue;
      }
      at.layer -= shape->skipped;
      half_use_program(program, at, *word);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   }
   half_shape_get(shape, got);
   const int total = SHAPE_SIZE * shape->rows * SHAPE_DEPTH;
   int bad = 0;
   while (bad < total && got[bad] == want[bad])
      ++bad;
   CHECK(bad == total, "packed halves of a %s texture: texel %d is %08x, wanted %08x", shape->name,
         bad, got[bad % SHAPE_WORDS], want[bad % SHAPE_WORDS]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(),
         "packed halves of a %s texture: context failed", shape->name);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glBindTexture(shape->target, 0);
   p_glUseProgram(0);
   if (view != texture)
      p_glDeleteTextures(1, &view);
   p_glDeleteTextures(1, &texture);
   p_glDeleteProgram(program);
}

static void
packed_half_shapes(void)
{
   static const struct half_shape shapes[] = {
      {"1D array", GL_TEXTURE_1D_ARRAY, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, "uimage1DArray", "at.xz", 1, 0},
      {"3D", GL_TEXTURE_3D, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, "uimage3D", "at", SHAPE_SIZE, 0},
      {"cube", GL_TEXTURE_CUBE_MAP, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, "uimageCube", "at", SHAPE_SIZE, 0},
      {"viewed", GL_TEXTURE_2D_ARRAY, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, "uimage2DArray", "at", SHAPE_SIZE, 2},
      {"rg16", GL_TEXTURE_2D_ARRAY, GL_RG16, GL_RG, GL_UNSIGNED_SHORT, "image2DArray", "at", SHAPE_SIZE, 0},
   };
   for (unsigned i = 0; i < sizeof(shapes) / sizeof(shapes[0]); ++i)
      packed_half_shape(&shapes[i]);
}

/* GL_OUT_OF_MEMORY once, and nothing after it. */
static bool
ran_out_of_memory(void)
{
   const GLenum first = p_glGetError();
   return first == GL_OUT_OF_MEMORY && p_glGetError() == GL_NO_ERROR;
}

/* What the framebuffer shows after a draw with `program` over green. */
static bool
draw_shows(GLuint program, const uint8_t want[4])
{
   uint8_t px[4] = {0};
   p_glClearColor(0.0f, 1.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glUseProgram(program);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   return !memcmp(px, want, sizeof(px));
}

static GLuint
word_array(int height, int layers, uint32_t first, uint32_t last)
{
   GLuint texture = 0;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32UI, 1, height, layers);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, height - 1, layers - 1, 1, 1, 1,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, &last);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 1, 1, 1,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, &first);
   return texture;
}

static uint32_t
word_at(GLuint texture, int y, int layer)
{
   uint32_t word = 0;
   GLuint framebuffer = 0;
   p_glGenFramebuffers(1, &framebuffer);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
   p_glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
   p_glReadPixels(0, y, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &word);
   p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &framebuffer);
   return word;
}

/* An image a shader has atomics on goes through a buffer with its rows padded
 * to 256 bytes. For this one, a texel wide, all layers together are more than
 * any device binds, and even a single layer needs the whole buffer, which no
 * device makes. The dispatch or draw is dropped with GL_OUT_OF_MEMORY, and
 * whatever comes next still runs. A vertex shader's stores run on their own, and
 * the draw goes ahead without them. */
static void
packed_buffer_past_the_limit(void)
{
#define ATOMIC "layout(r32ui, binding = 0) uniform uimage2DArray words;\n"
#define ADD "imageAtomicAdd(words, ivec3(0), 5u);"
#define TRIANGLE "vec4(vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0, 0.0, 1.0)"
   static const char plain_vs[] = "#version 430 core\nvoid main() { gl_Position = " TRIANGLE "; }\n";
   static const char plain_fs[] =
      "#version 430 core\nout vec4 color;\nvoid main() { color = vec4(1.0, 0.0, 0.0, 1.0); }\n";
   static const char atomic_vs[] =
      "#version 430 core\n" ATOMIC "void main() { " ADD " gl_Position = " TRIANGLE "; }\n";
   static const char atomic_gs[] =
      "#version 430 core\nlayout(triangles) in;\nlayout(triangle_strip, max_vertices = 3) out;\n" ATOMIC
      "void main() { " ADD " for (int i = 0; i < 3; ++i) { gl_Position = gl_in[i].gl_Position; EmitVertex(); } }\n";
   static const char atomic_fs[] =
      "#version 430 core\n" ATOMIC "out vec4 color;\n"
      "void main() { " ADD " color = vec4(1.0, 0.0, 0.0, 1.0); }\n";
   static const char atomic_cs[] =
      "#version 430 core\nlayout(local_size_x = 1) in;\n" ATOMIC "void main() { " ADD " }\n";
   static const char layer_cs[] =
      "#version 430 core\nlayout(local_size_x = 1) in;\nlayout(r32ui, binding = 0) uniform uimage2D words;\n"
      "void main() { imageAtomicAdd(words, ivec2(0), 5u); }\n";
   static const uint8_t red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255};
   enum { ROW = 256, HEIGHT_MAX = 16384 };

   GLint height = 0, layers_max = 0;
   p_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &height);
   p_glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &layers_max);
   height = height < HEIGHT_MAX ? height : HEIGHT_MAX;
   const int layers = (int)((UINT64_C(1) << 32) / ((uint64_t)ROW * height)) + 1;
   CHECK(layers <= layers_max, "packed limit: %d layers of %d, but the most is %d", layers, height, layers_max);
   if (layers > layers_max)
      return;

   const GLuint huge = word_array(height, layers, 7, 9), small = word_array(1, 1, 7, 7);
   const GLuint compute = view_compute_program(atomic_cs), one_layer = view_compute_program(layer_cs);
   const struct {
      const char *stage;
      GLuint program;
      const uint8_t *shows;
   } draws[] = {
      {"fragment", link_program(plain_vs, atomic_fs, "packed limit fragment"), green},
      {"vertex", link_program(atomic_vs, plain_fs, "packed limit vertex"), red},
      {"geometry", link_program(plain_vs, plain_fs, "packed limit geometry"), green},
   };
   const GLuint geometry = compile(GL_GEOMETRY_SHADER, atomic_gs);
   p_glAttachShader(draws[2].program, geometry);
   p_glLinkProgram(draws[2].program);
   p_glDeleteShader(geometry);
   const GLuint plain = link_program(plain_vs, plain_fs, "packed limit plain");
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glDisable(GL_DEPTH_TEST);
   p_glViewport(0, 0, W, H);
   CHECK(p_glGetError() == GL_NO_ERROR, "packed limit: the texture itself was refused");

   p_glBindImageTexture(0, huge, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
   for (int turn = 0; turn < 2; ++turn) {
      p_glUseProgram(compute);
      p_glDispatchCompute(1, 1, 1);
      CHECK(ran_out_of_memory(), "packed limit: dispatch %d raised no single GL_OUT_OF_MEMORY", turn);
   }
   for (unsigned i = 0; i < sizeof(draws) / sizeof(draws[0]); ++i) {
      CHECK(draw_shows(draws[i].program, draws[i].shows), "packed limit: the %s draw shows the wrong color",
            draws[i].stage);
      CHECK(ran_out_of_memory(), "packed limit: the %s draw raised no single GL_OUT_OF_MEMORY", draws[i].stage);
      CHECK(draw_shows(plain, red), "packed limit: nothing draws after the %s draw", draws[i].stage);
   }

   p_glBindImageTexture(0, huge, 0, GL_FALSE, layers - 1, GL_READ_WRITE, GL_R32UI);
   p_glUseProgram(one_layer);
   p_glDispatchCompute(1, 1, 1);
   CHECK(ran_out_of_memory(), "packed limit: one layer raised no single GL_OUT_OF_MEMORY");

   p_glBindImageTexture(0, small, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
   p_glUseProgram(compute);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
   CHECK(word_at(small, 0, 0) == 12, "packed limit: a small image holds %u, not 12", word_at(small, 0, 0));
   CHECK(word_at(huge, 0, 0) == 7 && word_at(huge, height - 1, layers - 1) == 9 && word_at(huge, 0, layers - 1) == 0,
         "packed limit: the image holds %u, %u and %u, not 7, 9 and 0", word_at(huge, 0, 0),
         word_at(huge, height - 1, layers - 1), word_at(huge, 0, layers - 1));
   CHECK(p_glGetError() == GL_NO_ERROR, "packed limit: a GL error was left");

   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glDeleteTextures(1, &huge);
   p_glDeleteTextures(1, &small);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glUseProgram(0);
   p_glDeleteProgram(compute);
   p_glDeleteProgram(one_layer);
   p_glDeleteProgram(plain);
   for (unsigned i = 0; i < sizeof(draws) / sizeof(draws[0]); ++i)
      p_glDeleteProgram(draws[i].program);
#undef TRIANGLE
#undef ADD
#undef ATOMIC
}

#ifdef __wasi__
extern uint64_t *wink_test_storage_binding_size;

/* What the device binds is the limit for a packed image, and not what GL is told
 * about its own buffers. It counts for the layers that are bound, and their
 * buffer can be larger. Only the context that asked for more hears of it. */
static void
packed_binding_at_the_limit(wink_context *original, wink_surface *surface)
{
#define ADD_TO(kind, at)                                                                                  \
   "#version 430 core\nlayout(local_size_x = 1) in;\nlayout(r32ui, binding = 0) uniform " kind " words;\n" \
   "void main() { imageAtomicAdd(words, " at ", 5u); }\n"
   enum { ROW = 256, HEIGHT = 16, LAYERS = 4, LAYER = ROW * HEIGHT };
   static const struct {
      uint64_t limit;
      bool whole, fits;
   } cases[] = {
      {LAYERS * LAYER, true, true}, {LAYERS * LAYER - 1, true, false}, {LAYER, false, true}, {LAYER - 1, false, false},
   };
   WGPULimits limits = WGPU_LIMITS_INIT;
   const uint64_t own = *wink_test_storage_binding_size;
   CHECK(wgpuDeviceGetLimits(wink_webgpu_device(), &limits) == WGPUStatus_Success &&
         own == limits.maxStorageBufferBindingSize, "packed binding: the driver allows %llu bytes and the device %llu",
         (unsigned long long)own, (unsigned long long)limits.maxStorageBufferBindingSize);
   wink_context *other = shared_context_flags(original, WINK_CONTEXT_RELEASE_NONE, "packed binding");
   if (!other)
      return;
   wink_make_current(other, surface, surface);
   CHECK(p_glGetError() == GL_NO_ERROR, "packed binding: the other context starts with an error");
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      wink_make_current(original, surface, surface);
      const GLuint program = view_compute_program(cases[i].whole ? ADD_TO("uimage2DArray", "ivec3(0)")
                                                                : ADD_TO("uimage2D", "ivec2(0)"));
      const GLuint words = word_array(HEIGHT, LAYERS, 7, 9);
      p_glBindImageTexture(0, words, 0, cases[i].whole, 0, GL_READ_WRITE, GL_R32UI);
      p_glUseProgram(program);
      *wink_test_storage_binding_size = cases[i].limit;
      p_glDispatchCompute(1, 1, 1);
      p_glFinish();
      *wink_test_storage_binding_size = own;
      wink_make_current(other, surface, surface);
      CHECK(p_glGetError() == GL_NO_ERROR && p_glGetError() == GL_NO_ERROR,
            "packed binding %u: another context got the error", i);
      wink_make_current(original, surface, surface);
      CHECK(cases[i].fits ? p_glGetError() == GL_NO_ERROR : ran_out_of_memory(), "packed binding %u: %s", i,
            cases[i].fits ? "an error for one that fits" : "not one GL_OUT_OF_MEMORY");
      p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
      const uint32_t first = word_at(words, 0, 0), last = word_at(words, HEIGHT - 1, LAYERS - 1);
      CHECK(first == (cases[i].fits ? 12 : 7) && last == 9, "packed binding %u: the image holds %u and %u", i, first,
            last);
      p_glUseProgram(0);
      p_glDeleteProgram(program);
      p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      p_glDeleteTextures(1, &words);
   }
   wink_context_destroy(other);
#undef ADD_TO
}
#endif

/* A coordinate outside a packed image names no texel. In the buffer it can be
 * the address of another one: a row is padded to 64 words, and the next layer
 * comes right after the last row. */
enum { BOUNDS_WIDTH = 5, BOUNDS_HEIGHT = 2, BOUNDS_LAYERS = 3, BOUNDS_RESULTS = 4 };
#define BOUNDS_BLOCK "layout(std430, binding = 0) buffer Results { uint got[4]; };\nuniform ivec3 at;\n"

static void
bounds_probe(GLuint program, GLuint results, const int at[3], const char *label)
{
   static const uint32_t marks[BOUNDS_RESULTS] = {77, 77, 77, 77};
   uint32_t got[BOUNDS_RESULTS] = {0};
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(marks), marks, GL_DYNAMIC_DRAW);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glUseProgram(program);
   p_glUniform3i(p_glGetUniformLocation(program, "at"), at[0], at[1], at[2]);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
   CHECK(!got[0] && !got[1] && !got[2] && !got[3], "packed bounds: %s at %d,%d,%d gives %u, %u, %u and %u, not zeros",
         label, at[0], at[1], at[2], got[0], got[1], got[2], got[3]);
}

static void
packed_image_bounds(void)
{
   static const char words_cs[] = HALF_COMPUTE BOUNDS_BLOCK HALF_IMAGE "uniform uimage2DArray image;\n"
      "void main() { got[0] = imageAtomicAdd(image, at, 100u); got[1] = imageLoad(image, at).r;\n"
      "imageStore(image, at, uvec4(200u)); got[2] = imageAtomicCompSwap(image, at, 200u, 300u);\n"
      "got[3] = imageLoad(image, at).r; }\n";
   static const char bytes_cs[] = HALF_COMPUTE BOUNDS_BLOCK "layout(r8ui, binding = 0) uniform uimage2DArray image;\n"
      "void main() { got[0] = imageLoad(image, at).r; imageStore(image, at, uvec4(200u));\n"
      "got[1] = got[2] = got[3] = imageLoad(image, at).r; }\n";
   static const struct {
      const char *label, *source;
      GLenum format;
   } images[] = {{"r32ui", words_cs, GL_R32UI}, {"r8ui", bytes_cs, GL_R8UI}};
   static const int outside[][3] = {
      {BOUNDS_WIDTH, 0, 0}, {64, 0, 0}, {256, 0, 0}, {0, BOUNDS_HEIGHT, 0}, {0, 0, BOUNDS_LAYERS},
      {-1, 1, 1}, {0, -1, 1}, {0, 0, -1}, {1 << 30, 0, 0},
   };
   uint32_t want[BOUNDS_WIDTH * BOUNDS_HEIGHT * BOUNDS_LAYERS];
   for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); ++i)
      want[i] = i + 1;
   GLuint results;
   p_glGenBuffers(1, &results);
   for (unsigned i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
      GLuint texture;
      p_glGenTextures(1, &texture);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
      p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, images[i].format, BOUNDS_WIDTH, BOUNDS_HEIGHT, BOUNDS_LAYERS);
      p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, BOUNDS_WIDTH, BOUNDS_HEIGHT, BOUNDS_LAYERS,
                        GL_RED_INTEGER, GL_UNSIGNED_INT, want);
      const GLuint program = view_compute_program(images[i].source);
      p_glBindImageTexture(0, texture, 0, GL_TRUE, 0, GL_READ_WRITE, images[i].format);
      for (unsigned at = 0; at < sizeof(outside) / sizeof(outside[0]); ++at)
         bounds_probe(program, results, outside[at], images[i].label);
      uint32_t got[sizeof(want) / sizeof(want[0])] = {0};
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      for (unsigned at = 0; at < sizeof(want) / sizeof(want[0]); ++at)
         CHECK(got[at] == want[at], "packed bounds: texel %u of the %s image is %u, not %u", at,
               images[i].label, got[at], want[at]);
      p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_WRITE, images[i].format);
      bounds_probe(program, results, (const int[3]){0, 0, 0}, "no image");
      p_glUseProgram(0);
      p_glDeleteProgram(program);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      p_glDeleteTextures(1, &texture);
   }
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glDeleteBuffers(1, &results);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed bounds: context failed");
}

/* Plain stores after atomics on the same image, which has one level. They
 * belong in the buffer that the atomics use while that has the newest texels,
 * and in the texture otherwise. */
enum { PACKED_WIDTH = 4, PACKED_HEIGHT = 2, PACKED_LAYERS = 3, PACKED_TEXELS = 24 };

struct packed_store_image {
   GLuint texture;
   uint32_t want[PACKED_TEXELS];
};

struct packed_store_programs {
   GLuint swap, store, any, layer, across, pair;
};

static struct half_texel
packed_store_at(int x, int y, int layer)
{
   return (struct half_texel){.x = x, .y = y, .layer = layer};
}

static void
packed_store_image_create(struct packed_store_image *image, uint32_t first)
{
   for (int i = 0; i < PACKED_TEXELS; ++i)
      image->want[i] = first + i;
   p_glGenTextures(1, &image->texture);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_R32UI, PACKED_WIDTH, PACKED_HEIGHT, PACKED_LAYERS);
   /* With the default filters an integer texture is incomplete. */
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, PACKED_WIDTH, PACKED_HEIGHT, PACKED_LAYERS,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, image->want);
}

/* Runs one of the programs on the texel with this index and expects this many
 * copies between the texture and the buffer for it. */
static void
packed_store_run(struct packed_store_image *image, GLuint program, int index, uint32_t value, unsigned copies,
          const char *label)
{
   const uint64_t before = wink_test_packed_copies();
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glBindImageTexture(0, image->texture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
   half_use_program(program, packed_store_at(index % PACKED_WIDTH, index / PACKED_WIDTH % PACKED_HEIGHT,
                                      index / (PACKED_WIDTH * PACKED_HEIGHT)), value);
   p_glDispatchCompute(1, 1, 1);
   image->want[index] = value;
   const unsigned made = (unsigned)(wink_test_packed_copies() - before);
   CHECK(made == copies, "packed stores: %s made %u copies, not %u", label, made, copies);
}

static void
packed_store_holds(const struct packed_store_image *image, const char *label)
{
   uint32_t got[PACKED_TEXELS] = {0};
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image->texture);
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   for (int i = 0; i < PACKED_TEXELS; ++i)
      CHECK(got[i] == image->want[i], "packed stores: texel %d after %s is %u, not %u", i, label, got[i],
            image->want[i]);
}

static void
packed_store_programs_create(struct packed_store_programs *programs)
{
   programs->swap = view_compute_program(HALF_COMPUTE HALF_WHERE HALF_IMAGE "uniform uimage2DArray image;\n"
      "void main() { " HALF_SWAP_ONE " }\n");
   programs->store = view_compute_program(HALF_COMPUTE HALF_WHERE HALF_IMAGE
      "writeonly uniform uimage2DArray image;\nvoid main() { imageStore(image, at, uvec4(value)); }\n");
   programs->any = view_compute_program(HALF_COMPUTE HALF_WHERE
      "layout(binding = 0) writeonly uniform uimage2DArray image;\n"
      "void main() { imageStore(image, at, uvec4(value)); }\n");
   programs->layer = view_compute_program(HALF_COMPUTE HALF_WHERE HALF_IMAGE
      "writeonly uniform uimage2D image;\nvoid main() { imageStore(image, at.xy, uvec4(value)); }\n");
   programs->across = view_compute_program(HALF_COMPUTE HALF_WHERE HALF_IMAGE
      "readonly uniform uimage2D from;\nlayout(r32ui, binding = 1) writeonly uniform uimage2D to;\n"
      "void main() { imageStore(to, at.xy, imageLoad(from, at.xy) + value); }\n");
   programs->pair = view_compute_program(HALF_COMPUTE HALF_WHERE HALF_IMAGE
      "writeonly uniform uimage2DArray one;\nlayout(r32ui, binding = 1) writeonly uniform uimage2DArray other;\n"
      "void main() { imageStore(one, at, uvec4(value)); imageStore(other, at + ivec3(1, 0, 0), uvec4(value + 1u)); }\n");
}

/* The same program goes back and forth between an image whose newest texels are
 * in the buffer and one that never had a buffer. */
static void
packed_stores_by_turns(const struct packed_store_programs *programs)
{
   struct packed_store_image images[2];
   packed_store_image_create(&images[0], 1000);
   packed_store_image_create(&images[1], 2000);
   for (int turn = 0; turn < 6; ++turn) {
      packed_store_run(&images[0], programs->swap, turn, 3000 + turn, turn == 0, "an atomic between stores");
      packed_store_run(&images[0], programs->store, 8 + turn, 4000 + turn, 0, "a store to the buffer");
      packed_store_run(&images[1], programs->store, 16 + turn, 5000 + turn, 0, "a store to an image without a buffer");
      /* Without a format it is compiled for the image in both cases. */
      packed_store_run(&images[0], programs->any, 14 + turn, 6000 + turn, 0, "a store without a format to the buffer");
      packed_store_run(&images[1], programs->any, 8 + turn, 7000 + turn, 0, "a store without a format and a buffer");
   }
   packed_store_holds(&images[0], "turns with another image");
   packed_store_holds(&images[1], "turns as the other image");
   for (int i = 0; i < 2; ++i)
      p_glDeleteTextures(1, &images[i].texture);
}

/* Two units of one shader on one image. */
static void
packed_stores_shared(const struct packed_store_programs *programs, struct packed_store_image *image)
{
   enum { LAYER = PACKED_WIDTH * PACKED_HEIGHT, AT = 5, FROM = 0, TO = 2 };
   packed_store_run(image, programs->swap, AT, 100, 0, "an atomic before two units");
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glBindImageTexture(0, image->texture, 0, GL_FALSE, FROM, GL_READ_ONLY, GL_R32UI);
   p_glBindImageTexture(1, image->texture, 0, GL_FALSE, TO, GL_WRITE_ONLY, GL_R32UI);
   half_use_program(programs->across, packed_store_at(AT % PACKED_WIDTH, AT / PACKED_WIDTH, 0), 11);
   p_glDispatchCompute(1, 1, 1);
   image->want[TO * LAYER + AT] = image->want[AT] + 11;
   packed_store_holds(image, "a copy from one layer to another");

   packed_store_run(image, programs->swap, AT, 101, 1, "an atomic before two stores");
   p_glBindImageTexture(1, image->texture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_R32UI);
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   half_use_program(programs->pair, packed_store_at(1, 1, 1), 200);
   p_glDispatchCompute(1, 1, 1);
   image->want[LAYER + PACKED_WIDTH + 1] = 200;
   image->want[LAYER + PACKED_WIDTH + 2] = 201;
   packed_store_holds(image, "two stores through two units");
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
}

/* A shader's storage blocks and the buffers of its images can be more than the
 * device lets one stage have. The images past that number are stored to as
 * textures. GL offers fewer blocks than some devices have buffers, so one image
 * isn't enough to get there. */
enum { CROWD_IMAGES = 6, CROWD_FEWEST = 7, CROWD_MOST = 16 };

static GLuint
crowd_blocks(GLenum limit, int *most)
{
   static const uint32_t ones[CROWD_MOST] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
   GLint offered = 0;
   GLuint buffer;
   p_glGetIntegerv(limit, &offered);
   *most = offered < CROWD_MOST ? offered : CROWD_MOST;
   p_glGenBuffers(1, &buffer);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(ones), ones, GL_STATIC_DRAW);
   return buffer;
}

static void
crowd_images_create(struct packed_store_image images[CROWD_IMAGES], const struct packed_store_programs *programs, bool atomics)
{
   for (int i = 0; i < CROWD_IMAGES; ++i) {
      packed_store_image_create(&images[i], 100 * i);
      if (atomics)
         packed_store_run(&images[i], programs->swap, PACKED_TEXELS - 1, 100 * i + PACKED_TEXELS - 1, 1,
                   "an atomic before a crowded shader");
   }
}

static GLuint
crowded_store_program(int blocks)
{
   char source[4096];
   int used = snprintf(source, sizeof(source), HALF_COMPUTE HALF_WHERE);
   for (int i = 0; i < CROWD_IMAGES; ++i)
      used += snprintf(source + used, sizeof(source) - used,
                       "layout(r32ui, binding = %d) writeonly uniform uimage2DArray image%d;\n", i, i);
   for (int i = 0; i < blocks; ++i)
      used += snprintf(source + used, sizeof(source) - used,
                       "layout(std430, binding = %d) readonly buffer Block%d { uint word%d; };\n", i, i, i);
   used += snprintf(source + used, sizeof(source) - used, "void main() { uint sum = value");
   for (int i = 0; i < blocks; ++i)
      used += snprintf(source + used, sizeof(source) - used, " + word%d", i);
   used += snprintf(source + used, sizeof(source) - used, ";");
   for (int i = 0; i < CROWD_IMAGES; ++i)
      used += snprintf(source + used, sizeof(source) - used, " imageStore(image%d, at, uvec4(sum + %du));", i, i);
   snprintf(source + used, sizeof(source) - used, " }\n");
   return view_compute_program(source);
}

static void
packed_stores_without_room(const struct packed_store_programs *programs)
{
   int most;
   const GLuint buffer = crowd_blocks(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &most);
   for (int blocks = CROWD_FEWEST; blocks <= most; ++blocks) {
      const GLuint program = crowded_store_program(blocks);
      uint32_t got[2][CROWD_IMAGES][PACKED_TEXELS] = {{{0}}};
      for (int atomics = 0; atomics < 2; ++atomics) {
         struct packed_store_image images[CROWD_IMAGES];
         crowd_images_create(images, programs, atomics);
         p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
         for (int i = 0; i < blocks; ++i)
            p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffer);
         for (int i = 0; i < CROWD_IMAGES; ++i)
            p_glBindImageTexture(i, images[i].texture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_R32UI);
         half_use_program(program, packed_store_at(3, 0, 2), 500);
         p_glDispatchCompute(1, 1, 1);
         p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
         for (int i = 0; i < CROWD_IMAGES; ++i) {
            p_glBindTexture(GL_TEXTURE_2D_ARRAY, images[i].texture);
            p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got[atomics][i]);
            p_glDeleteTextures(1, &images[i].texture);
         }
      }
      for (int i = 0; i < CROWD_IMAGES; ++i)
         CHECK(!memcmp(got[0][i], got[1][i], sizeof(got[0][i])),
               "packed stores: beside %d blocks image %d gets %u after an atomic and %u without one", blocks, i,
               got[1][i][19], got[0][i][19]);
      for (int i = 0; blocks == CROWD_FEWEST && i < CROWD_IMAGES; ++i)
         CHECK(got[1][i][19] == 500u + blocks + i && got[1][i][23] == 100u * i + 23,
               "packed stores: beside %d blocks image %d gets %u and keeps %u", blocks, i, got[1][i][19],
               got[1][i][23]);
      p_glUseProgram(0);
      p_glDeleteProgram(program);
   }
   for (int i = 0; i < most; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   for (int i = 1; i < CROWD_IMAGES; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glDeleteBuffers(1, &buffer);
}

/* One dispatch that counts through one image unit and stores through another,
 * to different texels of one level. An rg16 image is wider in the driver than the
 * words that are counted, so its stores can be lost, but nothing else. */
static void
packed_stores_joined(int levels, GLenum format, const char *declaration, const char *stored)
{
   enum { TEXELS = PACKED_WIDTH * PACKED_HEIGHT, LAYER = 1, COUNTED = 0, STORED = PACKED_WIDTH + 1, FIRST = 700 };
   char source[600];
   snprintf(source, sizeof(source), HALF_COMPUTE HALF_WHERE HALF_IMAGE "uniform uimage2D counters;\n%s;\n"
            "void main() { imageAtomicAdd(counters, ivec2(0, 0), 1u); imageStore(other, ivec2(1, 1), %s); }\n",
            declaration, stored);
   const GLuint program = view_compute_program(source);
   uint32_t want[PACKED_LAYERS][TEXELS], got[PACKED_LAYERS][TEXELS] = {{0}};
   for (int i = 0; i < PACKED_LAYERS * TEXELS; ++i)
      want[i / TEXELS][i % TEXELS] = FIRST + i;
   const int level = levels - 1;
   GLuint texture, view;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glTexStorage3D(GL_TEXTURE_2D_ARRAY, levels, GL_R32UI, PACKED_WIDTH << level, PACKED_HEIGHT << level, PACKED_LAYERS);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, 0, PACKED_WIDTH, PACKED_HEIGHT, PACKED_LAYERS,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, want);
   p_glGenTextures(1, &view);
   p_glTextureView(view, GL_TEXTURE_2D_ARRAY, texture, format, 0, levels, 0, PACKED_LAYERS);
   for (int turn = 0; turn < 3; ++turn) {
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      p_glBindImageTexture(0, texture, level, GL_FALSE, LAYER, GL_READ_WRITE, GL_R32UI);
      p_glBindImageTexture(1, view, level, GL_FALSE, LAYER, GL_READ_WRITE, format);
      half_use_program(program, packed_store_at(0, 0, 0), 0x3f800000u + turn);
      p_glDispatchCompute(1, 1, 1);
      want[LAYER][COUNTED] += 1;
      want[LAYER][STORED] = 0x3f800000u + turn;
   }
   p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
   p_glGetTexImage(GL_TEXTURE_2D_ARRAY, level, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   if (format == GL_RG16 && got[LAYER][STORED] == FIRST + LAYER * TEXELS + STORED)
      want[LAYER][STORED] = got[LAYER][STORED];
   for (int i = 0; i < PACKED_LAYERS * TEXELS; ++i)
      CHECK(got[i / TEXELS][i % TEXELS] == want[i / TEXELS][i % TEXELS],
            "packed stores: level %d, atomics beside '%s': texel %d is %x, not %x", level, declaration, i,
            got[i / TEXELS][i % TEXELS], want[i / TEXELS][i % TEXELS]);
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glDeleteTextures(1, &view);
   p_glDeleteTextures(1, &texture);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

#ifdef __wasi__
/* Atomics on one layer beside stores through all of them. One binding can be too
 * small for all the layers, and then the stores go to the texture. */
static void
packed_stores_past_the_binding(void)
{
   enum { ROW = 256, HEIGHT = 16, LAYERS = 4, COUNTED = 1, STORED = 3 };
   const uint64_t own = *wink_test_storage_binding_size;
   const uint64_t limits[] = {own, ROW * HEIGHT * LAYERS, ROW * HEIGHT * LAYERS - 1, ROW * HEIGHT};
   const GLuint program = view_compute_program(HALF_COMPUTE HALF_IMAGE "uniform uimage2D counters;\n"
      "layout(r32ui, binding = 1) writeonly uniform uimage2DArray all;\n"
      "void main() { imageAtomicAdd(counters, ivec2(0), 5u); imageStore(all, ivec3(0, 15, 3), uvec4(42)); }\n");
   for (unsigned i = 0; i < sizeof(limits) / sizeof(limits[0]); ++i) {
      const GLuint texture = word_array(HEIGHT, LAYERS, 7, 9);
      p_glBindImageTexture(0, texture, 0, GL_FALSE, COUNTED, GL_READ_WRITE, GL_R32UI);
      p_glBindImageTexture(1, texture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_R32UI);
      p_glUseProgram(program);
      *wink_test_storage_binding_size = limits[i];
      p_glDispatchCompute(1, 1, 1);
      p_glFinish();
      *wink_test_storage_binding_size = own;
      CHECK(p_glGetError() == GL_NO_ERROR, "packed stores: beside atomics with a binding of %llu bytes: an error",
            (unsigned long long)limits[i]);
      p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
      const uint32_t counted = word_at(texture, 0, COUNTED), stored = word_at(texture, HEIGHT - 1, STORED),
                     kept = word_at(texture, 0, 0);
      CHECK(counted == 5 && stored == 42 && kept == 7,
            "packed stores: beside atomics with a binding of %llu bytes: %u, %u and %u, not 5, 42 and 7",
            (unsigned long long)limits[i], counted, stored, kept);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      p_glDeleteTextures(1, &texture);
   }
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}
#endif

static void
packed_stores(void)
{
   struct packed_store_programs programs;
   struct packed_store_image image;
   packed_store_programs_create(&programs);
   packed_store_image_create(&image, 1);

   packed_store_run(&image, programs.swap, 0, 50, 1, "the first atomic");
   packed_store_run(&image, programs.store, 1, 51, 0, "a store after an atomic");
   packed_store_run(&image, programs.any, 9, 52, 0, "a store without a format");
   packed_store_run(&image, programs.swap, 1, 53, 0, "an atomic after the stores");
   packed_store_run(&image, programs.store, 23, 54, 0, "a store to the last texel");
   packed_store_holds(&image, "atomics and stores");
   packed_store_run(&image, programs.store, 2, 55, 0, "a store once the texture is up to date");
   packed_store_holds(&image, "a store to the texture");

   /* Only the last layer, where the buffer has the newest texels. */
   packed_store_run(&image, programs.swap, 16, 56, 1, "an atomic on the last layer");
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glBindImageTexture(0, image.texture, 0, GL_FALSE, 2, GL_WRITE_ONLY, GL_R32UI);
   half_use_program(programs.layer, packed_store_at(1, 1, 0), 57);
   p_glDispatchCompute(1, 1, 1);
   image.want[21] = 57;
   packed_store_holds(&image, "a store to one layer");

   packed_store_run(&image, programs.swap, 0, 58, 0, "an atomic before stores outside the image");
   static const int outside[][3] = {{PACKED_WIDTH, 0, 0}, {64, 0, 0}, {0, PACKED_HEIGHT, 0}, {0, 0, PACKED_LAYERS}, {-1, 1, 1}};
   for (unsigned i = 0; i < sizeof(outside) / sizeof(outside[0]); ++i) {
      half_use_program(programs.store, packed_store_at(outside[i][0], outside[i][1], outside[i][2]), 59);
      p_glDispatchCompute(1, 1, 1);
   }
   packed_store_holds(&image, "stores outside the image");

   packed_stores_shared(&programs, &image);
   packed_stores_by_turns(&programs);
   packed_stores_without_room(&programs);
#ifdef __wasi__
   packed_stores_past_the_binding();
#endif
   for (int levels = 1; levels <= 2; ++levels) {
      packed_stores_joined(levels, GL_R32UI, "layout(r32ui, binding = 1) writeonly uniform uimage2D other", "uvec4(value)");
      packed_stores_joined(levels, GL_R32UI, "layout(binding = 1) writeonly uniform uimage2D other", "uvec4(value)");
      packed_stores_joined(levels, GL_RGBA8, "layout(rgba8, binding = 1) writeonly uniform image2D other",
                           "unpackUnorm4x8(value)");
      packed_stores_joined(levels, GL_RG16, "layout(rg16, binding = 1) writeonly uniform image2D other",
                           "vec4(unpackUnorm2x16(value), 0, 0)");
      packed_stores_joined(levels, GL_R32F, "layout(r32f, binding = 1) writeonly uniform image2D other",
                           "vec4(uintBitsToFloat(value))");
      packed_stores_joined(levels, GL_R32UI, "layout(r32ui, binding = 1) uniform uimage2D other",
                           "max(imageLoad(other, ivec2(1, 1)), uvec4(value))");
   }
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   const GLuint all[] = {programs.swap, programs.store, programs.any, programs.layer, programs.across, programs.pair};
   for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
      p_glDeleteProgram(all[i]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed stores: context failed");
}

/* What texelFetch and textureSize give for an image whose newest texels are in
 * its buffer has to be what GL says of the texture. */
enum { FETCHES = 12 };

struct buffer_fetch_case {
   const char *label, *body;
   /* The texels that each fetch names, or -1 for one that gives zero. */
   int texels[FETCHES];
   unsigned copies;
};

static const struct buffer_fetch_case buffer_fetch_cases[] = {
   {"every column", "got[i] = texelFetch(source, ivec3(i % 4, i / 4 % 2, i / 8), 0).r;",
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, 0},
   {"an offset", "got[i] = texelFetchOffset(source, ivec3(i % 4, 0, i / 4), 0, ivec2(-1, 1)).r;",
    {-1, 4, 5, 6, -1, 12, 13, 14, -1, 20, 21, 22}, 0},
   {"a column outside", "got[i] = texelFetch(source, ivec3(i < 6 ? i * 32 + 4 : -i, 0, 0), 0).r;",
    {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}, 0},
   {"a row or a layer outside", "got[i] = texelFetch(source, i < 6 ? ivec3(0, i - 3, 1) : ivec3(1, 1, i - 7), 0).r;",
    {-1, -1, -1, 8, 12, -1, -1, 5, 13, 21, -1, -1}, 0},
   {"a level outside", "got[i] = texelFetch(source, ivec3(i % 4, 0, 0), i / 4).r;",
    {0, 1, 2, 3, -1, -1, -1, -1, -1, -1, -1, -1}, 0},
   {"a sample beside a fetch", "got[i] = i < 6 ? texelFetch(source, ivec3(i % 4, i / 4, 2), 0).r"
    " : textureLod(source, vec3((float(i - 6) + 0.5) / 4.0, 0.25, 1.0), 0.0).r;",
    {16, 17, 18, 19, 20, 21, 8, 9, 10, 11, 11, 11}, 1},
};

static GLuint
buffer_fetch_program(const char *body, bool fragment)
{
   char source[1024];
   if (!fragment) {
      snprintf(source, sizeof(source), HALF_COMPUTE
               "layout(std430, binding = 0) buffer Results { uint got[12]; };\nuniform usampler2DArray source;\n"
               "void main() { for (int i = 0; i < 12; ++i) { %s } }\n", body);
      return view_compute_program(source);
   }
   snprintf(source, sizeof(source), "#version 430 core\nuniform usampler2DArray source;\nout uvec4 color;\n"
            "void main() { uint got[12]; int i = int(gl_FragCoord.x); %s color = uvec4(got[i]); }\n", body);
   return link_program(half_vs, source, "packed fetch");
}

/* The words that a program gives for the texture that is bound. */
static void
buffer_fetch_run(const struct half_context *context, GLuint program, GLuint results, bool fragment,
          uint32_t got[FETCHES])
{
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glUseProgram(program);
   if (fragment) {
      half_attach_target(context, FETCHES);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glReadPixels(0, 0, FETCHES, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      return;
   }
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
   p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, FETCHES * sizeof(got[0]), got);
}

static void
buffer_fetch_check(const struct half_context *context, const struct packed_store_programs *programs, GLuint results,
            const struct buffer_fetch_case *test, bool fragment)
{
   const char *stage = fragment ? "draw" : "dispatch";
   const GLuint program = buffer_fetch_program(test->body, fragment);
   struct packed_store_image image;
   packed_store_image_create(&image, 700);
   p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   /* From the texture, from the buffer, and from the texture again. */
   for (int turn = 0; turn < 3; ++turn) {
      if (turn == 1)
         for (int texel = 0; texel < PACKED_TEXELS; texel += 5)
            packed_store_run(&image, programs->swap, texel, 800 + texel, texel == 0, "an atomic before a fetch");
      if (turn == 2) {
         image.want[0] = 900;
         p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, PACKED_WIDTH, PACKED_HEIGHT, PACKED_LAYERS,
                           GL_RED_INTEGER, GL_UNSIGNED_INT, image.want);
      }
      uint32_t got[FETCHES] = {0};
      const uint64_t before = wink_test_packed_copies();
      buffer_fetch_run(context, program, results, fragment, got);
      const unsigned copies = (unsigned)(wink_test_packed_copies() - before);
      if (turn == 1)
         CHECK(copies == test->copies, "packed fetch: a %s with %s made %u copies, not %u", stage,
               test->label, copies, test->copies);
      for (int i = 0; i < FETCHES; ++i) {
         const uint32_t want = test->texels[i] < 0 ? 0 : image.want[test->texels[i]];
         CHECK(got[i] == want, "packed fetch: turn %d, fetch %d of %s in a %s is %u, not %u", turn, i,
               test->label, stage, got[i], want);
      }
   }
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

/* A view of one layer with its channels moved around. An unsigned texture of
 * one channel has 0, 0 and 1 for the others, also outside its edges. */
static void
buffer_fetch_swizzled(const struct half_context *context, const struct packed_store_programs *programs, GLuint results,
               bool fragment)
{
   static const char body[] =
      "ivec2 at = ivec2(i < 4 ? 2 : 4, 1); uvec4 t = texelFetch(source, at, 0);"
      " got[i] = i < 8 ? t[i % 4] : uint(textureSize(source, 0)[i % 2]);";
   static const GLint swizzle[4] = {GL_ALPHA, GL_ONE, GL_RED, GL_GREEN};
   enum { TEXEL = 2 * PACKED_WIDTH * PACKED_HEIGHT + PACKED_WIDTH + 2 };
   char source[1024];
   snprintf(source, sizeof(source), fragment
            ? "#version 430 core\nuniform usampler2D source;\nout uvec4 color;\n"
              "void main() { uint got[12]; int i = int(gl_FragCoord.x); %s color = uvec4(got[i]); }\n"
            : HALF_COMPUTE "layout(std430, binding = 0) buffer Results { uint got[12]; };\nuniform usampler2D source;\n"
              "void main() { for (int i = 0; i < 12; ++i) { %s } }\n", body);
   const GLuint program = fragment ? link_program(half_vs, source, "packed fetch swizzle")
                                   : view_compute_program(source);
   struct packed_store_image image;
   packed_store_image_create(&image, 700);
   GLuint view;
   p_glGenTextures(1, &view);
   p_glTextureView(view, GL_TEXTURE_2D, image.texture, GL_R32UI, 0, 1, 2, 1);
   p_glBindTexture(GL_TEXTURE_2D, view);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   for (int i = 0; i < 4; ++i)
      p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, swizzle[i]);
   uint32_t from_texture[FETCHES] = {0}, got[FETCHES] = {0};
   /* The same texel, first where the texture has it and then where the buffer does. */
   image.want[TEXEL] = 999;
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, image.texture);
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, PACKED_WIDTH, PACKED_HEIGHT, PACKED_LAYERS,
                     GL_RED_INTEGER, GL_UNSIGNED_INT, image.want);
   buffer_fetch_run(context, program, results, fragment, from_texture);
   packed_store_run(&image, programs->swap, TEXEL, 1, 1, "an atomic before a swizzled fetch");
   packed_store_run(&image, programs->swap, TEXEL, 999, 0, "a second atomic before a swizzled fetch");
   const uint64_t before = wink_test_packed_copies();
   buffer_fetch_run(context, program, results, fragment, got);
   const unsigned copies = (unsigned)(wink_test_packed_copies() - before);
   const char *stage = fragment ? "draw" : "dispatch";
   static const uint32_t want[FETCHES] = {1, 1, 999, 0, 1, 1, 0, 0, PACKED_WIDTH, PACKED_HEIGHT, PACKED_WIDTH, PACKED_HEIGHT};
   CHECK(copies == 0, "packed fetch: a swizzled %s made %u copies", stage, copies);
   for (int i = 0; i < FETCHES; ++i)
      CHECK((got[i] == want[i] || i == 4) && got[i] == from_texture[i],
            "packed fetch: swizzled word %d in a %s is %u from the buffer and %u from the texture, not %u", i,
            stage, got[i], from_texture[i], want[i]);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(1, &view);
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

/* One layer is newer in the texture and the others in the buffer. */
static void
buffer_fetch_mixed(const struct half_context *context, const struct packed_store_programs *programs, GLuint results,
                   bool fragment)
{
   enum { LAYER = PACKED_WIDTH * PACKED_HEIGHT };
   const GLuint program = buffer_fetch_program(
      "got[i] = texelFetch(source, ivec3(i % 4, 1, i / 4), 0).r;", fragment);
   struct packed_store_image image;
   packed_store_image_create(&image, 700);
   packed_store_run(&image, programs->swap, LAYER - 1, 41, 1, "an atomic before an upload to one layer");
   packed_store_run(&image, programs->swap, 3 * LAYER - 1, 43, 0, "an atomic on another layer");
   for (int i = 0; i < LAYER; ++i)
      image.want[LAYER + i] = 60 + i;
   p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, PACKED_WIDTH, PACKED_HEIGHT, 1, GL_RED_INTEGER,
                     GL_UNSIGNED_INT, &image.want[LAYER]);
   uint32_t got[FETCHES] = {0};
   buffer_fetch_run(context, program, results, fragment, got);
   for (int i = 0; i < FETCHES; ++i) {
      const uint32_t want = image.want[i / 4 * LAYER + PACKED_WIDTH + i % 4];
      CHECK(got[i] == want, "packed fetch: texel %d of mixed layers in a %s is %u, not %u", i,
            fragment ? "draw" : "dispatch", got[i], want);
   }
   packed_store_holds(&image, "a fetch of mixed layers");
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

/* Draws to one layer that fetch from another, through a view of that one alone.
 * A view of both would be sampled from a copy, which has a single layer. */
static void
buffer_fetch_attached(const struct half_context *context, const struct packed_store_programs *programs)
{
   static const char source[] = "#version 430 core\nuniform usampler2D source;\nout uvec4 color;\n"
      "void main() { color = texelFetch(source, ivec2(gl_FragCoord.xy), 0) + 1u; }\n";
   enum { LAYER = PACKED_WIDTH * PACKED_HEIGHT };
   const GLuint program = link_program(half_vs, source, "packed fetch between layers");
   struct packed_store_image image;
   GLuint view;
   packed_store_image_create(&image, 700);
   p_glGenTextures(1, &view);
   p_glTextureView(view, GL_TEXTURE_2D, image.texture, GL_R32UI, 0, 1, 1, 1);
   p_glBindTexture(GL_TEXTURE_2D, view);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   for (int turn = 0; turn < 2; ++turn) {
      packed_store_run(&image, programs->swap, LAYER + 5, 50 + turn, 1, "an atomic before a draw to another layer");
      p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
      half_attach_texel(context, image.texture, packed_store_at(0, 0, 2 * turn));
      p_glViewport(0, 0, PACKED_WIDTH, PACKED_HEIGHT);
      p_glUseProgram(program);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      for (int i = 0; i < LAYER; ++i)
         image.want[2 * turn * LAYER + i] = image.want[LAYER + i] + 1;
      packed_store_holds(&image, "a draw from one layer to another");
   }
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glDeleteTextures(1, &view);
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

/* A draw that fetches from the buffer, then one that writes to it, with no
 * barrier, because they use different texels. One pass can't have both. And a
 * draw that does both itself. */
static void
buffer_fetch_beside_atomics(const struct half_context *context, const struct packed_store_programs *programs)
{
   static const char fetch_fs[] = "#version 430 core\nuniform usampler2DArray source;\nout uvec4 color;\n"
      "void main() { color = texelFetch(source, ivec3(1, 0, 0), 0); }\n";
   static const char add_fs[] = "#version 430 core\n" HALF_IMAGE "uniform uimage2DArray image;\nout uvec4 color;\n"
      "void main() { color = uvec4(imageAtomicAdd(image, ivec3(2, 1, 0), 1u) * 0u + 5u); }\n";
   static const char both_fs[] = "#version 430 core\n" HALF_IMAGE "uniform uimage2DArray image;\n"
      "uniform usampler2DArray source;\nout uvec4 color;\n"
      "void main() { color = texelFetch(source, ivec3(1, 0, 0), 0);"
      " imageAtomicAdd(image, ivec3(3, 1, 1), 1u); }\n";
   enum { DRAWS = 6, ADDED = PACKED_WIDTH + 2, BOTH = PACKED_WIDTH * PACKED_HEIGHT + PACKED_WIDTH + 3 };
   const GLuint fetch = link_program(half_vs, fetch_fs, "packed fetch draw");
   const GLuint add = link_program(half_vs, add_fs, "packed fetch atomic");
   const GLuint both = link_program(half_vs, both_fs, "packed fetch and atomic");
   struct packed_store_image image;
   packed_store_image_create(&image, 700);
   packed_store_run(&image, programs->swap, 1, 1234, 1, "an atomic before draws that take turns");
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   half_attach_target(context, DRAWS);
   p_glEnable(GL_SCISSOR_TEST);
   for (int i = 0; i < DRAWS; ++i) {
      p_glScissor(i, 0, 1, 1);
      p_glUseProgram(i & 1 ? add : fetch);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   image.want[ADDED] += DRAWS / 2;
   uint32_t got[DRAWS] = {0};
   p_glReadPixels(0, 0, DRAWS, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   for (int i = 0; i < DRAWS; ++i)
      CHECK(got[i] == (i & 1 ? 5u : 1234u), "packed fetch: draw %d of a pass shows %u", i, got[i]);
   packed_store_run(&image, programs->swap, 1, 4321, 0, "an atomic before a draw with both");
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glScissor(0, 0, 1, 1);
   p_glUseProgram(both);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   ++image.want[BOTH];
   p_glReadPixels(0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
   CHECK(got[0] == 4321, "packed fetch: a draw with an atomic beside its fetch shows %u", got[0]);
   p_glDisable(GL_SCISSOR_TEST);
   packed_store_holds(&image, "fetches beside atomics");
   p_glDeleteTextures(1, &image.texture);
   p_glUseProgram(0);
   p_glDeleteProgram(fetch);
   p_glDeleteProgram(add);
   p_glDeleteProgram(both);
}

/* The same for fetches. */
static GLuint
crowded_fetch_program(int blocks, bool fragment)
{
   char source[4096];
   int used = snprintf(source, sizeof(source), "%s", fragment
                       ? "#version 430 core\nout uvec4 color;\n"
                       : HALF_COMPUTE "layout(std430, binding = 0) buffer Results { uint got[12]; };\n");
   for (int i = 0; i < CROWD_IMAGES; ++i)
      used += snprintf(source + used, sizeof(source) - used,
                       "layout(binding = %d) uniform usampler2DArray source%d;\n", i, i);
   for (int i = 1; i < blocks; ++i)
      used += snprintf(source + used, sizeof(source) - used,
                       "layout(std430, binding = %d) readonly buffer Block%d { uint word%d; };\n", i, i, i);
   used += snprintf(source + used, sizeof(source) - used, "void main() { uint sum = 0u");
   for (int i = 1; i < blocks; ++i)
      used += snprintf(source + used, sizeof(source) - used, " + word%d", i);
   for (int i = 0; i < CROWD_IMAGES; ++i)
      used += snprintf(source + used, sizeof(source) - used, " + texelFetch(source%d, ivec3(3, 1, 2), 0).r", i);
   snprintf(source + used, sizeof(source) - used, "; %s }\n",
            fragment ? "color = uvec4(sum);" : "for (int i = 0; i < 12; ++i) got[i] = sum;");
   return fragment ? link_program(half_vs, source, "packed fetch beside blocks") : view_compute_program(source);
}

static void
buffer_fetch_without_room(const struct half_context *context, const struct packed_store_programs *programs,
                          GLuint results, bool fragment)
{
   int most;
   const GLuint buffer = crowd_blocks(
      fragment ? GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS : GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &most);
   for (int blocks = CROWD_FEWEST; blocks <= most; ++blocks) {
      const GLuint program = crowded_fetch_program(blocks, fragment);
      uint32_t got[2][FETCHES] = {{0}};
      for (int atomics = 0; atomics < 2; ++atomics) {
         struct packed_store_image images[CROWD_IMAGES];
         crowd_images_create(images, programs, atomics);
         for (int i = 1; i < blocks; ++i)
            p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buffer);
         for (int i = 0; i < CROWD_IMAGES; ++i) {
            p_glActiveTexture(GL_TEXTURE0 + i);
            p_glBindTexture(GL_TEXTURE_2D_ARRAY, images[i].texture);
         }
         p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
         buffer_fetch_run(context, program, results, fragment, got[atomics]);
         for (int i = 0; i < CROWD_IMAGES; ++i)
            p_glDeleteTextures(1, &images[i].texture);
         p_glActiveTexture(GL_TEXTURE0);
      }
      CHECK(!memcmp(got[0], got[1], sizeof(got[0])),
            "packed fetch: beside %d blocks a %s gives %u after atomics and %u without them", blocks,
            fragment ? "draw" : "dispatch", got[1][0], got[0][0]);
      /* The blocks after the first give one each, and image i gives 100 i + 23. */
      CHECK(blocks != CROWD_FEWEST || got[1][0] == CROWD_FEWEST - 1 + 1500 + 6 * 23,
            "packed fetch: beside %d blocks a %s gives %u", blocks, fragment ? "draw" : "dispatch", got[1][0]);
      p_glUseProgram(0);
      p_glDeleteProgram(program);
   }
   for (int i = 1; i < most; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   p_glDeleteBuffers(1, &buffer);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
}

/* A texture of ones, after an atomic on its first texel or without one. After an
 * atomic its buffer has the newest texels, and a fetch reads them there. */
static GLuint
counted_words(GLuint add)
{
   static const uint32_t ones[4] = {1, 1, 1, 1};
   GLuint texture = 0;
   p_glGenTextures(1, &texture);
   p_glBindTexture(GL_TEXTURE_2D, texture);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 2, 2);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RED_INTEGER, GL_UNSIGNED_INT, ones);
   if (!add)
      return texture;
   p_glUseProgram(add);
   p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
   p_glDispatchCompute(1, 1, 1);
   p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   return texture;
}

/* A logic operation makes the driver fetch the target too, from a copy that is no
 * texture of the application. */
static void
buffer_fetch_beside_logic_op(void)
{
   const GLuint add = view_compute_program(HALF_COMPUTE HALF_IMAGE "uniform uimage2D image;\n"
      "void main() { imageAtomicAdd(image, ivec2(0), 1u); }\n");
   const GLuint program = link_program(half_vs, "#version 430 core\nlayout(binding = 0) uniform usampler2D source;\n"
      "out vec4 color;\nvoid main() { color = vec4(float(texelFetch(source, ivec2(0), 0).r) * 16.0 / 255.0, 0, 0, 0); }\n",
      "packed fetch beside a logic operation");
   GLuint target, fbo;
   p_glGenTextures(1, &target);
   p_glBindTexture(GL_TEXTURE_2D, target);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
   p_glGenFramebuffers(1, &fbo);
   for (int counted = 0; counted < 2; ++counted) {
      const GLuint source = counted_words(counted ? add : 0);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
      p_glViewport(0, 0, 1, 1);
      p_glClearBufferfv(GL_COLOR, 0, (const GLfloat[4]){3 / 255.0f, 128 / 255.0f, 0, 1});
      p_glUseProgram(program);
      p_glEnable(GL_COLOR_LOGIC_OP);
      p_glLogicOp(GL_XOR);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glDisable(GL_COLOR_LOGIC_OP);
      p_glLogicOp(GL_COPY);
      uint8_t px[4] = {0};
      p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      const int want = (counted ? 32 : 16) ^ 3;
      CHECK(px[0] == want && px[1] == 128, "packed fetch: %s atomic, xor gives %u,%u, not %d,128",
            counted ? "after an" : "without an", px[0], px[1], want);
      p_glDeleteTextures(1, &source);
   }
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(1, &fbo);
   p_glDeleteTextures(1, &target);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteProgram(add);
}

#ifdef __wasi__
/* One dispatch with as many uniform and storage blocks as fill the device's
 * storage buffers. Where a shader has more uniform blocks than the device takes,
 * the driver binds the others as storage buffers. Then a fetch has no room left. */
static void
buffer_fetch_beside_blocks(GLuint add, GLuint ones, GLuint result, int uniform, int storage)
{
   char source[6144];
   int at = snprintf(source, sizeof(source), HALF_COMPUTE "layout(binding = 0) uniform usampler2D source;\n"
                     "layout(std430, binding = 0) buffer Result { uint result; };\n");
   for (int i = 0; i < uniform; ++i)
      at += snprintf(source + at, sizeof(source) - at, "layout(std140, binding = %d) uniform U%d { uint u%d; };\n", i, i, i);
   for (int i = 1; i < storage; ++i)
      at += snprintf(source + at, sizeof(source) - at,
                     "layout(std430, binding = %d) readonly buffer S%d { uint s%d; };\n", i, i, i);
   at += snprintf(source + at, sizeof(source) - at, "void main() { result = 100u * texelFetch(source, ivec2(0), 0).r");
   for (int i = 0; i < uniform; ++i)
      at += snprintf(source + at, sizeof(source) - at, " + u%d", i);
   for (int i = 1; i < storage; ++i)
      at += snprintf(source + at, sizeof(source) - at, " + s%d", i);
   snprintf(source + at, sizeof(source) - at, "; }\n");
   const GLuint program = view_compute_program(source);
   for (int counted = 0; counted < 2; ++counted) {
      const uint32_t zero = 0;
      uint32_t got = 0;
      const GLuint texture = counted_words(counted ? add : 0);
      for (int i = 0; i < uniform; ++i)
         p_glBindBufferBase(GL_UNIFORM_BUFFER, i, ones);
      for (int i = 1; i < storage; ++i)
         p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, ones);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, result);
      p_glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero), &zero, GL_DYNAMIC_DRAW);
      p_glUseProgram(program);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
      p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), &got);
      const uint32_t want = (counted ? 200 : 100) + uniform + storage - 1;
      CHECK(got == want, "packed fetch: beside %d uniform and %d storage blocks %s atomic: %u, not %u", uniform, storage,
            counted ? "after an" : "without an", got, want);
      p_glDeleteTextures(1, &texture);
   }
   p_glUseProgram(0);
   p_glDeleteProgram(program);
}

static void
buffer_fetch_beside_spilled_blocks(void)
{
   enum { PROGRAMS = 2 };
   WGPULimits limits = WGPU_LIMITS_INIT;
   GLint uniform_most = 0, storage_most = 0;
   p_glGetIntegerv(GL_MAX_COMPUTE_UNIFORM_BLOCKS, &uniform_most);
   p_glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &storage_most);
   CHECK(wgpuDeviceGetLimits(wink_webgpu_device(), &limits) == WGPUStatus_Success, "packed fetch: no device limits");
   const int buffers = (int)limits.maxStorageBuffersPerShaderStage;
   /* The default block takes a uniform buffer as well. */
   const int kept = (int)limits.maxUniformBuffersPerShaderStage - 1;
   const int fewest = buffers - storage_most > 1 ? buffers - storage_most : 1;
   const GLuint add = view_compute_program(HALF_COMPUTE HALF_IMAGE "uniform uimage2D image;\n"
      "void main() { imageAtomicAdd(image, ivec2(0), 1u); }\n");
   uint32_t words[64];
   for (int i = 0; i < 64; ++i)
      words[i] = 1;
   GLuint made[2];
   p_glGenBuffers(2, made);
   p_glBindBuffer(GL_UNIFORM_BUFFER, made[0]);
   p_glBufferData(GL_UNIFORM_BUFFER, sizeof(words), words, GL_STATIC_DRAW);
   int ran = 0;
   for (int spilled = fewest; ran < PROGRAMS && spilled < buffers && kept + spilled <= uniform_most; ++spilled, ++ran)
      buffer_fetch_beside_blocks(add, made[0], made[1], kept + spilled, buffers - spilled);
   if (!ran)
      note("packed fetch beside spilled uniform blocks: skipped, a shader has %d of them", uniform_most);
   for (int i = 0; i < uniform_most; ++i)
      p_glBindBufferBase(GL_UNIFORM_BUFFER, i, 0);
   for (int i = 0; i < storage_most; ++i)
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, 0);
   p_glDeleteBuffers(2, made);
   p_glDeleteProgram(add);
}
#endif

/* Framebuffer fetch in software reads a copy of the target. For a multisampled one
 * the driver draws that copy, while the draw that needs it is being set up. */
static void
buffer_fetch_beside_framebuffer_fetch(void)
{
   const GLuint add = view_compute_program("#version 320 es\nlayout(local_size_x = 1) in;\n"
      "layout(r32ui, binding = 0) uniform highp uimage2D image;\n"
      "void main() { imageAtomicAdd(image, ivec2(0), 1u); }\n");
   const GLuint program = link_program("#version 300 es\n"
      "void main() { vec2 p = vec2(gl_VertexID % 3 == 1 ? 3 : -1, gl_VertexID % 3 == 2 ? 3 : -1);\n"
      "gl_Position = vec4(p, 0, 1); }\n",
      "#version 300 es\n#extension GL_EXT_shader_framebuffer_fetch : require\nprecision highp float;\n"
      "uniform highp usampler2D source; layout(location = 0) inout vec4 color;\n"
      "void main() { color.r += 0.0625 * float(texelFetch(source, ivec2(0), 0).r); }\n",
      "packed fetch beside framebuffer fetch");
   GLuint vao, fbos[2];
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glGenFramebuffers(2, fbos);
   p_glViewport(0, 0, W, H);
   for (int variant = 0; variant < 8; ++variant) {
      const bool counted = variant & 1, multisampled = variant & 4;
      const int triangles = variant & 2 ? 3 : 1;
      const GLenum target = multisampled ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
      GLuint targets[2];
      p_glGenTextures(2, targets);
      p_glBindTexture(GL_TEXTURE_2D, targets[1]);
      p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, targets[1], 0);
      p_glBindTexture(target, targets[0]);
      if (multisampled)
         p_glTexStorage2DMultisample(target, 4, GL_RGBA8, W, H, GL_TRUE);
      else
         p_glTexStorage2D(target, 1, GL_RGBA8, W, H);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
      p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, targets[0], 0);
      p_glBindTexture(target, 0);
      const GLuint source = counted_words(counted ? add : 0);
      p_glClearColor(0.25f, 0.5f, 0, 1);
      p_glClear(GL_COLOR_BUFFER_BIT);
      p_glUseProgram(program);
      p_glDrawArrays(GL_TRIANGLES, 0, 3 * triangles);
      p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[0]);
      p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbos[1]);
      p_glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
      p_glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
      uint8_t px[4] = {0};
      read_center(px, W, H);
      const int want = 64 + 16 * triangles * (counted ? 2 : 1);
      CHECK(near(px, want, 128, 0), "packed fetch: %d samples, %d triangles, %s atomic: %u,%u,%u, not %d,128,0",
            multisampled ? 4 : 1, triangles, counted ? "after an" : "without an", px[0], px[1], px[2], want);
      p_glDeleteTextures(1, &source);
      p_glDeleteTextures(2, targets);
   }
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed fetch beside framebuffer fetch: context failed");
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   p_glDeleteFramebuffers(2, fbos);
   p_glUseProgram(0);
   p_glDeleteProgram(program);
   p_glDeleteProgram(add);
   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
}

/* A level with more layers than one binding holds. An atomic on one layer gives
 * it a buffer, but a fetch or a store that names all layers needs the texture. */
static void
buffer_fetch_past_the_binding(const struct packed_store_programs *programs, GLuint results)
{
   static const char layer_cs[] = HALF_COMPUTE HALF_IMAGE "uniform uimage2D image;\n"
      "void main() { imageAtomicAdd(image, ivec2(0), 5u); }\n";
   static const char fetch_cs[] = HALF_COMPUTE HALF_WHERE "uniform usampler2DArray source;\n"
      "layout(std430, binding = 0) buffer Results { uint got[2]; };\n"
      "void main() { got[0] = texelFetch(source, ivec3(0), 0).r; got[1] = texelFetch(source, at, 0).r; }\n";
   enum { ROW = 256, HEIGHT = 16384 };
   GLint binding = 0, layers_max = 0;
   p_glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &binding);
   p_glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &layers_max);
   const int layers = binding / (ROW * HEIGHT) + 1;
   if (layers > layers_max)
      return;
   const GLuint texture = word_array(HEIGHT, layers, 7, 9);
   const GLuint add = view_compute_program(layer_cs), fetch = view_compute_program(fetch_cs);
   p_glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
   p_glUseProgram(add);
   p_glDispatchCompute(1, 1, 1);
   const GLenum made = p_glGetError();
   CHECK(made == GL_NO_ERROR || made == GL_OUT_OF_MEMORY, "packed binding: an atomic gives error %x", made);
   if (made == GL_NO_ERROR) {
      uint32_t got[2] = {0};
      p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
      p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      p_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
      half_use_program(fetch, packed_store_at(0, HEIGHT - 1, layers - 1), 0);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
      p_glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
      CHECK(got[0] == 12 && got[1] == 9, "packed binding: a fetch over %d layers gives %u and %u", layers,
            got[0], got[1]);

      p_glUseProgram(add);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      p_glBindImageTexture(0, texture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_R32UI);
      half_use_program(programs->store, packed_store_at(0, 1, layers - 1), 77);
      p_glDispatchCompute(1, 1, 1);
      p_glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
      const uint32_t words[] = {word_at(texture, 0, 0), word_at(texture, 1, layers - 1),
                                word_at(texture, HEIGHT - 1, layers - 1), word_at(texture, 0, 1)};
      CHECK(words[0] == 17 && words[1] == 77 && words[2] == 9 && !words[3],
            "packed binding: after a store over all layers the texels are %u, %u, %u and %u", words[0],
            words[1], words[2], words[3]);
   }
   p_glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   p_glDeleteTextures(1, &texture);
   p_glUseProgram(0);
   p_glDeleteProgram(add);
   p_glDeleteProgram(fetch);
}

static void
packed_fetches(void)
{
   struct packed_store_programs programs;
   struct half_context context;
   GLuint results;
   packed_store_programs_create(&programs);
   half_context_create(&context);
   p_glGenBuffers(1, &results);
   p_glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
   p_glBufferData(GL_SHADER_STORAGE_BUFFER, FETCHES * sizeof(uint32_t), NULL, GL_DYNAMIC_DRAW);
   for (int fragment = 0; fragment < 2; ++fragment) {
      for (unsigned i = 0; i < sizeof(buffer_fetch_cases) / sizeof(buffer_fetch_cases[0]); ++i)
         buffer_fetch_check(&context, &programs, results, &buffer_fetch_cases[i], fragment);
      buffer_fetch_swizzled(&context, &programs, results, fragment);
      buffer_fetch_mixed(&context, &programs, results, fragment);
      buffer_fetch_without_room(&context, &programs, results, fragment);
   }
   buffer_fetch_attached(&context, &programs);
   buffer_fetch_beside_atomics(&context, &programs);
   buffer_fetch_past_the_binding(&programs, results);
   buffer_fetch_beside_logic_op();
#ifdef __wasi__
   buffer_fetch_beside_spilled_blocks();
#endif
   p_glDeleteBuffers(1, &results);
   const GLuint all[] = {programs.swap, programs.store, programs.any, programs.layer, programs.across, programs.pair};
   for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
      p_glDeleteProgram(all[i]);
   half_context_destroy(&context);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed fetch: context failed");
}

/* Several image units of one shader on one texture, each to texels of its own.
 * A unit names its layers through a view, so that two of them can have some
 * layers in common and others not. */
enum { UNITS = 3, UNIT_LAYER = PACKED_WIDTH * PACKED_HEIGHT };

struct unit_layers {
   int first, count;
};

static void
units_bind(const struct packed_store_image *image, const struct unit_layers units[UNITS], GLuint views[UNITS])
{
   p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
   p_glGenTextures(UNITS, views);
   for (int i = 0; i < UNITS; ++i) {
      p_glTextureView(views[i], GL_TEXTURE_2D_ARRAY, image->texture, GL_R32UI, 0, 1, units[i].first, units[i].count);
      p_glBindImageTexture(i, views[i], 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
   }
}

static void
units_release(GLuint views[UNITS])
{
   for (int i = 0; i < UNITS; ++i)
      p_glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glDeleteTextures(UNITS, views);
}

/* Counts through the first unit, and stores or exchanges through the others. */
static GLuint
units_program(bool swap_b, bool swap_c)
{
   char source[900];
   snprintf(source, sizeof(source),
            HALF_COMPUTE HALF_WHERE HALF_IMAGE "uniform uimage2DArray a;\n"
            "layout(r32ui, binding = 1) %s uniform uimage2DArray b;\n"
            "layout(r32ui, binding = 2) %s uniform uimage2DArray c;\n"
            "void main() { imageAtomicAdd(a, ivec3(0), 1u); ivec3 last = ivec3(1, 1, imageSize(b).z - 1);\n"
            "%s; %s; }\n",
            swap_b ? "" : "writeonly", swap_c ? "" : "writeonly",
            swap_b ? "imageAtomicExchange(b, last, value)" : "imageStore(b, last, uvec4(value))",
            swap_c ? "imageAtomicExchange(c, ivec3(3, 0, 0), value + 1u)"
                   : "imageStore(c, ivec3(3, 0, 0), uvec4(value + 1u))");
   return view_compute_program(source);
}

static void
packed_units_overlap(void)
{
   static const struct unit_layers cases[][UNITS] = {
      {{0, 2}, {1, 2}, {2, 1}},
      /* The last one connects two that have nothing in common. */
      {{0, 1}, {2, 1}, {0, 3}},
      {{1, 2}, {0, 2}, {0, 1}},
      {{0, 3}, {1, 1}, {2, 1}},
      /* Nothing in common at all. */
      {{2, 1}, {0, 1}, {1, 1}},
   };
   uint32_t value = 9000;
   for (int swaps = 0; swaps < 4; ++swaps) {
      const GLuint program = units_program(swaps & 1, swaps & 2);
      for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
         const struct unit_layers *units = cases[i];
         struct packed_store_image image;
         GLuint views[UNITS];
         packed_store_image_create(&image, 100);
         units_bind(&image, units, views);
         for (int turn = 0; turn < 2; ++turn, value += 2) {
            p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            half_use_program(program, packed_store_at(0, 0, 0), value);
            p_glDispatchCompute(1, 1, 1);
            image.want[units[0].first * UNIT_LAYER] += 1;
            image.want[(units[1].first + units[1].count - 1) * UNIT_LAYER + PACKED_WIDTH + 1] = value;
            image.want[units[2].first * UNIT_LAYER + 3] = value + 1;
         }
         char label[64];
         snprintf(label, sizeof(label), "units on some of the same layers, case %u with %d", i, swaps);
         packed_store_holds(&image, label);
         units_release(views);
         p_glDeleteTextures(1, &image.texture);
      }
      p_glUseProgram(0);
      p_glDeleteProgram(program);
   }
}

/* An atomic adds what another unit reads from the same layer. That texel is
 * written in a different way each time, and never by the shader itself. */
static void
packed_units_reader(const struct half_context *context, const struct packed_store_programs *programs)
{
#define READER_ADD HALF_IMAGE "uniform uimage2DArray sums;\n" \
   "layout(r32ui, binding = 1) readonly uniform uimage2D source;\n" \
   "void add() { imageAtomicAdd(sums, ivec3(0, 0, 1), imageLoad(source, ivec2(2, 1)).r); }\n"
   enum { LAYER = 1, SUM = UNIT_LAYER, SOURCE = UNIT_LAYER + PACKED_WIDTH + 2 };
   const GLuint adds[2] = {
      view_compute_program(HALF_COMPUTE READER_ADD "void main() { add(); }\n"),
      link_program(half_vs, "#version 430 core\n" READER_ADD
                   "out uvec4 color;\nvoid main() { color = uvec4(0); add(); }\n", "packed units reader"),
   };
#undef READER_ADD
   struct packed_store_image image;
   packed_store_image_create(&image, 100);
   for (int turn = 0; turn < 12; ++turn) {
      const uint32_t value = 1000 << turn / 2;
      const bool draws = turn & 1;
      const GLuint writers[] = {0, programs->swap, programs->store};
      const GLuint writer = writers[turn % 3];
      p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
      if (writer) {
         p_glBindImageTexture(0, image.texture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
         half_use_program(writer, packed_store_at(2, 1, LAYER), value);
         p_glDispatchCompute(1, 1, 1);
      } else {
         p_glBindTexture(GL_TEXTURE_2D_ARRAY, image.texture);
         p_glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 2, 1, LAYER, 1, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
      }
      image.want[SOURCE] = value;
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      p_glBindImageTexture(0, image.texture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
      p_glBindImageTexture(1, image.texture, 0, GL_FALSE, LAYER, GL_READ_ONLY, GL_R32UI);
      p_glUseProgram(adds[draws]);
      if (draws) {
         half_attach_target(context, 1);
         p_glDrawArrays(GL_TRIANGLES, 0, 3);
      } else {
         p_glDispatchCompute(1, 1, 1);
      }
      image.want[SUM] += value;
      char label[64];
      snprintf(label, sizeof(label), "an atomic beside a reader, turn %d", turn);
      packed_store_holds(&image, label);
   }
   p_glUseProgram(0);
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glDeleteTextures(1, &image.texture);
   for (int i = 0; i < 2; ++i)
      p_glDeleteProgram(adds[i]);
}

/* One draw that counts through one unit and stores through another. On one
 * layer the stores can be lost: a fragment shader's stay on the texture, and
 * the copy of the buffer that holds the count covers the whole layer. Nothing
 * but the texel that was stored to may show that. */
static void
packed_units_in_a_draw(const struct half_context *context, const char *format)
{
   static const int layers[][2] = {{0, 2}, {2, 0}, {1, 0}, {0, 1}, {1, 1}};
   enum { STORED = PACKED_WIDTH + 1 };
   char source[512];
   snprintf(source, sizeof(source), "#version 430 core\n" HALF_WHERE HALF_IMAGE "uniform uimage2D counters;\n"
            "layout(%sbinding = 1) writeonly uniform uimage2D other;\nout uvec4 color;\n"
            "void main() { color = uvec4(0); imageAtomicAdd(counters, ivec2(0), 1u);\n"
            "imageStore(other, ivec2(1, 1), uvec4(value)); }\n", format);
   const GLuint program = link_program(half_vs, source, "packed units in a draw");
   struct packed_store_image image;
   packed_store_image_create(&image, 100);
   half_attach_target(context, 1);
   for (unsigned i = 0; i < 2 * sizeof(layers) / sizeof(layers[0]); ++i) {
      const int *at = layers[i % (sizeof(layers) / sizeof(layers[0]))];
      const uint32_t value = 5000 + i;
      uint32_t *stored = &image.want[at[1] * UNIT_LAYER + STORED];
      p_glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
      p_glBindImageTexture(0, image.texture, 0, GL_FALSE, at[0], GL_READ_WRITE, GL_R32UI);
      p_glBindImageTexture(1, image.texture, 0, GL_FALSE, at[1], GL_WRITE_ONLY, GL_R32UI);
      half_use_program(program, packed_store_at(0, 0, 0), value);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      image.want[at[0] * UNIT_LAYER] += 1;
      if (at[0] != at[1]) {
         *stored = value;
         continue;
      }
      uint32_t got[PACKED_TEXELS] = {0};
      p_glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
      p_glBindTexture(GL_TEXTURE_2D_ARRAY, image.texture);
      p_glGetTexImage(GL_TEXTURE_2D_ARRAY, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
      if (got[at[1] * UNIT_LAYER + STORED] == value)
         *stored = value;
   }
   packed_store_holds(&image, "draws with two units");
   p_glUseProgram(0);
   p_glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
   p_glDeleteTextures(1, &image.texture);
   p_glDeleteProgram(program);
}

static void
packed_units(void)
{
   struct packed_store_programs programs;
   struct half_context context;
   packed_store_programs_create(&programs);
   half_context_create(&context);
   packed_units_overlap();
   packed_units_reader(&context, &programs);
   packed_units_in_a_draw(&context, "r32ui, ");
   packed_units_in_a_draw(&context, "");
   const GLuint all[] = {programs.swap, programs.store, programs.any, programs.layer, programs.across, programs.pair};
   for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
      p_glDeleteProgram(all[i]);
   half_context_destroy(&context);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "packed units: context failed");
}

static void
exercise(const char *label, int api, wink_surface *surface)
{
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = api;
   int status = 0;
   wink_context *ctx = wink_context_create(&ca, &status);
   CHECK(ctx, "%s: context: %s", label, wink_status_string(status));
   if (!ctx)
      return;
   int got_api, major, minor;
   wink_context_get_version(ctx, &got_api, &major, &minor);
   status = wink_make_current(ctx, surface, surface);
   CHECK(status == WINK_OK, "%s: make current: %s", label, wink_status_string(status));

   const char *version = (const char *)p_glGetString(GL_VERSION);
   const char *renderer = (const char *)p_glGetString(GL_RENDERER);
   note("%s: %d.%d -- %s -- %s", label, major, minor, version ? version : "?", renderer ? renderer : "?");
   /* What applications look for: Minecraft wants the vendor to be Mesa
    * exactly, warns of a GL_VERSION with Metal in it, and gives up persistent
    * mappings for a GL_RENDERER with NVIDIA in it. */
   char want[64];
   snprintf(want, sizeof(want), "wink OpenGL%s %d.%d on WebGPU (", api == WINK_API_OPENGL_ES ? " ES" : "",
            major, minor);
   CHECK(renderer && !strncmp(renderer, want, strlen(want)) && !strstr(renderer, "nvidia"),
         "%s: GL_RENDERER is not \"%s...\"", label, want);
   CHECK(!strcmp((const char *)p_glGetString(GL_VENDOR), "Mesa") && !strstr(version, "Metal"),
         "%s: GL_VENDOR or GL_VERSION", label);

   /* Clear and read back: the read suspends until the GPU is done. */
   p_glViewport(0, 0, W, H);
   p_glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   uint8_t px[4];
   read_center(px, W, H);
   CHECK(near(px, 64, 128, 191), "%s: clear read %u,%u,%u,%u", label, px[0], px[1], px[2], px[3]);

   /* A full-screen triangle in this API's shading language. */
   const int es = api == WINK_API_OPENGL_ES;
   const char *header = es ? (major * 10 + minor >= 32 ? "#version 320 es\nprecision highp float;\n"
                                                        : "#version 300 es\nprecision highp float;\n")
                           : "#version 330 core\n";
   char vs[512], fs[512];
   snprintf(vs, sizeof(vs), "%s"
            "void main() {\n"
            "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
            "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
            "}\n", header);
   snprintf(fs, sizeof(fs), "%s"
            "out vec4 color;\n"
            "void main() { color = vec4(1.0, 0.5, 0.0, 1.0); }\n", header);
   GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
   GLuint prog = p_glCreateProgram();
   p_glAttachShader(prog, v);
   p_glAttachShader(prog, f);
   p_glLinkProgram(prog);
   GLint linked = 0;
   p_glGetProgramiv(prog, GL_LINK_STATUS, &linked);
   if (!linked) {
      char log[1024] = "";
      p_glGetProgramInfoLog(prog, sizeof(log), NULL, log);
      note("FAIL %s: link: %s", label, log);
      ++failures;
   }
   GLuint vao = 0;
   p_glGenVertexArrays(1, &vao);
   p_glBindVertexArray(vao);
   p_glUseProgram(prog);
   p_glDrawArrays(GL_TRIANGLES, 0, 3);
   read_center(px, W, H);
   CHECK(near(px, 255, 128, 0), "%s: draw read %u,%u,%u,%u", label, px[0], px[1], px[2], px[3]);

   /* One paced swap each way: a turn of the event loop, then a frame. */
   wink_swap_interval(surface, 0);
   status = wink_swap_buffers(surface);
   CHECK(status == WINK_OK, "%s: swap: %s", label, wink_status_string(status));
   wink_swap_interval(surface, 1);

   /* Resize: the default framebuffer is rebuilt at the new size. */
   wink_surface_resize(surface, W / 2, H / 2);
   GLint vp[4] = {0};
   p_glViewport(0, 0, W / 2, H / 2);
   p_glClearColor(0.0f, 1.0f, 0.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   read_center(px, W / 2, H / 2);
   CHECK(near(px, 0, 255, 0), "%s: resized read %u,%u,%u,%u", label, px[0], px[1], px[2], px[3]);
   p_glGetIntegerv(GL_VIEWPORT, vp);
   wink_swap_buffers(surface);
   wink_swap_interval(surface, (init_flags & WINK_INIT_GL_ON_MAIN_THREAD) ? 1 : WINK_SWAP_UNPACED);

   /* And back up, past the old size: a pixel there exists only if the
    * default framebuffer really was rebuilt. */
   wink_surface_resize(surface, W, H);
   p_glViewport(0, 0, W, H);
   p_glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glReadPixels(W - 2, H - 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px, 0, 0, 255), "%s: regrown read %u,%u,%u,%u", label, px[0], px[1], px[2], px[3]);

   GLenum err = p_glGetError();
   CHECK(err == GL_NO_ERROR, "%s: GL error 0x%x", label, err);

   if (api == WINK_API_OPENGL_ES) {
      norm16_readback();
      layered_pbo_upload();
      helper_invocation();
      independent_samplers();
      mipmap_full_image();
      base_level_anisotropy();
      integer_cube_lod();
      integer_texture_offsets();
      integer_mip_view_changes();
      texture_query_variants();
      mip_border_filtering();
      border_footprint();
      framebuffer_fetch();
      external_image(ctx, surface);
   }

   if (api == WINK_API_OPENGL_COMPAT) {
      rewritten_flat_indices(true);
      gs_client_indices();
      run_from_gl(43, broadcast_color_targets, "broadcast color");
      if (offers_shader_images())
         gs_viewports_polygon_modes();
      run_from_gl(32, draw_state, "draw state");
   }

   if (api == WINK_API_OPENGL_CORE) {
      shared_map_coherence(ctx, surface);
      open_batches_share_buffer(ctx, surface);
      vertex_input_types();
      snorm_attachments();
      norm16_filtering();
      first_texture_readback();
      vertex_depth();
      run_from_gl(43, norm16_attachments, "norm16 attachments");
      raw_shadow_depth();
      layout_shapes();
      attachment_view_reuse();
      view_target_after_draw();
      view_follows_msaa_resolve();
      depth_resolve_updates_destination();
      if (offers_shader_images()) {
         unused_storage_block();
         wide_line_stores();
         unfilled_stores();
         culled_draws();
         recorded_culled_draws();
         culled_point_instances();
         stage_image_alias(GL_VERTEX_SHADER, "vertex alias");
         stage_image_alias(GL_GEOMETRY_SHADER, "geometry alias");
         dropped_fragment_image_alias();
         fragment_image_access();
         repeated_image_draws();
         norm16_view_targets();
         view_target_barriers();
         norm16_view_open_stores();
         snorm16_view_loads();
         norm16_open_store_backings();
         scratch_target_writes();
         scratch_target_copies();
         packed_buffer_past_the_limit();
#ifdef __wasi__
         packed_binding_at_the_limit(ctx, surface);
#endif
         scratch_target_layers();
         scratch_target_replaced(ctx, surface);
         scratch_target_batches();
         finish_keeps_upload();
         packed_halves(2);
         packed_halves(1);
         packed_halves_in_one_pass(2);
         packed_halves_in_one_pass(1);
         packed_halves_in_the_batch();
         packed_mips_and_blits_in_the_batch(STORE_R11F);
         packed_mips_and_blits_in_the_batch(STORE_RG16F);
         packed_half_shapes();
         packed_image_turns();
         packed_image_bounds();
         packed_stores();
         packed_fetches();
         packed_units();
         packed_halves_shared(ctx, surface);
         norm16_view_samples();
#ifdef __wasi__
         norm16_views_refused();
         norm16_stores_refused();
#endif
         large_view_samples();
         /* Both patterns and their doubles are normal floats. The low
          * bytes give the first two channels of each view. */
         view_follows_writes(GL_RGBA8, 0x3e802010, 16, 32);
         view_follows_writes(GL_RG16, 0x20001000, 16, 32);
         multimip_reinterpret_views();
         for (enum other_write how = OTHER_DRAW; how < OTHER_WRITES; ++how)
            view_follows_other_context(ctx, surface, how);
         swizzled_compute();
         compute_sampler_state_lowering();
         packed_image_headers();
         packed_image_switches();
         packed_image_multimip();
         packed_image_aliases();
         compute_image_aliases();
         packed_norm16_view();
         packed_norm16_mixed();
         compute_layer_aliases();
         r11g11b10_image_alias();
         emulated_compute_2d_dispatch();
         gs_routed_strips();
         gs_viewports();
         gs_chunking_and_oom_guard();
         multimip_image_aliases();
         signed_deref_atomics();
         early_fragment_tests();
      }
      shared_persistent_map(ctx, surface);
      buffer_read_sources();
      large_buffers();
      run_from_gl(33, flat_varyings, "flat varyings");
      rewritten_flat_indices(false);
      gs_indices(ctx, surface);
      batched_copies();
      run_from_gl(43, shader_barriers, "shader barriers");
      finish_waits();
#ifndef __wasi__
      unlimited_frames(surface);
#endif
   }

   p_glBindVertexArray(0);
   p_glDeleteVertexArrays(1, &vao);
   p_glUseProgram(0);
   p_glDeleteProgram(prog);
   p_glDeleteShader(v);
   p_glDeleteShader(f);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(ctx);
}

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
/* Linked with -Wl,--wrap=pthread_create in the st build: Mesa must never
 * try to start a thread there, and a stub that fails quietly would hide it. */
int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int
__wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
   (void)t; (void)a; (void)fn; (void)arg;
   ++failures;
   note("FAIL a thread was started in the single-threaded build");
   return 11; /* EAGAIN */
}
#endif

/* library_wink_test.js: linking this in is what publishes the raw export. */
void wink_test_publish(void);

static int
run_pass(const char *label)
{
   wink_init_attribs ia;
   wink_init_attribs_default(&ia);
   ia.flags = init_flags;
   int status = wink_init(&ia);
   if (status != WINK_OK) {
      note("FAIL %s: init: %s", label, wink_status_string(status));
      return 1;
   }
   note("-- %s", label);
   CHECK(load_gl() == 0, "GL lookup");
   CHECK(wink_get_proc_address("glPolygonOffsetClampEXT"), "no glPolygonOffsetClampEXT");
   CHECK(wink_get_proc_address("glBlendBarrierKHR"), "no glBlendBarrierKHR");
   CHECK(!wink_get_proc_address("eglGetDisplay"), "eglGetDisplay resolved");

   int core = 0, compat = 0, es = 0;
   wink_query_versions(&core, &compat, &es);
   note("versions: core %d, compat %d, es %d", core, compat, es);
   CHECK(core >= 33 && es >= 32, "versions too low");

   wink_surface_attribs sa;
   wink_surface_attribs_default(&sa);
   sa.canvas = "#canvas";
   sa.width = W;
   sa.height = H;
   sa.manage_canvas_size = 1;
#ifndef __EMSCRIPTEN__
   sa.offscreen = 1;
#endif
   wink_surface *surface = wink_surface_create(&sa, &status);
   CHECK(surface, "surface: %s", wink_status_string(status));
   if (!surface)
      return 1;

   /* Pacing: unpaced by default in the ordinary mode; a paced swap and a
    * bare yield both suspend on this thread and come back. */
   if (!(init_flags & WINK_INIT_GL_ON_MAIN_THREAD)) {
      wink_yield_frames(0);
      wink_yield_frames(1);
   }
   CHECK(wink_swap_interval(surface, -2) == WINK_ERROR_BAD_ATTRIBUTE, "swap interval -2 accepted");

   exercise("es", WINK_API_OPENGL_ES, surface);
   exercise("core", WINK_API_OPENGL_CORE, surface);
   exercise("compat", WINK_API_OPENGL_COMPAT, surface);
   compressed(label, surface);
   multidraw_quads(label, surface);
   vertex_offsets(label, surface);
   indexed_indirect(label, surface);
   client_arrays(label, surface);
   big_uploads(label, surface);
   glthread_queries(label, surface);
   sync_objects(label, surface);
   client_textures(label, surface);
   alphaless_targets(label, surface);
   texel_fetch_contexts(label, surface);
   rectangle_program_context(label, surface);
   newest_core_context(label, surface, uniform_set_once);
   newest_core_context(label, surface, view_conversions);
   newest_core_context(label, surface, image_renderbuffers);
   partial_store_context(label, surface);

   /* A version that does not exist is refused, not quietly lowered. */
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   ca.major = 9;
   wink_context *none = wink_context_create(&ca, &status);
   CHECK(!none && status == WINK_ERROR_BAD_VERSION, "core 9.0 was not refused");

   wink_surface_destroy(surface);
   wink_shutdown();
   return 0;
}

#ifdef __EMSCRIPTEN__
/* library_wink_test.js. A page can lose its device only once, so each way has
 * a page of its own. */
enum loss { LOSS_NONE, LOSS_BEFORE_READ, LOSS_DURING_MAP };
int wink_test_loss(void);
void wink_test_lose_device(void);
void wink_test_watch_maps(int lose);
int wink_test_maps(void);

/* The browser reports a loss some time later, and turns of the event loop can
 * all come before that, so this waits for frames. */
static void
wait_for_loss(void)
{
   for (unsigned frames = 0; frames < 1000 && !wink_device_lost(); ++frames)
      wink_yield_frames(1);
   CHECK(wink_device_lost(), "lost device: the loss was not reported");
}

static void
read_lost_device(enum loss loss)
{
   GLubyte px[4] = {0};
   p_glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   CHECK(near(px, 64, 128, 191), "lost device: read %u,%u,%u before the loss", px[0], px[1], px[2]);
   CHECK(p_glGetError() == GL_NO_ERROR && !wink_device_lost(), "lost device: lost before the test");

   if (loss == LOSS_BEFORE_READ) {
      wink_test_lose_device();
      wait_for_loss();
   }
   wink_test_watch_maps(loss == LOSS_DURING_MAP);
   p_glClear(GL_COLOR_BUFFER_BIT);
   p_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   const GLenum error = p_glGetError();
   CHECK(error == GL_OUT_OF_MEMORY, "lost device: the read ended with GL error 0x%x", error);
   CHECK(wink_test_maps() == 1, "lost device: %d maps in the read", wink_test_maps());
   wait_for_loss();
}

/* A read returns, with an error, whether the device is already lost or is lost
 * while the read waits for its buffer. */
static int
lost_device(enum loss loss)
{
   wink_init_attribs ia;
   wink_init_attribs_default(&ia);
   int status = wink_init(&ia);
   wink_surface_attribs sa;
   wink_surface_attribs_default(&sa);
   sa.canvas = "#canvas";
   sa.width = W;
   sa.height = H;
   wink_surface *surface = wink_surface_create(&sa, &status);
   wink_context_attribs ca;
   wink_context_attribs_default(&ca);
   ca.api = WINK_API_OPENGL_CORE;
   wink_context *context = wink_context_create(&ca, &status);
   const bool ready = surface && context && wink_make_current(context, surface, surface) == WINK_OK && load_gl() == 0;
   CHECK(ready, "lost device: no context");
   if (ready)
      read_lost_device(loss);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(context);
   wink_surface_destroy(surface);
   wink_shutdown();
   note(failures ? "FAILED %d" : "PASS", failures);
   return failures;
}
#endif

static int
run_all(void)
{
   run_pass("native compression");
   /* And again from a fresh device with ASTC and ETC2 hidden from the
    * driver: st/mesa must still expose GL ES 3.2, decoding on the CPU. */
   wink_setenv("GEX_WGPU_NO_ASTC", "1");
   wink_setenv("GEX_WGPU_NO_ETC2", "1");
   run_pass("cpu-decoded compression");
   wink_setenv("GEX_WGPU_NO_ASTC", NULL);
   wink_setenv("GEX_WGPU_NO_ETC2", NULL);
   note(failures ? "FAILED %d" : "PASS", failures);
   return failures;
}

#ifdef __EMSCRIPTEN__
/* How deep this thread's C stack went, which is what the manifest's
 * STACK_SIZE and a GL thread's stack are sized by: what is below the
 * stack pointer marked first, and what was written over found after. */
#define STACK_MARK 0xa5
static void
mark_stack(void)
{
   const uintptr_t end = emscripten_stack_get_end(), here = emscripten_stack_get_current();
   if (here > end + 8192)
      memset((void *)end, STACK_MARK, here - end - 4096);
}

static void
note_stack(void)
{
   const uintptr_t end = emscripten_stack_get_end(), base = emscripten_stack_get_base();
   const uint8_t *p = (const uint8_t *)end;
   while ((uintptr_t)p < base && *p == STACK_MARK)
      ++p;
   note("stack: %u KiB deep of %u KiB", (unsigned)((base - (uintptr_t)p) >> 10),
        (unsigned)((base - end) >> 10));
}

EMSCRIPTEN_KEEPALIVE int
wink_smoke_main(void)
{
   wink_test_publish();
   mark_stack();
   const enum loss loss = wink_test_loss();
   const int failed = loss == LOSS_NONE ? run_all() : lost_device(loss);
   note_stack();
   return failed;
}
#else
int
main(void)
{
   return run_all();
}
#endif

#ifdef __EMSCRIPTEN_PTHREADS__
/* The same suite from a worker, with GL executed on the main thread: this
 * returns at once, so the main thread stays free to be the driver thread,
 * and the result arrives through Module.winkSmokeDone. */
static void *
smoke_thread(void *arg)
{
   (void)arg;
   init_flags = WINK_INIT_GL_ON_MAIN_THREAD;
   int rc = run_all();
   MAIN_THREAD_ASYNC_EM_ASM({ Module['winkSmokeDone']($0); }, rc);
   return NULL;
}

EMSCRIPTEN_KEEPALIVE int
wink_smoke_start_worker(void)
{
   pthread_t thread;
   if (pthread_create(&thread, NULL, smoke_thread, NULL) != 0)
      return 1;
   pthread_detach(thread);
   return 0;
}

/* library_wink_test.js: on this thread's event loop, call the named export
 * through WebAssembly.promising, as the .NET runtime enters its exports. */
void wink_test_run_promising(const char *export_name);

/* The same suite again, on a worker that owns the canvas: wink in its
 * ordinary mode, with the device, the OffscreenCanvas and JSPI all on the
 * worker. The body is entered through promising from the worker's event
 * loop -- pthread entry points are not -- and reports to the main thread. */
EMSCRIPTEN_KEEPALIVE int
wink_smoke_offscreen_body(void)
{
   init_flags = 0;
   CHECK(!emscripten_is_main_browser_thread(), "offscreen body on the main thread");
   int rc = run_all();
   MAIN_THREAD_ASYNC_EM_ASM({ Module['winkSmokeDone']($0); }, rc);
   emscripten_runtime_keepalive_pop();
   return rc;
}

static void *
offscreen_thread(void *arg)
{
   (void)arg;
   /* Return from the entry point, but keep the worker for the body. */
   emscripten_runtime_keepalive_push();
   wink_test_run_promising("wink_smoke_offscreen_body");
   return NULL;
}

EMSCRIPTEN_KEEPALIVE int
wink_smoke_start_offscreen(void)
{
   pthread_attr_t attr;
   pthread_attr_init(&attr);
   /* "#canvas" is Module.canvas; it arrives as an OffscreenCanvas. */
   emscripten_pthread_attr_settransferredcanvases(&attr, "#canvas");
   pthread_t thread;
   int rc = pthread_create(&thread, &attr, offscreen_thread, NULL);
   pthread_attr_destroy(&attr);
   if (rc != 0)
      return 1;
   pthread_detach(thread);
   return 0;
}
#endif
