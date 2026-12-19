/* Random sequences over one buffer that two sharing contexts map, write, copy
 * and read, checked against a model of what OpenGL says each read returns.
 * Included by wink_smoke.c, which gives both contexts one thread, and by
 * wink_threaded_map_test.c, where each has its own, for their CHECK and their
 * GL entry points.
 *
 * The model keeps, for every byte, what the buffer holds and what the
 * application wrote through the mapping and has not made visible yet, and for
 * every word who may still be using it. An operation whose result OpenGL
 * leaves open -- a race, a write that was never flushed -- is not run, so a
 * mismatch is always the driver's. A failure prints its seed and the shortest
 * sequence found that still fails. */

#ifndef MAP_MODEL_FIRST_SEED
#define MAP_MODEL_FIRST_SEED 1
#endif
#ifndef MAP_MODEL_SEEDS
#define MAP_MODEL_SEEDS 40
#endif

/* Two of the driver's 4 KiB comparison blocks. A buffer may go on behind what
 * the sequences use: over 64 KiB, the driver keeps no copy of one until
 * something needs it. */
enum {
   MODEL_WORDS = 2048, MODEL_BYTES = MODEL_WORDS * 4, MODEL_LARGE_BYTES = 80 * 1024,
   MODEL_OPS = 60, MODEL_PICKS = 4
};

enum model_kind {
   MODEL_MAP, MODEL_UNMAP, MODEL_CPU_WRITE, MODEL_CPU_READ, MODEL_FLUSH_RANGE,
   MODEL_ADD, MODEL_STORE, MODEL_DRAW_STORE, MODEL_LOAD, MODEL_UNIFORM_LOAD,
   MODEL_DRAW_VERTICES, MODEL_DRAW_INDICES, MODEL_FEED_VERTICES,
   MODEL_FEED_INDICES, MODEL_FEED_IN, MODEL_READ_PIXELS, MODEL_CLEAR_WORDS,
   MODEL_CLEAR_BYTES, MODEL_SUBDATA, MODEL_BUFFER_DATA, MODEL_INVALIDATE,
   MODEL_COPY_IN, MODEL_COPY_OUT, MODEL_COPY_WITHIN, MODEL_GET,
   MODEL_SERVER_BARRIER, MODEL_BARRIER, MODEL_FLUSH, MODEL_FINISH, MODEL_FENCE,
   MODEL_FENCE_ELSEWHERE, MODEL_FRAME, MODEL_KINDS,
   MODEL_FENCE_WAIT = MODEL_KINDS /* the other half of a fence elsewhere */
};

static const char *const model_names[MODEL_KINDS] = {
   "map", "unmap", "cpu write", "cpu read", "flush range", "shader add",
   "shader store", "draw store", "shader load", "uniform load",
   "draw vertices", "draw indices", "feed vertices", "feed indices", "feed in",
   "read pixels", "clear words", "clear bytes", "subdata", "buffer data",
   "invalidate data", "copy in", "copy out", "copy within", "get",
   "server barrier", "barrier", "glFlush", "glFinish", "fence",
   "fence elsewhere", "clear color",
};

/* How often each is tried. */
static const uint8_t model_weights[MODEL_KINDS] = {
   [MODEL_MAP] = 14, [MODEL_UNMAP] = 6, [MODEL_CPU_WRITE] = 26, [MODEL_CPU_READ] = 10,
   [MODEL_FLUSH_RANGE] = 12, [MODEL_ADD] = 12, [MODEL_STORE] = 4, [MODEL_DRAW_STORE] = 4,
   [MODEL_LOAD] = 3, [MODEL_UNIFORM_LOAD] = 2, [MODEL_DRAW_VERTICES] = 2,
   [MODEL_DRAW_INDICES] = 2, [MODEL_FEED_VERTICES] = 2, [MODEL_FEED_INDICES] = 4,
   [MODEL_FEED_IN] = 3, [MODEL_READ_PIXELS] = 3, [MODEL_CLEAR_WORDS] = 3,
   [MODEL_CLEAR_BYTES] = 2, [MODEL_SUBDATA] = 5, [MODEL_BUFFER_DATA] = 2,
   [MODEL_INVALIDATE] = 1, [MODEL_COPY_IN] = 3, [MODEL_COPY_OUT] = 3,
   [MODEL_COPY_WITHIN] = 3, [MODEL_GET] = 4, [MODEL_SERVER_BARRIER] = 6,
   [MODEL_BARRIER] = 12, [MODEL_FLUSH] = 4, [MODEL_FINISH] = 14, [MODEL_FENCE] = 4,
   [MODEL_FENCE_ELSEWHERE] = 4, [MODEL_FRAME] = 3,
};

/* In every other group of seeds, how often instead: little that submits a
 * batch, and much that goes into one. */
static const uint8_t model_held_weights[MODEL_KINDS] = {
   [MODEL_MAP] = 60, [MODEL_UNMAP] = 40, [MODEL_CPU_WRITE] = 8, [MODEL_CPU_READ] = 3,
   [MODEL_FLUSH_RANGE] = 8, [MODEL_ADD] = 5, [MODEL_STORE] = 2, [MODEL_DRAW_STORE] = 14,
   [MODEL_LOAD] = 1, [MODEL_UNIFORM_LOAD] = 1, [MODEL_DRAW_VERTICES] = 40,
   [MODEL_DRAW_INDICES] = 8, [MODEL_FEED_VERTICES] = 1, [MODEL_FEED_INDICES] = 3,
   [MODEL_FEED_IN] = 2, [MODEL_READ_PIXELS] = 2, [MODEL_CLEAR_WORDS] = 3,
   [MODEL_CLEAR_BYTES] = 5, [MODEL_SUBDATA] = 60, [MODEL_BUFFER_DATA] = 2,
   [MODEL_INVALIDATE] = 1, [MODEL_COPY_IN] = 3, [MODEL_COPY_OUT] = 6,
   [MODEL_COPY_WITHIN] = 2, [MODEL_GET] = 2, [MODEL_SERVER_BARRIER] = 2,
   [MODEL_BARRIER] = 1, [MODEL_FLUSH] = 1, [MODEL_FINISH] = 4, [MODEL_FENCE] = 1,
   [MODEL_FENCE_ELSEWHERE] = 1, [MODEL_FRAME] = 24,
};

struct model_op {
   uint8_t kind, ctx;
   /* Whether its context then waits for the driver to have run it, without
    * submitting it to the GPU. With a thread each, the other context's next
    * call may otherwise run first. */
   bool waits;
   uint8_t picks, pick[MODEL_PICKS]; /* indices into model_places */
   uint16_t offset, length;
   uint16_t to; /* where a copy puts the bytes */
   GLbitfield flags;
   uint32_t value;
};

/* Words the operations meet at: neighbours, and both sides of a block edge. */
static const uint16_t model_places[] = {0, 1, 2, 3, 5, 1022, 1023, 1024, 1025, MODEL_WORDS - 1};
/* Few, so that what is written is often what was there before. */
static const uint32_t model_values[] = {0, 0, 1, 2, 17, 34};

#define MODEL_COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* A buffer as the server has it. `user` is 1 + the context whose commands may
 * still write a word, `readers` a bit for each that may still read it, and
 * `stored` 1 + the context whose shader wrote it without a barrier since. */
struct model_buffer {
   GLuint name;
   uint8_t bytes[MODEL_BYTES], defined[MODEL_BYTES];
   uint8_t user[MODEL_WORDS], readers[MODEL_WORDS], stored[MODEL_WORDS];
   /* What the draws of each context since its last flush did with it. */
   uint8_t drawn[2];
};

enum { MODEL_DRAWN_FROM = 1, MODEL_DRAWN_INTO = 2 };

enum model_seen { MODEL_SEEN, MODEL_NEEDS_FINISH, MODEL_NEEDS_BARRIER };

