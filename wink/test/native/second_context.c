/* SPDX-License-Identifier: MIT */
/*
 * A second context, created and used on another thread while the first one is
 * inside the driver. What the driver makes for the first shader with early
 * fragment tests and a store goes through an error scope that belongs to the
 * screen, so the second context has to wait until the first has left it.
 *
 * This program stands in for three functions that libwink calls, and passes
 * the calls on:
 * - wgpuInstanceRequestAdapter asks for Dawn's null backend. No GPU is needed.
 * - wgpuDevicePushErrorScope stops the first context at its first call, starts
 *   the second one, and goes on when that is done or waits for a lock.
 * - pthread_mutex_lock, which Mesa's mtx_lock is, tells whether the second
 *   context waits.
 */
#define _GNU_SOURCE
#include <GL/gl.h>
#include <GL/glext.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include <webgpu/webgpu.h>

#include "wink.h"

enum {
   MILLISECOND = 1000000,
   /* A lock that the first context holds stays taken for as long as it stops. */
   BLOCKED_MS = 200,
   HANG_MS = 60000,
};

static atomic_int failures;
static atomic_bool stopped, second_waits, second_done;
static _Thread_local bool is_first, is_second;
static pthread_t second;

#define CHECK(cond, ...) do {                                          \
      if (!(cond)) {                                                   \
         ++failures;                                                   \
         printf("FAIL " __VA_ARGS__);                                  \
         putchar('\n');                                                \
         fflush(stdout);                                               \
      }                                                                \
   } while (0)

#define NEXT(function) ((__typeof__(&function))dlsym(RTLD_NEXT, #function))

#define GL_FUNCS(X)                                                              \
   X(GLenum, GetError, (void))                                                   \
   X(GLuint, CreateShader, (GLenum))                                             \
   X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
   X(void, CompileShader, (GLuint))                                              \
   X(GLuint, CreateProgram, (void))                                              \
   X(void, AttachShader, (GLuint, GLuint))                                       \
   X(void, LinkProgram, (GLuint))                                                \
   X(void, GetProgramiv, (GLuint, GLenum, GLint *))                              \
   X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))
#define X(ret, name, params) static ret (*p_gl##name) params;
GL_FUNCS(X)
#undef X

static void
storing_program(const char *who)
{
   static const char *const sources[2] = {
      "#version 150 core\n"
      "void main() { gl_Position = vec4(0, 0, 0, 1); }\n",
      "#version 150 core\n"
      "#extension GL_ARB_shader_image_load_store : require\n"
      "layout(early_fragment_tests) in;\n"
      "layout(r32ui) writeonly uniform uimage2D image;\n"
      "out vec4 color;\n"
      "void main() { imageStore(image, ivec2(0), uvec4(1)); color = vec4(1); }\n",
   };
   static const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
   const GLuint program = p_glCreateProgram();
   for (int i = 0; i < 2; ++i) {
      const GLuint shader = p_glCreateShader(stages[i]);
      p_glShaderSource(shader, 1, &sources[i], NULL);
      p_glCompileShader(shader);
      p_glAttachShader(program, shader);
   }
   p_glLinkProgram(program);
   GLint linked = 0;
   char log[1024] = "";
   p_glGetProgramiv(program, GL_LINK_STATUS, &linked);
   p_glGetProgramInfoLog(program, sizeof(log), NULL, log);
   const GLenum error = p_glGetError();
   CHECK(linked && error == GL_NO_ERROR, "the %s context's program: error %x %s", who, error, log);
}

static void
use_context(const char *who)
{
   wink_context_attribs attribs;
   wink_context_attribs_default(&attribs);
   attribs.api = WINK_API_OPENGL_CORE;
   int status = 0;
   wink_context *context = wink_context_create(&attribs, &status);
   CHECK(context, "the %s context: %d", who, status);
   if (!context)
      return;
   wink_make_current(context, NULL, NULL);
   storing_program(who);
   wink_make_current(NULL, NULL, NULL);
   wink_context_destroy(context);
}

static void *
second_main(void *unused)
{
   (void)unused;
   is_second = true;
   use_context("second");
   second_done = true;
   return NULL;
}

static void
start_second_and_wait(void)
{
   if (pthread_create(&second, NULL, second_main, NULL) != 0) {
      CHECK(false, "no thread for the second context");
      return;
   }
   int blocked = 0, waited = 0;
   while (!second_done && blocked < BLOCKED_MS && waited < HANG_MS) {
      nanosleep(&(struct timespec){.tv_nsec = MILLISECOND}, NULL);
      blocked = second_waits ? blocked + 1 : 0;
      ++waited;
   }
   CHECK(!second_done, "the second context did not wait for the first");
   CHECK(waited < HANG_MS, "the second context neither waits nor ends");
   stopped = false;
}

WGPU_EXPORT void
wgpuDevicePushErrorScope(WGPUDevice device, WGPUErrorFilter filter)
{
   if (is_first) {
      is_first = false;
      stopped = true;
      start_second_and_wait();
   }
   NEXT(wgpuDevicePushErrorScope)(device, filter);
}

__attribute__((visibility("default"))) int
pthread_mutex_lock(pthread_mutex_t *mutex)
{
   static __typeof__(&pthread_mutex_lock) lock;
   if (!lock)
      lock = NEXT(pthread_mutex_lock);
   if (!is_second || !stopped)
      return lock(mutex);
   if (pthread_mutex_trylock(mutex) == 0)
      return 0;
   second_waits = true;
   const int result = lock(mutex);
   second_waits = false;
   return result;
}

WGPU_EXPORT WGPUFuture
wgpuInstanceRequestAdapter(WGPUInstance instance, const WGPURequestAdapterOptions *options,
                           WGPURequestAdapterCallbackInfo callback)
{
   WGPURequestAdapterOptions null_backend = *options;
   null_backend.backendType = WGPUBackendType_Null;
   return NEXT(wgpuInstanceRequestAdapter)(instance, &null_backend, callback);
}

int
main(void)
{
   const int status = wink_init(NULL);
   if (status != WINK_OK) {
      printf("FAIL wink_init: %d\n", status);
      return 1;
   }
#define X(ret, name, params) p_gl##name = (ret (*) params)wink_get_proc_address("gl" #name);
   GL_FUNCS(X)
#undef X
   is_first = true;
   use_context("first");
   CHECK(!is_first, "the first context opened no error scope");
   if (!is_first)
      pthread_join(second, NULL);
   printf(failures ? "FAILED %d\n" : "second context: OK\n", failures);
   return failures != 0;
}