struct model {
   struct model_buffer buffer, other;
   bool immutable, large;
   /* The mapping: what the application wrote that the server cannot see, and
    * how far the server's last write of a word is from the application. */
   uint8_t *map;
   GLbitfield flags;
   unsigned map_offset, map_length;
   uint8_t unsent[MODEL_BYTES], written[MODEL_BYTES];
   uint8_t seen[MODEL_WORDS];
   /* 1 + the context that last mapped, unmapped or renewed the buffer, until
    * it has finished. */
   uint8_t changed_by;
   /* A bit for each context with calls on the buffers that the driver may
    * not have run yet. */
   uint8_t queued;
   char failure[200];
};

struct model_context {
   wink_context *ctx;
   GLuint add, load, load_uniform, draw, vao, framebuffer, pixels;
   /* [0] fetch a vertex attribute, [1] an index: captured, or stored by the
    * fragment shader. */
   GLuint feed[2], feed_draw[2];
};

struct model_run {
   wink_surface *surface;
   struct model_context contexts[2];
   unsigned current;
   /* Runs an operation on the other context's own thread, if it has one. The
    * first context then stays current on this one. */
   bool (*hand_over)(struct model_run *, const struct model_op *);
   /* Whether a context keeps its batch open as the other is made current. */
   bool holds_batches;
   GLsync fence;
   struct model m;
};

static uint32_t
model_random(uint32_t *state)
{
   uint32_t x = *state;
   x ^= x << 13;
   x ^= x >> 17;
   x ^= x << 5;
   return *state = x;
}

static uint32_t
model_below(uint32_t *state, uint32_t n)
{
   return (model_random(state) >> 4) % n;
}

static unsigned
model_least(unsigned a, unsigned b)
{
   return a < b ? a : b;
}

static uint8_t
model_byte(uint32_t value, unsigned at)
{
   return (uint8_t)(value >> (8 * (at & 3)));
}

static void
model_fail(struct model *m, const char *what, unsigned at, unsigned got, unsigned want)
{
   if (!m->failure[0])
      snprintf(m->failure, sizeof(m->failure), "%s: byte %u (word %u) is %u, wanted %u",
               what, at, at / 4, got, want);
}

/* Whether a command of `ctx` may read, or write, these bytes now. */
static bool
model_server_may(const struct model *m, const struct model_buffer *b, unsigned ctx,
                 unsigned offset, unsigned length, bool write)
{
   const bool mapped = b == &m->buffer && m->map;
   if (mapped && !(m->flags & GL_MAP_PERSISTENT_BIT))
      return false;
   for (unsigned w = offset / 4; w <= (offset + length - 1) / 4; ++w) {
      if ((b->user[w] && b->user[w] != ctx + 1) || b->stored[w] ||
          (write && (b->readers[w] & ~(1u << ctx))))
         return false;
      for (unsigned i = w * 4; mapped && i < w * 4 + 4; ++i)
         if (m->unsent[i])
            return false;
   }
   return true;
}

static void
model_server_read(struct model_buffer *b, unsigned ctx, unsigned offset, unsigned length)
{
   for (unsigned w = offset / 4; w <= (offset + length - 1) / 4; ++w)
      b->readers[w] |= 1u << ctx;
}

static void
model_server_wrote(struct model *m, struct model_buffer *b, unsigned ctx,
                   unsigned offset, unsigned length, bool shader)
{
   for (unsigned w = offset / 4; w <= (offset + length - 1) / 4; ++w) {
      b->user[w] = ctx + 1;
      b->stored[w] = shader ? ctx + 1 : 0;
      if (b == &m->buffer)
         m->seen[w] = MODEL_NEEDS_BARRIER;
   }
}

static bool
model_is_defined(const struct model_buffer *b, unsigned offset, unsigned length)
{
   for (unsigned i = offset; i < offset + length; ++i)
      if (!b->defined[i])
         return false;
   return true;
}

/* What a command writes: the same byte pattern throughout. */
static void
model_fill(struct model_buffer *b, unsigned offset, unsigned length, uint32_t value)
{
   for (unsigned i = offset; i < offset + length; ++i) {
      b->bytes[i] = model_byte(value, i);
      b->defined[i] = 1;
   }
}

/* Every command of `ctx` so far has completed. */
static void
model_finished(struct model *m, unsigned ctx)
{
   if (m->changed_by == ctx + 1)
      m->changed_by = 0;
   for (unsigned w = 0; w < MODEL_WORDS; ++w) {
      if (m->buffer.user[w] == ctx + 1) {
         m->buffer.user[w] = 0;
         if (m->seen[w] == MODEL_NEEDS_FINISH)
            m->seen[w] = MODEL_SEEN;
      }
      if (m->other.user[w] == ctx + 1)
         m->other.user[w] = 0;
      m->buffer.readers[w] &= ~(1u << ctx);
      m->other.readers[w] &= ~(1u << ctx);
   }
}

static void
model_bind_storage(const struct model *m)
{
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m->buffer.name);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m->other.name);
}

static void
model_unbind_storage(void)
{
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
   p_glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
   p_glUseProgram(0);
}

static GLsizeiptr
model_size(const struct model *m)
{
   return m->large ? MODEL_LARGE_BYTES : MODEL_BYTES;
}

static bool
model_flushes_itself(const struct model *m)
{
   return m->flags & GL_MAP_FLUSH_EXPLICIT_BIT;
}

/* The application's writes to [offset, offset + length) reach the server, for
 * commands of `ctx` at once and for the other context once it has finished. */
static void
model_client_sent(struct model *m, unsigned ctx, unsigned offset, unsigned length)
{
   for (unsigned i = offset; i < offset + length; ++i) {
      if (!m->unsent[i])
         continue;
      m->unsent[i] = 0;
      m->buffer.bytes[i] = m->written[i];
      m->buffer.defined[i] = 1;
      m->buffer.user[i / 4] = ctx + 1;
   }
}

/* Shaders' writes reach the commands after it. */
static void
model_server_barrier(struct model *m, unsigned ctx)
{
   for (unsigned w = 0; w < MODEL_WORDS; ++w) {
      if (m->other.stored[w] == ctx + 1)
         m->other.stored[w] = 0;
      if (m->buffer.stored[w] == ctx + 1) {
         m->buffer.stored[w] = 0;
         m->buffer.user[w] = ctx + 1;
      }
   }
}

/* And the mapping, as the application's writes reach the server. */
static void
model_barrier(struct model *m, unsigned ctx)
{
   model_server_barrier(m, ctx);
   for (unsigned w = 0; w < MODEL_WORDS; ++w) {
      if (m->seen[w] == MODEL_NEEDS_BARRIER &&
          (!m->buffer.user[w] || m->buffer.user[w] == ctx + 1)) {
         m->seen[w] = MODEL_NEEDS_FINISH;
         m->buffer.user[w] = ctx + 1;
      }
   }
   if (m->map && (m->flags & GL_MAP_PERSISTENT_BIT) && !model_flushes_itself(m))
      model_client_sent(m, ctx, 0, MODEL_BYTES);
}

static bool
model_map(struct model_run *r, const struct model_op *op)
{
   struct model *m = &r->m;
   struct model_buffer *b = &m->buffer;
   const GLbitfield persistent = op->flags & GL_MAP_PERSISTENT_BIT;
   const bool synced = !(op->flags & GL_MAP_UNSYNCHRONIZED_BIT);
   const bool drops_all = op->flags & GL_MAP_INVALIDATE_BUFFER_BIT;
   const bool drops = drops_all || (op->flags & GL_MAP_INVALIDATE_RANGE_BIT);
   if (m->map || (persistent && !m->immutable))
      return false;
   const unsigned from = drops_all ? 0 : op->offset;
   const unsigned length = drops_all ? MODEL_BYTES : op->length;
   for (unsigned w = from / 4; w <= (from + length - 1) / 4; ++w) {
      /* What the other context has written there and not finished is still
       * to arrive, and the application leaves those words alone until then. */
      if ((synced || !persistent) && b->stored[w])
         return false;
      if (drops && (b->user[w] || b->readers[w] || b->stored[w]))
         return false;
   }
   if (drops)
      memset(b->defined + from, 0, length);
   /* Mapping waits for what this context did to the range. */
   for (unsigned w = op->offset / 4; synced && w <= (op->offset + op->length - 1) / 4; ++w) {
      if (b->user[w] && b->user[w] != op->ctx + 1) {
         m->seen[w] = MODEL_NEEDS_BARRIER;
         continue;
      }
      b->user[w] = 0;
      b->readers[w] &= ~(1u << op->ctx);
      m->seen[w] = MODEL_SEEN;
   }
   m->flags = op->flags;
   m->map_offset = op->offset;
   m->map_length = op->length;
   m->map = p_glMapBufferRange(GL_COPY_READ_BUFFER, op->offset, op->length, op->flags);
   if (!m->map)
      snprintf(m->failure, sizeof(m->failure), "the map failed");
   return true;
}

static void
model_unmap(struct model *m, unsigned ctx)
{
   if (!model_flushes_itself(m))
      model_client_sent(m, ctx, 0, MODEL_BYTES);
   /* Written and never flushed: OpenGL leaves what the buffer holds open. */
   for (unsigned i = 0; i < MODEL_BYTES; ++i)
      if (m->unsent[i])
         m->unsent[i] = m->buffer.defined[i] = 0;
   p_glUnmapBuffer(GL_COPY_READ_BUFFER);
   m->map = NULL;
   m->flags = 0;
}

static bool
model_in_map(const struct model *m, const struct model_op *op)
{
   return m->map && op->offset >= m->map_offset &&
          op->offset + op->length <= m->map_offset + m->map_length;
}

/* Whether the application may write, or flush, these bytes of the mapping.
 * It need not have asked to see what the server wrote there. */
static bool
model_client_may(const struct model *m, unsigned offset, unsigned length)
{
   for (unsigned w = offset / 4; w <= (offset + length - 1) / 4; ++w)
      if (m->buffer.user[w] || m->buffer.readers[w])
         return false;
   return true;
}

static bool
model_cpu_write(struct model *m, const struct model_op *op)
{
   if (!model_in_map(m, op) || !(m->flags & GL_MAP_WRITE_BIT) ||
       !model_client_may(m, op->offset, op->length))
      return false;
   const bool at_once = (m->flags & GL_MAP_COHERENT_BIT) && !model_flushes_itself(m);
   for (unsigned i = op->offset; i < op->offset + op->length; ++i) {
      m->map[i - m->map_offset] = model_byte(op->value, i);
      if (at_once) {
         m->buffer.bytes[i] = model_byte(op->value, i);
         m->buffer.defined[i] = 1;
      } else {
         m->written[i] = model_byte(op->value, i);
         m->unsent[i] = 1;
      }
      /* All of a word: whatever a shader left there is gone. */
      if ((i & 3) == 3 && i >= op->offset + 3) {
         m->buffer.stored[i / 4] = 0;
         m->seen[i / 4] = MODEL_SEEN;
      }
   }
   return true;
}

static bool
model_cpu_read(struct model *m, const struct model_op *op)
{
   if (!model_in_map(m, op) || !(m->flags & GL_MAP_READ_BIT))
      return false;
   for (unsigned i = op->offset; i < op->offset + op->length; ++i) {
      const unsigned w = i / 4;
      if (m->unsent[i]) {
         if (m->map[i - m->map_offset] != m->written[i])
            model_fail(m, "the mapping, unsent", i, m->map[i - m->map_offset], m->written[i]);
         continue;
      }
      const bool current = m->flags & GL_MAP_COHERENT_BIT || m->seen[w] == MODEL_SEEN;
      if (m->buffer.user[w] || !current || !m->buffer.defined[i])
         continue;
      if (m->map[i - m->map_offset] != m->buffer.bytes[i])
         model_fail(m, "the mapping", i, m->map[i - m->map_offset], m->buffer.bytes[i]);
   }
   return true;
}

static bool
model_flush_range(struct model *m, const struct model_op *op)
{
   if (!model_in_map(m, op) || !model_flushes_itself(m) ||
       !model_client_may(m, op->offset, op->length))
      return false;
   model_client_sent(m, op->ctx, op->offset, op->length);
   /* The bytes the application did not change are sent too. */
   for (unsigned w = op->offset / 4; w <= (op->offset + op->length - 1) / 4; ++w)
      m->buffer.user[w] = op->ctx + 1;
   p_glFlushMappedBufferRange(GL_COPY_READ_BUFFER, op->offset - m->map_offset, op->length);
   return true;
}

/* A draw uses a buffer. One that fetches its vertices or indices from a buffer
 * and one that stores to the same buffer are kept out of one batch: the driver
 * puts them in one render pass, which WebGPU refuses. */
static void
model_draws(struct model_buffer *b, unsigned ctx, uint8_t how)
{
   if (how && b->drawn[ctx] && b->drawn[ctx] != how) {
      p_glFlush();
      b->drawn[ctx] = 0;
   }
   b->drawn[ctx] |= how;
}

/* A shader over a few chosen words: adds to or stores them, or loads them
 * into the other buffer. */
static bool
model_shader(struct model_run *r, const struct model_op *op)
{
   struct model *m = &r->m;
   struct model_buffer *b = &m->buffer;
   const struct model_context *c = &r->contexts[op->ctx];
   const bool loads = op->kind == MODEL_LOAD || op->kind == MODEL_UNIFORM_LOAD;
   GLuint at[MODEL_PICKS];
   for (unsigned i = 0; i < MODEL_PICKS; ++i) {
      at[i] = model_places[op->pick[i % op->picks]];
      const bool defined = model_is_defined(b, at[i] * 4, 4);
      if (!model_server_may(m, b, op->ctx, at[i] * 4, 4, !loads) ||
          (loads && !model_server_may(m, &m->other, op->ctx, at[i] * 4, 4, true)) ||
          ((loads || op->kind == MODEL_ADD) && !defined))
         return false;
   }
   for (unsigned i = 0; i < op->picks; ++i) {
      uint32_t word;
      memcpy(&word, b->bytes + at[i] * 4, 4);
      word = op->kind == MODEL_ADD ? word + op->value : loads ? word : op->value;
      struct model_buffer *into = loads ? &m->other : b;
      model_fill(into, at[i] * 4, 4, word);
      model_server_wrote(m, into, op->ctx, at[i] * 4, 4, true);
      if (loads)
         model_server_read(b, op->ctx, at[i] * 4, 4);
   }
   GLuint program = c->add;
   if (loads)
      program = op->kind == MODEL_LOAD ? c->load : c->load_uniform;
   if (op->kind == MODEL_DRAW_STORE) {
      program = c->draw;
      model_draws(b, op->ctx, MODEL_DRAWN_INTO);
   }
   p_glUseProgram(program);
   model_bind_storage(m);
   if (op->kind == MODEL_UNIFORM_LOAD)
      p_glBindBufferRange(GL_UNIFORM_BUFFER, 0, b->name, 0, MODEL_BYTES);
   p_glUniform4ui(p_glGetUniformLocation(program, "at"), at[0], at[1], at[2], at[3]);
   p_glUniform4ui(p_glGetUniformLocation(program, "how"), op->picks, op->value,
                  op->kind == MODEL_ADD, 0);
   if (op->kind == MODEL_DRAW_STORE) {
      p_glBindVertexArray(c->vao);
      p_glDrawArrays(GL_TRIANGLES, 0, 3);
      p_glBindVertexArray(0);
   } else {
      p_glDispatchCompute(1, 1, 1);
   }
   p_glBindBufferBase(GL_UNIFORM_BUFFER, 0, 0);
   model_unbind_storage();
   return true;
}

static bool
model_copies(struct model *m, const struct model_op *op, struct model_buffer *from,
             struct model_buffer *to, bool shader)
{
   if (!model_server_may(m, from, op->ctx, op->offset, op->length, false) ||
       !model_server_may(m, to, op->ctx, op->to, op->length, true))
      return false;
   memcpy(to->bytes + op->to, from->bytes + op->offset, op->length);
   memcpy(to->defined + op->to, from->defined + op->offset, op->length);
   model_server_read(from, op->ctx, op->offset, op->length);
   model_server_wrote(m, to, op->ctx, op->to, op->length, shader);
   return true;
}

/* Points that each fetch one word of a buffer, as a vertex attribute or as
 * their index, and put it in another: by transform feedback, or stored by the
 * fragment shader. */
static bool
model_fetch(struct model_run *r, const struct model_op *op)
{
   struct model *m = &r->m;
   const struct model_context *c = &r->contexts[op->ctx];
   const bool draws = op->kind == MODEL_DRAW_VERTICES || op->kind == MODEL_DRAW_INDICES;
   const bool indices = op->kind == MODEL_DRAW_INDICES || op->kind == MODEL_FEED_INDICES;
   struct model_buffer *from = op->kind == MODEL_FEED_IN ? &m->other : &m->buffer;
   struct model_buffer *to = op->kind == MODEL_FEED_IN ? &m->buffer : &m->other;
   if (((op->offset | op->to | op->length) & 3) || (draws && op->length > 16) ||
       (indices && !model_is_defined(from, op->offset, op->length)) ||
       !model_copies(m, op, from, to, draws))
      return false;
   model_draws(from, op->ctx, MODEL_DRAWN_FROM);
   model_draws(to, op->ctx, draws ? MODEL_DRAWN_INTO : 0);
   const GLuint program = draws ? c->feed_draw[indices] : c->feed[indices];
   const GLsizei count = op->length / 4;
   const uintptr_t offset = op->offset;
   p_glUseProgram(program);
   p_glBindVertexArray(c->vao);
   if (indices) {
      p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, from->name);
   } else {
      p_glBindBuffer(GL_ARRAY_BUFFER, from->name);
      p_glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, 4, (const void *)offset);
      p_glEnableVertexAttribArray(0);
   }
   if (draws) {
      model_bind_storage(m);
      const GLint at = p_glGetUniformLocation(program, "at");
      for (GLsizei i = 0; i < count; ++i) {
         p_glUniform4ui(at, op->to / 4 + i, 0, 0, 0);
         if (indices)
            p_glDrawElements(GL_POINTS, 1, GL_UNSIGNED_INT, (const void *)(offset + i * 4));
         else
            p_glDrawArrays(GL_POINTS, i, 1);
      }
   } else {
      p_glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, to->name, op->to, op->length);
      p_glEnable(GL_RASTERIZER_DISCARD);
      p_glBeginTransformFeedback(GL_POINTS);
      if (indices)
         p_glDrawElements(GL_POINTS, count, GL_UNSIGNED_INT, (const void *)offset);
      else
         p_glDrawArrays(GL_POINTS, 0, count);
      p_glEndTransformFeedback();
      p_glDisable(GL_RASTERIZER_DISCARD);
      p_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
   }
   p_glDisableVertexAttribArray(0);
   p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   p_glBindVertexArray(0);
   model_unbind_storage();
   return true;
}

/* Pixels of one value, read into the buffer. */
static bool
model_read_pixels(struct model_run *r, const struct model_op *op)
{
   struct model *m = &r->m;
   const struct model_context *c = &r->contexts[op->ctx];
   if (((op->offset | op->length) & 3) || op->length > 16 ||
       !model_server_may(m, &m->buffer, op->ctx, op->offset, op->length, true))
      return false;
   model_fill(&m->buffer, op->offset, op->length, op->value);
   model_server_wrote(m, &m->buffer, op->ctx, op->offset, op->length, false);
   GLuint pixel[4];
   for (unsigned i = 0; i < 4; ++i)
      pixel[i] = model_byte(op->value, i);
   p_glBindFramebuffer(GL_FRAMEBUFFER, c->framebuffer);
   p_glClearBufferuiv(GL_COLOR, 0, pixel);
   p_glBindBuffer(GL_PIXEL_PACK_BUFFER, m->buffer.name);
   p_glReadPixels(0, 0, op->length / 4, 1, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE,
                  (void *)(uintptr_t)op->offset);
   p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   return true;
}

static bool
model_clear(struct model *m, const struct model_op *op)
{
   const bool words = op->kind == MODEL_CLEAR_WORDS;
   if (!model_server_may(m, &m->buffer, op->ctx, op->offset, op->length, true) ||
       (words && ((op->offset | op->length) & 3)))
      return false;
   const uint32_t value = words ? op->value : (op->value & 0xff) * 0x01010101u;
   model_fill(&m->buffer, op->offset, op->length, value);
   model_server_wrote(m, &m->buffer, op->ctx, op->offset, op->length, false);
   p_glClearBufferSubData(GL_COPY_READ_BUFFER, words ? GL_R32UI : GL_R8UI, op->offset,
                          op->length, GL_RED_INTEGER,
                          words ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, &value);
   return true;
}

static bool
model_subdata(struct model *m, const struct model_op *op)
{
   if (!model_server_may(m, &m->buffer, op->ctx, op->offset, op->length, true))
      return false;
   model_fill(&m->buffer, op->offset, op->length, op->value);
   model_server_wrote(m, &m->buffer, op->ctx, op->offset, op->length, false);
   p_glBufferSubData(GL_COPY_READ_BUFFER, op->offset, op->length,
                     m->buffer.bytes + op->offset);
   return true;
}

static bool
model_copy(struct model *m, const struct model_op *op)
{
   const bool in = op->kind == MODEL_COPY_IN, out = op->kind == MODEL_COPY_OUT;
   struct model_buffer *from = in ? &m->other : &m->buffer;
   struct model_buffer *to = out ? &m->other : &m->buffer;
   if (from == to && op->to < op->offset + op->length && op->offset < op->to + op->length)
      return false;
   if (!model_copies(m, op, from, to, false))
      return false;
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, m->other.name);
   p_glCopyBufferSubData(in ? GL_COPY_WRITE_BUFFER : GL_COPY_READ_BUFFER,
                         out ? GL_COPY_WRITE_BUFFER : GL_COPY_READ_BUFFER, op->offset,
                         op->to, op->length);
   return true;
}

/* New storage for the buffer, of either size, or none of what it holds. */
static bool
model_renew(struct model *m, const struct model_op *op)
{
   static uint8_t bytes[MODEL_LARGE_BYTES];
   const bool data = op->kind == MODEL_BUFFER_DATA;
   if (m->map || (data && m->immutable) ||
       !model_server_may(m, &m->buffer, op->ctx, 0, MODEL_BYTES, true))
      return false;
   model_server_wrote(m, &m->buffer, op->ctx, 0, MODEL_BYTES, false);
   if (!data) {
      memset(m->buffer.defined, 0, MODEL_BYTES);
      model_fill(&m->buffer, op->offset, op->length, op->value);
      p_glInvalidateBufferData(m->buffer.name);
      p_glBufferSubData(GL_COPY_READ_BUFFER, op->offset, op->length,
                        m->buffer.bytes + op->offset);
      return true;
   }
   m->large = op->picks & 1;
   model_fill(&m->buffer, 0, MODEL_BYTES, op->value);
   memcpy(bytes, m->buffer.bytes, MODEL_BYTES);
   p_glBufferData(GL_COPY_READ_BUFFER, model_size(m), bytes, GL_DYNAMIC_DRAW);
   return true;
}

static bool
model_get(struct model *m, struct model_buffer *b, unsigned ctx, unsigned offset,
          unsigned length)
{
   static uint8_t got[MODEL_BYTES];
   if (!model_server_may(m, b, ctx, offset, length, false))
      return false;
   p_glBindBuffer(GL_COPY_WRITE_BUFFER, b->name);
   p_glGetBufferSubData(GL_COPY_WRITE_BUFFER, offset, length, got);
   for (unsigned i = 0; i < length; ++i)
      if (b->defined[offset + i] && got[i] != b->bytes[offset + i])
         model_fail(m, b == &m->buffer ? "the buffer" : "the other buffer", offset + i,
                    got[i], b->bytes[offset + i]);
   return true;
}

static void
model_wait(struct model *m, GLsync sync, GLbitfield flags)
{
   const GLenum status = p_glClientWaitSync(sync, flags, 10000000000ull);
   if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED)
      snprintf(m->failure, sizeof(m->failure), "the fence wait returned 0x%x", status);
   p_glDeleteSync(sync);
}

static void
model_finish(struct model *m, unsigned ctx, bool fence)
{
   if (fence)
      model_wait(m, p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0),
                 GL_SYNC_FLUSH_COMMANDS_BIT);
   else
      p_glFinish();
   model_finished(m, ctx);
}

/* All but GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT that a buffer can ask for. */
#define MODEL_SERVER_BARRIER_BITS                                                        \
   (GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT |                  \
    GL_UNIFORM_BARRIER_BIT | GL_PIXEL_BUFFER_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT | \
    GL_TRANSFORM_FEEDBACK_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT)

static bool
model_run_op(struct model_run *r, const struct model_op *op)
{
   struct model *m = &r->m;
   /* Bound again every time, as a context must to see another's changes. */
   p_glBindBuffer(GL_COPY_READ_BUFFER, 0);
   p_glBindBuffer(GL_COPY_READ_BUFFER, m->buffer.name);
   switch ((enum model_kind)op->kind) {
   case MODEL_MAP:
      return model_map(r, op);
   case MODEL_UNMAP:
      if (!m->map)
         return false;
      model_unmap(m, op->ctx);
      return true;
   case MODEL_CPU_WRITE:
      return model_cpu_write(m, op);
   case MODEL_CPU_READ:
      return model_cpu_read(m, op);
   case MODEL_FLUSH_RANGE:
      return model_flush_range(m, op);
   case MODEL_ADD:
   case MODEL_STORE:
   case MODEL_DRAW_STORE:
   case MODEL_LOAD:
   case MODEL_UNIFORM_LOAD:
      return model_shader(r, op);
   case MODEL_DRAW_VERTICES:
   case MODEL_DRAW_INDICES:
   case MODEL_FEED_VERTICES:
   case MODEL_FEED_INDICES:
   case MODEL_FEED_IN:
      return model_fetch(r, op);
   case MODEL_READ_PIXELS:
      return model_read_pixels(r, op);
   case MODEL_CLEAR_WORDS:
   case MODEL_CLEAR_BYTES:
      return model_clear(m, op);
   case MODEL_SUBDATA:
      return model_subdata(m, op);
   case MODEL_BUFFER_DATA:
   case MODEL_INVALIDATE:
      return model_renew(m, op);
   case MODEL_COPY_IN:
   case MODEL_COPY_OUT:
   case MODEL_COPY_WITHIN:
      return model_copy(m, op);
   case MODEL_GET:
      return model_get(m, &m->buffer, op->ctx, op->offset, op->length);
   case MODEL_SERVER_BARRIER:
      p_glMemoryBarrier(MODEL_SERVER_BARRIER_BITS);
      model_server_barrier(m, op->ctx);
      return true;
   case MODEL_BARRIER:
      p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
      model_barrier(m, op->ctx);
      return true;
   case MODEL_FLUSH:
      p_glFlush();
      return true;
   case MODEL_FINISH:
   case MODEL_FENCE:
      model_finish(m, op->ctx, op->kind == MODEL_FENCE);
      return true;
   case MODEL_FENCE_ELSEWHERE:
      r->fence = p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
      p_glFlush();
      return true;
   case MODEL_FENCE_WAIT:
      model_wait(m, r->fence, 0);
      model_finished(m, !op->ctx);
      return true;
   case MODEL_FRAME:
      p_glClear(GL_COLOR_BUFFER_BIT);
      return true;
   }
   return false;
}

/* One operation, with its context current. */
static bool
model_step_here(struct model_run *r, const struct model_op *op)
{
   const bool ran = model_run_op(r, op);
   if (!ran || !(op->waits || op->kind == MODEL_FINISH))
      return ran;
   const GLenum error = p_glGetError();
   if (error && !r->m.failure[0])
      snprintf(r->m.failure, sizeof(r->m.failure), "GL error 0x%x in context %c after: %s",
               error, "AB"[op->ctx], model_names[op->kind]);
   return ran;
}

/* Whether calls the other context still has to run would fail after this one:
 * any that uses a buffer mapped the ordinary way, and a flush of a mapping that
 * is gone. */
static bool
model_fails_queued(const struct model *m, const struct model_op *op)
{
   if (!(m->queued & ~(1u << op->ctx)))
      return false;
   if (op->kind == MODEL_MAP)
      return !(op->flags & GL_MAP_PERSISTENT_BIT);
   return op->kind == MODEL_UNMAP && model_flushes_itself(m);
}

/* Whether this context sees the buffer mapped, or not, as the other left it.
 * It does once the other has finished, or was flushed for this one. */
static bool
model_sees_buffer(const struct model_run *r, const struct model_op *op)
{
   return !(r->hand_over || r->holds_batches) || !r->m.changed_by || r->m.changed_by == op->ctx + 1 ||
          op->kind >= MODEL_SERVER_BARRIER || op->kind == MODEL_CPU_WRITE ||
          op->kind == MODEL_CPU_READ;
}

/* Runs one operation, unless OpenGL leaves its result open here. */
static bool
model_step(struct model_run *r, const struct model_op *op)
{
   if (!model_sees_buffer(r, op) || model_fails_queued(&r->m, op))
      return false;
   if (!r->hand_over && r->current != op->ctx) {
      wink_make_current(r->contexts[op->ctx].ctx, r->surface, r->surface);
      r->current = op->ctx;
   }
   const bool ran = r->current == op->ctx ? model_step_here(r, op) : r->hand_over(r, op);
   if (ran && (op->kind == MODEL_MAP || op->kind == MODEL_UNMAP || op->kind == MODEL_BUFFER_DATA ||
               op->kind == MODEL_INVALIDATE))
      r->m.changed_by = op->ctx + 1;
   /* On one thread a call has run when it returns. */
   if (ran && r->hand_over && op->kind < MODEL_SERVER_BARRIER)
      r->m.queued |= 1u << op->ctx;
   if (ran && (op->waits || op->kind == MODEL_FINISH || op->kind == MODEL_FENCE))
      r->m.queued &= ~(1u << op->ctx);
   if (op->kind != MODEL_FENCE_ELSEWHERE)
      return ran;
   const struct model_op wait = {.kind = MODEL_FENCE_WAIT, .ctx = !op->ctx};
   return model_step(r, &wait);
}

static GLbitfield
model_random_flags(uint32_t *state)
{
   static const GLbitfield all[] = {
      GL_MAP_READ_BIT, GL_MAP_WRITE_BIT, GL_MAP_PERSISTENT_BIT, GL_MAP_COHERENT_BIT,
      GL_MAP_FLUSH_EXPLICIT_BIT, GL_MAP_UNSYNCHRONIZED_BIT, GL_MAP_INVALIDATE_RANGE_BIT,
      GL_MAP_INVALIDATE_BUFFER_BIT,
   };
   const GLbitfield no_read = GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                              GL_MAP_INVALIDATE_BUFFER_BIT;
   for (;;) {
      GLbitfield flags = 0;
      for (unsigned i = 0; i < MODEL_COUNT(all); ++i) {
         /* The last three would leave little of a sequence defined. */
         const unsigned one_in = (all[i] & no_read) ? 6 : all[i] == GL_MAP_PERSISTENT_BIT ? 0 : 2;
         if (one_in ? !model_below(state, one_in) : model_below(state, 5))
            flags |= all[i];
      }
      if (!(flags & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT)) ||
          ((flags & GL_MAP_READ_BIT) && (flags & no_read)) ||
          ((flags & GL_MAP_COHERENT_BIT) && !(flags & GL_MAP_PERSISTENT_BIT)) ||
          ((flags & GL_MAP_FLUSH_EXPLICIT_BIT) && !(flags & GL_MAP_WRITE_BIT)))
         continue;
      return flags;
   }
}

static struct model_op
model_random_op(uint32_t *state, const struct model_op *last, const uint8_t weights[MODEL_KINDS])
{
   struct model_op op = {0};
   unsigned total = 0;
   for (unsigned i = 0; i < MODEL_KINDS; ++i)
      total += weights[i];
   unsigned pick = model_below(state, total);
   while (pick >= weights[op.kind])
      pick -= weights[op.kind++];
   op.ctx = model_below(state, 4) ? last->ctx : !last->ctx;
   /* With a thread each, the other context sees the buffer unmapped only once
    * this one has finished. */
   if (last->kind == MODEL_UNMAP && model_below(state, 2)) {
      op.kind = MODEL_FINISH;
      op.ctx = last->ctx;
   }
   op.waits = model_below(state, 2);
   op.value = model_values[model_below(state, MODEL_COUNT(model_values))];
   op.picks = 1 + model_below(state, MODEL_PICKS);
   const unsigned first = model_below(state, MODEL_COUNT(model_places));
   for (unsigned i = 0; i < op.picks; ++i) /* different words, or an add would race */
      op.pick[i] = (first + i) % MODEL_COUNT(model_places);
   unsigned from = model_places[first] * 4;
   unsigned length = 4 * (1 + model_below(state, 4));
   if (!model_below(state, 5)) { /* not whole words */
      from += model_below(state, 4);
      length -= model_below(state, 4);
   }
   /* A mapping of a few words leaves the rest to the other context. */
   const bool maps_most = op.kind == MODEL_MAP && model_below(state, 5);
   const bool whole = maps_most ? model_below(state, 3) : !model_below(state, 12);
   if (whole) {
      from = 0;
      length = MODEL_BYTES;
   } else if (maps_most) {
      from = model_least(from, 16);
      length = MODEL_BYTES - from - model_below(state, 32);
   }
   op.offset = from;
   op.length = model_least(length, MODEL_BYTES - from);
   op.to = op.offset;
   if (model_below(state, 2)) /* as far into its word, or not */
      op.to = model_places[model_below(state, MODEL_COUNT(model_places))] * 4 +
              (model_below(state, 4) ? op.offset & 3 : model_below(state, 4));
   op.to = model_least(op.to, MODEL_BYTES - op.length);
   op.flags = op.kind == MODEL_MAP ? model_random_flags(state) : 0;
   return op;
}

static void
model_start(struct model_run *r, uint32_t seed)
{
   struct model *m = &r->m;
   memset(m, 0, sizeof(*m));
   static const uint8_t zeros[MODEL_LARGE_BYTES];
   m->immutable = seed % 4;
   m->large = seed / 4 % 2;
   memset(m->buffer.defined, 1, MODEL_BYTES);
   memset(m->other.defined, 1, MODEL_BYTES);
   const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT |
                            GL_MAP_COHERENT_BIT | GL_DYNAMIC_STORAGE_BIT;
   GLuint *const names[] = {&m->buffer.name, &m->other.name};
   for (unsigned i = 0; i < 2; ++i) {
      p_glGenBuffers(1, names[i]);
      p_glBindBuffer(GL_COPY_READ_BUFFER, *names[i]);
      if (m->immutable)
         p_glBufferStorage(GL_COPY_READ_BUFFER, model_size(m), zeros, flags);
      else
         p_glBufferData(GL_COPY_READ_BUFFER, model_size(m), zeros, GL_DYNAMIC_DRAW);
   }
   p_glFinish();
}

/* Both contexts have finished and nothing was written since: a frame that has
 * nothing to do with the mapping must not read it back. */
static void
model_idle(struct model_run *r)
{
   const uint64_t before = gex_wgpu_readbacks;
   for (unsigned i = 0; i < 2; ++i)
      for (unsigned kind = MODEL_FLUSH; kind <= MODEL_FRAME; ++kind) {
         const struct model_op op = {.kind = kind, .ctx = i};
         model_step(r, &op);
      }
   if (gex_wgpu_readbacks != before && !r->m.failure[0])
      snprintf(r->m.failure, sizeof(r->m.failure), "idle frames read a buffer back %u times",
               (unsigned)(gex_wgpu_readbacks - before));
}

/* Both contexts finish, and what is left has to be what the model holds. */
static void
model_end(struct model_run *r)
{
   struct model *m = &r->m;
   for (unsigned i = 0; i < 2; ++i) {
      const struct model_op barrier = {.kind = MODEL_BARRIER, .ctx = !i};
      const struct model_op finish = {.kind = MODEL_FINISH, .ctx = barrier.ctx};
      model_step(r, &barrier);
      model_step(r, &finish);
   }
   model_idle(r);
   const struct model_op read = {.kind = MODEL_CPU_READ, .offset = m->map_offset,
                                 .length = m->map_length};
   const struct model_op unmap = {.kind = MODEL_UNMAP};
   model_step(r, &read);
   model_step(r, &unmap);
   model_get(m, &m->buffer, 0, 0, MODEL_BYTES);
   model_get(m, &m->other, 0, 0, MODEL_BYTES);
   /* Both have to be done with the names. */
   const struct model_op finish = {.kind = MODEL_FINISH, .ctx = 1};
   model_step(r, &finish);
   const struct model_op last = {.kind = MODEL_FINISH};
   model_step(r, &last);
   p_glDeleteBuffers(1, &m->buffer.name);
   p_glDeleteBuffers(1, &m->other.name);
   const GLenum error = p_glGetError();
   if (error && !m->failure[0])
      snprintf(m->failure, sizeof(m->failure), "GL error 0x%x", error);
}

/* Runs `ops` again, keeping in `ran` those that ran up to the failure. */
static bool
model_replay(struct model_run *r, uint32_t seed, const struct model_op *ops, unsigned count,
             struct model_op *ran, unsigned *ran_count)
{
   unsigned n = 0;
   model_start(r, seed);
   for (unsigned i = 0; i < count && !r->m.failure[0]; ++i) {
      const struct model_op op = ops[i];
      if (model_step(r, &op))
         ran[n++] = op;
   }
   model_end(r);
   *ran_count = n;
   return r->m.failure[0];
}

static void
model_describe(const struct model_op *op)
{
   char words[64] = "";
   for (unsigned k = 0; k < op->picks; ++k)
      snprintf(words + strlen(words), sizeof(words) - strlen(words), " %u",
               model_places[op->pick[k]]);
   const bool shader = op->kind >= MODEL_ADD && op->kind <= MODEL_UNIFORM_LOAD;
   note("  %c: %s, bytes %u+%u, to %u, value %u, words%s, flags 0x%x%s", "AB"[op->ctx],
        model_names[op->kind], op->offset, op->length, op->to, op->value,
        shader ? words : " -", op->flags, op->waits ? ", waits" : "");
}

static void
model_report(struct model_run *r, uint32_t seed, struct model_op *ops, unsigned count)
{
   struct model_op tried[MODEL_OPS], ran[MODEL_OPS];
   char failure[sizeof(r->m.failure)];
   memcpy(failure, r->m.failure, sizeof(failure));
   unsigned kept;
   for (unsigned size = (count + 1) / 2; size;) {
      bool shorter = false;
      for (unsigned at = 0; at < count;) {
         const unsigned cut = model_least(size, count - at);
         memcpy(tried, ops, at * sizeof(ops[0]));
         memcpy(tried + at, ops + at + cut, (count - at - cut) * sizeof(ops[0]));
         if (!model_replay(r, seed, tried, count - cut, ran, &kept)) {
            at += cut;
            continue;
         }
         memcpy(failure, r->m.failure, sizeof(failure));
         memcpy(ops, ran, kept * sizeof(ops[0]));
         count = kept;
         shorter = true;
      }
      if (!shorter)
         size /= 2;
   }
   CHECK(false, "map model: seed %u (%s, %s): %s", seed,
         seed % 4 ? "glBufferStorage" : "glBufferData", seed / 4 % 2 ? "80 KiB" : "8 KiB",
         failure);
   for (unsigned i = 0; i < count; ++i)
      model_describe(&ops[i]);
}

/* A draws from the buffer and then writes it, in a batch it keeps open. What B
 * does next makes the driver send bytes of its copy of the buffer, or replace
 * that with what the GPU has. A's draw still has to come before its write, and
 * A, and B once A has finished, have to see the write. */
enum { MODEL_LAST_WORD = (MODEL_WORDS - 1) * 4, MODEL_HELD_OPS = 8, MODEL_AFTER_OPS = 5 };
/* A finishes while B has all of the buffer mapped, and B then writes a word. */
#define MODEL_FINISH_IN_MAP(access, at, word)                                             \
   {.kind = MODEL_MAP, .ctx = 1, .length = MODEL_BYTES, .flags = access},                 \
   {.kind = MODEL_FINISH},                                                                \
   {.kind = MODEL_CPU_WRITE, .ctx = 1, .offset = at, .length = 4, .value = word},         \
   {.kind = MODEL_UNMAP, .ctx = 1},                                                       \
   {.kind = MODEL_FINISH, .ctx = 1}

#define MODEL_HELD_DRAW {.kind = MODEL_DRAW_VERTICES, .length = 16, .waits = true}
#define MODEL_HELD_WRITE_AT(at)                                                           \
   {.kind = MODEL_SUBDATA, .offset = at, .length = 4, .value = 34, .waits = true}
#define MODEL_HELD_WRITE MODEL_HELD_WRITE_AT(4)
#define MODEL_HELD_SHADER                                                                 \
   {.kind = MODEL_ADD, .picks = 1, .pick = {4}, .value = 1, .waits = true},               \
   {.kind = MODEL_SERVER_BARRIER, .waits = true}

static const struct {
   const char *name;
   struct model_op ops[MODEL_HELD_OPS];
   unsigned count;
} model_held[] = {
   {"A writes it", {MODEL_HELD_DRAW, MODEL_HELD_WRITE}, 2},
   /* The driver does not have what the shader wrote. */
   {"A's shader and then A write it",
    {MODEL_HELD_SHADER, MODEL_HELD_DRAW, MODEL_HELD_WRITE}, 4},
   /* Nor what the draw stored in the other buffer, which A copies here. */
   {"A writes it and then copies into it", {
      MODEL_HELD_DRAW, MODEL_HELD_WRITE,
      {.kind = MODEL_COPY_IN, .offset = 4096, .length = 4, .to = 4096, .waits = true}}, 3},
   /* B's map reads the buffer back between A's two writes. */
   {"A writes it, B maps a word and A writes it again", {
      MODEL_HELD_SHADER, MODEL_HELD_DRAW, MODEL_HELD_WRITE,
      {.kind = MODEL_MAP, .ctx = 1, .offset = MODEL_LAST_WORD, .length = 4,
       .flags = GL_MAP_WRITE_BIT},
      {.kind = MODEL_UNMAP, .ctx = 1},
      {.kind = MODEL_FINISH, .ctx = 1},
      MODEL_HELD_WRITE_AT(8)}, 8},
};

static const struct {
   const char *name;
   struct model_op ops[MODEL_AFTER_OPS];
   unsigned count;
} model_meanwhile[] = {
   {"maps a word", {
      {.kind = MODEL_MAP, .ctx = 1, .offset = MODEL_LAST_WORD, .length = 4,
       .flags = GL_MAP_WRITE_BIT},
      {.kind = MODEL_UNMAP, .ctx = 1},
      {.kind = MODEL_FINISH, .ctx = 1}}, 3},
   {"writes part of a word", {
      {.kind = MODEL_SUBDATA, .ctx = 1, .offset = MODEL_LAST_WORD + 1, .length = 2, .value = 17},
      {.kind = MODEL_FLUSH, .ctx = 1},
      {.kind = MODEL_FINISH, .ctx = 1}}, 3},
   /* Wink maps all of the buffer for both of these. */
   {"reads pixels", {
      {.kind = MODEL_READ_PIXELS, .ctx = 1, .offset = MODEL_LAST_WORD, .length = 4, .value = 17},
      {.kind = MODEL_FLUSH, .ctx = 1},
      {.kind = MODEL_FINISH, .ctx = 1}}, 3},
   {"maps all of it", {
      {.kind = MODEL_MAP, .ctx = 1, .length = MODEL_BYTES,
       .flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_UNSYNCHRONIZED_BIT},
      {.kind = MODEL_UNMAP, .ctx = 1},
      {.kind = MODEL_FINISH, .ctx = 1}}, 3},
   {"restores the original zero after A finishes",
    {MODEL_FINISH_IN_MAP(GL_MAP_WRITE_BIT, 4, 0)}, 5},
   {"restores the original zero through a read/write map after A finishes",
    {MODEL_FINISH_IN_MAP(GL_MAP_WRITE_BIT | GL_MAP_READ_BIT, 4, 0)}, 5},
   {"has all of it mapped as A finishes", {MODEL_FINISH_IN_MAP(GL_MAP_WRITE_BIT, 12, 18)}, 5},
   {"has all of it mapped to read as well as A finishes",
    {MODEL_FINISH_IN_MAP(GL_MAP_WRITE_BIT | GL_MAP_READ_BIT, 12, 18)}, 5},
};

static const struct {
   const char *name;
   struct model_op ops[MODEL_AFTER_OPS];
   unsigned count;
} model_then[] = {
   {"A maps it", {
      {.kind = MODEL_MAP, .length = MODEL_BYTES, .flags = GL_MAP_WRITE_BIT},
      {.kind = MODEL_CPU_WRITE, .offset = 8, .length = 4, .value = 17},
      {.kind = MODEL_UNMAP}}, 3},
   {"A reads it as indices", {
      {.kind = MODEL_FEED_INDICES, .offset = 4, .length = 4, .to = 64}}, 1},
   {"A copies it", {
      {.kind = MODEL_COPY_OUT, .offset = 4, .length = 4, .to = 64}}, 1},
   {"A finishes and B maps it", {
      {.kind = MODEL_FINISH},
      {.kind = MODEL_MAP, .ctx = 1, .length = MODEL_BYTES, .flags = GL_MAP_WRITE_BIT},
      {.kind = MODEL_CPU_WRITE, .ctx = 1, .offset = 8, .length = 4, .value = 17},
      {.kind = MODEL_UNMAP, .ctx = 1},
      {.kind = MODEL_GET, .ctx = 1, .length = 64}}, 5},
};

static void
model_run_all(struct model_run *r, const struct model_op *ops, unsigned count)
{
   for (unsigned i = 0; i < count; ++i)
      if (!model_step(r, &ops[i]) && !r->m.failure[0])
         snprintf(r->m.failure, sizeof(r->m.failure), "the model refused: %s",
                  model_names[ops[i].kind]);
}

static void
model_held_writes(struct model_run *r)
{
   const unsigned count = MODEL_COUNT(model_held) * MODEL_COUNT(model_meanwhile) * MODEL_COUNT(model_then);
   for (unsigned i = 0; i < count; ++i) {
      const unsigned held = i % MODEL_COUNT(model_held), rest = i / MODEL_COUNT(model_held);
      const unsigned way = rest % MODEL_COUNT(model_meanwhile), then = rest / MODEL_COUNT(model_meanwhile);
      model_start(r, 1);
      model_run_all(r, model_held[held].ops, model_held[held].count);
      model_run_all(r, model_meanwhile[way].ops, model_meanwhile[way].count);
      model_run_all(r, model_then[then].ops, model_then[then].count);
      model_end(r);
      CHECK(!r->m.failure[0], "%s in an open batch, B %s, then %s: %s",
            model_held[held].name, model_meanwhile[way].name, model_then[then].name, r->m.failure);
   }
}

/* One context draws from a buffer. The other one uses it too and submits, and
 * the first then writes what its own draw, still not submitted, reads. */
enum { MODEL_BOTH_OPS = 5 };
static const struct {
   bool immutable, large;
   struct model_op ops[MODEL_BOTH_OPS];
   unsigned count;
} model_both_use[] = {
   {true, true, {
      {.kind = MODEL_COPY_OUT, .ctx = 1, .length = 4},
      {.kind = MODEL_FRAME, .ctx = 1, .waits = true},
      {.kind = MODEL_DRAW_INDICES, .offset = 12, .length = 4, .to = 12, .waits = true},
      {.kind = MODEL_CLEAR_BYTES, .ctx = 1, .offset = 8189, .length = 3, .value = 17,
       .waits = true},
      {.kind = MODEL_SUBDATA, .offset = 12, .length = 8, .value = 17}}, 5},
   {false, false, {
      {.kind = MODEL_DRAW_STORE, .ctx = 1, .value = 34, .picks = 3, .pick = {6, 7, 8}},
      {.kind = MODEL_FRAME, .ctx = 1, .waits = true},
      {.kind = MODEL_DRAW_VERTICES, .offset = 8188, .length = 4, .to = 4, .waits = true},
      {.kind = MODEL_ADD, .ctx = 1, .value = 1, .picks = 1, .pick = {3}, .waits = true},
      {.kind = MODEL_SUBDATA, .offset = 8188, .length = 4, .value = 1}}, 5},
   {false, false, {
      {.kind = MODEL_DRAW_VERTICES, .offset = 4096, .length = 16, .to = 4096, .waits = true},
      {.kind = MODEL_DRAW_VERTICES, .ctx = 1, .offset = 4092, .length = 16, .to = 8176,
       .waits = true},
      {.kind = MODEL_FENCE, .waits = true},
      {.kind = MODEL_SUBDATA, .ctx = 1, .offset = 4096, .length = 16, .value = 1,
       .waits = true}}, 4},
   {true, true, {
      {.kind = MODEL_DRAW_INDICES, .offset = 8188, .length = 4, .to = 20, .waits = true},
      {.kind = MODEL_DRAW_STORE, .ctx = 1, .value = 2, .picks = 3, .pick = {2, 3, 4},
       .waits = true},
      {.kind = MODEL_SUBDATA, .offset = 8188, .length = 4, .value = 34}}, 3},
};

static void
model_both_write(struct model_run *r)
{
   for (unsigned i = 0; i < MODEL_COUNT(model_both_use); ++i) {
      model_start(r, model_both_use[i].immutable | model_both_use[i].large << 2);
      model_run_all(r, model_both_use[i].ops, model_both_use[i].count);
      model_end(r);
      CHECK(!r->m.failure[0], "both contexts use a buffer, sequence %u: %s", i, r->m.failure);
   }
}

static bool
model_seed(struct model_run *r, uint32_t seed, unsigned *ran)
{
   struct model_op ops[MODEL_OPS];
   uint32_t state = seed * 2654435761u | 1u;
   struct model_op last = {0};
   unsigned count = 0;
   for (unsigned i = 0; i < 8; ++i)
      model_random(&state);
   model_start(r, seed);
   for (unsigned tries = 0; count < MODEL_OPS && tries < MODEL_OPS * 8 && !r->m.failure[0];
        ++tries) {
      const struct model_op op =
         model_random_op(&state, &last, seed / 8 % 2 ? model_held_weights : model_weights);
      if (!model_step(r, &op))
         continue;
      ops[count++] = last = op;
   }
   model_end(r);
   *ran += count;
   if (!r->m.failure[0])
      return true;
   model_report(r, seed, ops, count);
   return false;
}

/* A vertex shader that fetches a word, and what takes it from there. */
static GLuint
model_fetch_program(bool index, bool captures)
{
   const char *attribute = "#version 430 core\n"
      "layout(location=0) in uint word; flat out uint fetched;\n"
      "void main() { fetched = word; gl_Position = vec4(0,0,0,1); }\n";
   const char *number = "#version 430 core\n"
      "flat out uint fetched;\n"
      "void main() { fetched = uint(gl_VertexID); gl_Position = vec4(0,0,0,1); }\n";
   const char *store = "#version 430 core\n"
      "layout(std430, binding=1) writeonly buffer Into { uint copied[]; };\n"
      "flat in uint fetched; uniform uvec4 at; out vec4 color;\n"
      "void main() { copied[at.x] = fetched; color = vec4(0); }\n";
   const char *vertex = index ? number : attribute;
   if (!captures)
      return link_program(vertex, store, "map model: fetch");
   const char *varying = "fetched";
   const GLuint shader = compile(GL_VERTEX_SHADER, vertex), program = p_glCreateProgram();
   p_glAttachShader(program, shader);
   p_glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
   p_glLinkProgram(program);
   p_glDeleteShader(shader);
   return program;
}

static struct model_context
model_context(wink_context *ctx)
{
   const char *compute = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) buffer Data { uint data[]; };\n"
      "uniform uvec4 at, how;\n"
      "void main() { for (uint i=0u; i<how.x; ++i)\n"
      "data[at[i]] = how.z != 0u ? data[at[i]] + how.y : how.y; }\n";
   const char *load = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std430, binding=0) readonly buffer Data { uint data[]; };\n"
      "layout(std430, binding=1) writeonly buffer Into { uint copied[]; };\n"
      "uniform uvec4 at, how;\n"
      "void main() { for (uint i=0u; i<how.x; ++i) copied[at[i]] = data[at[i]]; }\n";
   const char *load_uniform = "#version 430 core\n"
      "layout(local_size_x=1) in;\n"
      "layout(std140, binding=0) uniform Data { uvec4 data[512]; };\n"
      "layout(std430, binding=1) writeonly buffer Into { uint copied[]; };\n"
      "uniform uvec4 at, how;\n"
      "void main() { for (uint i=0u; i<how.x; ++i)\n"
      "copied[at[i]] = data[at[i] / 4u][at[i] % 4u]; }\n";
   const char *vs = "#version 150 core\n"
      "void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.0-1.0,0,1); }\n";
   const char *store = "#version 430 core\n"
      "layout(std430, binding=0) buffer Data { uint data[]; };\n"
      "uniform uvec4 at, how; out vec4 color;\n"
      "void main() { color=vec4(0); for (uint i=0u; i<how.x; ++i) data[at[i]] = how.y; }\n";
   struct model_context c = {.ctx = ctx};
   const char *const sources[] = {compute, load, load_uniform};
   GLuint *const programs[] = {&c.add, &c.load, &c.load_uniform};
   for (unsigned i = 0; i < MODEL_COUNT(sources); ++i) {
      const GLuint shader = compile(GL_COMPUTE_SHADER, sources[i]);
      *programs[i] = p_glCreateProgram();
      p_glAttachShader(*programs[i], shader);
      p_glLinkProgram(*programs[i]);
      p_glDeleteShader(shader);
   }
   c.draw = link_program(vs, store, "map model: draw");
   for (unsigned index = 0; index < 2; ++index) {
      c.feed[index] = model_fetch_program(index, true);
      c.feed_draw[index] = model_fetch_program(index, false);
   }
   p_glGenVertexArrays(1, &c.vao);
   p_glGenTextures(1, &c.pixels);
   p_glBindTexture(GL_TEXTURE_2D, c.pixels);
   p_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8UI, 4, 1);
   p_glBindTexture(GL_TEXTURE_2D, 0);
   p_glGenFramebuffers(1, &c.framebuffer);
   p_glBindFramebuffer(GL_FRAMEBUFFER, c.framebuffer);
   p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.pixels, 0);
   p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
   return c;
}

static void
model_context_end(struct model_context *c)
{
   p_glDeleteProgram(c->add);
   p_glDeleteProgram(c->load);
   p_glDeleteProgram(c->load_uniform);
   p_glDeleteProgram(c->draw);
   for (unsigned index = 0; index < 2; ++index) {
      p_glDeleteProgram(c->feed[index]);
      p_glDeleteProgram(c->feed_draw[index]);
   }
   p_glDeleteFramebuffers(1, &c->framebuffer);
   p_glDeleteTextures(1, &c->pixels);
   p_glDeleteVertexArrays(1, &c->vao);
}

/* Three reports are enough to look at. */
static void
model_seeds(struct model_run *r)
{
   unsigned ran = 0, failed = 0;
   for (unsigned i = 0; i < MAP_MODEL_SEEDS && failed < 3; ++i)
      failed += !model_seed(r, MAP_MODEL_FIRST_SEED + i, &ran);
   note("map model: %u operations, %u failing seeds", ran, failed);
   CHECK(!wink_device_lost(), "map model: device lost");
}
