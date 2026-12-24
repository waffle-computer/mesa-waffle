/* SPDX-License-Identifier: MIT
 *
 * Storage draws with forced early depth tests, in two passes.
 *
 * On Apple GPUs a fragment function that writes memory is tested late, and
 * the test compares the position.z of the shader. That value can differ by
 * one float32 step from the depth the same triangle left when a plain draw
 * was tested by the hardware. A draw with GL_EQUAL over its own prepass then
 * loses pixels.
 *
 * Such a draw is split. The visibility pass draws the same geometry without
 * side effects, so the hardware tests it as it tested the prepass, and leaves
 * a key of the triangles that passed. The shading pass runs the application's
 * shader for those triangles only, with the depth test off:
 *
 *   red    MAX of the triangle's number, counted from 1
 *   green  MAX of 2^24 minus that number, so the lowest one
 *   alpha  how many fragments passed, and in the fraction the sum of their
 *          numbers
 *
 * The number goes on from one instance to the next. @builtin(primitive_index)
 * starts again with each, so the vertex shader of an instanced draw passes on
 * how many triangles came before (gex_wgpu_emit_split_before).
 *
 * Up to three passing fragments are known exactly, the third one from the
 * sum. With four or more, and with three where a number is too large for the
 * sum, a fragment between the lowest and the highest falls back to the
 * emulated test (gex_wgpu_lower_early_fragment_tests).
 *
 * Only where a check on the device finds the defect and finds that the split
 * repairs it. Any other device pays for the check and nothing else.
 *
 * Private to gex_wgpu_screen.c, which includes it. */

static struct gex_wgpu_resource *gex_resource(struct pipe_resource *resource);
static bool gex_wgpu_pipeline_writes_stencil(const struct gex_wgpu_context *ctx);
static bool gex_wgpu_driver_owned_block(const nir_variable *var);
static bool gex_wgpu_has_storage_side_effects(nir_shader *nir);
static bool gex_wgpu_free_varying_locations(const struct gex_wgpu_context *ctx,
                                            unsigned want, unsigned *out);
static WGPUPipelineLayout
gex_wgpu_cached_pipeline_layout(struct gex_wgpu_screen *screen,
                                const char *label,
                                WGPUBindGroupLayout *layouts, unsigned count);
static WGPURenderPipeline
gex_wgpu_cached_pipeline(struct gex_wgpu_screen *screen,
                         const WGPURenderPipelineDescriptor *desc,
                         bool *cached);

#define GEX_SPLIT_TOP (1u << 24)
#define GEX_SPLIT_MAX_TRIANGLES (GEX_SPLIT_TOP - 1)
#define GEX_SPLIT_KEY_FORMAT WGPUTextureFormat_RGBA32Float
/* A number is added to the fraction in units of 2^-22, which a float32 below 4
 * has exactly. Three numbers up to 2^20 stay below 1 there. */
#define GEX_SPLIT_SUM_UNITS (1u << 22)
#define GEX_SPLIT_SUM_TOP (1u << 20)

/* ---- Objects a draw can do without ----
 *
 * They fail in an error scope of their own: neither the device's error
 * callback nor glGetError hears of it. WebGPU returns a handle whatever
 * happened, so only the scope's answer says that an object is good. */

static const WGPUErrorFilter gex_wgpu_scope_filters[GEX_SCOPE_FILTERS] = {
   WGPUErrorFilter_Validation,
   WGPUErrorFilter_Internal,
   WGPUErrorFilter_OutOfMemory,
};

#ifdef __wasi__
extern void *wink_waffle_webgpu_instance(void);
#define GEX_SCOPE_CALLBACK_MODE WGPUCallbackMode_WaitAnyOnly

static void
gex_wgpu_wait_for(WGPUFuture future, const bool *done, uint64_t timeout_ns)
{
   WGPUInstance instance = (WGPUInstance)wink_waffle_webgpu_instance();
   if (p_atomic_read(done) || !instance || !future.id)
      return;
   WGPUFutureWaitInfo info = WGPU_FUTURE_WAIT_INFO_INIT;
   info.future = future;
   wgpuInstanceWaitAny(instance, 1, &info, timeout_ns);
}
#else
#define GEX_SCOPE_CALLBACK_MODE WGPUCallbackMode_AllowSpontaneous
#endif

/* Whether an answer is there. Asks for it and does not wait. */
static bool
gex_wgpu_poll(WGPUFuture future, const bool *done)
{
#ifdef __wasi__
   gex_wgpu_wait_for(future, done, 0);
#else
   (void)future;
#endif
   return p_atomic_read(done);
}

static bool
gex_wgpu_await(WGPUFuture future, const bool *done)
{
#ifdef __wasi__
   gex_wgpu_wait_for(future, done, UINT64_MAX);
#else
   (void)future;
   while (!p_atomic_read(done))
      gex_wgpu_jspi_wait();
#endif
   return p_atomic_read(done);
}

static void
gex_wgpu_scope_popped(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                      WGPUStringView message, void *userdata1, void *userdata2)
{
   (void)userdata2;
   struct gex_wgpu_scope_answer *answer = userdata1;
   const bool answered = status == WGPUPopErrorScopeStatus_Success;
   answer->clean = answered && type == WGPUErrorType_NoError;
   if (answered && !answer->clean && message.data)
      log_wrn("early_fragment_tests with storage writes: WebGPU refused an "
              "object of the depth split: %.*s\n",
              (int)MIN2(message.length, (size_t)400), message.data);
   p_atomic_set(&answer->done, true);
#ifndef __wasi__
   gex_wgpu_jspi_signal();
#endif
}

/* Called where an object is made. Opens the scope at the first one. Without
 * memory for the answers it stays unasked, and settles as not clean. */
static void
gex_wgpu_scope_open(struct gex_wgpu_screen *screen)
{
   struct gex_wgpu_scope *scope = screen->scope;
   if (scope->open)
      return;
   scope->open = true;
   scope->answers = CALLOC(GEX_SCOPE_FILTERS, sizeof(*scope->answers));
   for (unsigned i = 0; scope->answers && i < GEX_SCOPE_FILTERS; ++i)
      wgpuDevicePushErrorScope(screen->device, gex_wgpu_scope_filters[i]);
}

#define GEX_SCOPED(screen)                                                    \
   do {                                                                       \
      if (unlikely((screen)->scope))                                          \
         gex_wgpu_scope_open(screen);                                         \
   } while (0)

/* What is made from here to gex_wgpu_scope_leave, under the device's guard,
 * so no other context makes anything meanwhile. */
static void
gex_wgpu_scope_enter(struct gex_wgpu_screen *screen,
                     struct gex_wgpu_scope *scope)
{
   memset(scope, 0, sizeof(*scope));
   screen->scope = scope;
}

/* Ends the scope and asks for its answer, without waiting for it. */
static void
gex_wgpu_scope_leave(struct gex_wgpu_screen *screen)
{
   struct gex_wgpu_scope *scope = screen->scope;
   screen->scope = NULL;
   for (unsigned i = 0; scope->answers && i < GEX_SCOPE_FILTERS; ++i) {
      WGPUPopErrorScopeCallbackInfo info =
         WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
      info.mode = GEX_SCOPE_CALLBACK_MODE;
      info.callback = gex_wgpu_scope_popped;
      info.userdata1 = &scope->answers[i];
      scope->futures[i] = wgpuDevicePopErrorScope(screen->device, info);
   }
}

/* Whether everything made in the scope is good. Nothing to wait for when it
 * all came from the caches. */
static bool
gex_wgpu_scope_settle(struct gex_wgpu_scope *scope)
{
   if (!scope->open)
      return true;
   bool clean = scope->answers != NULL;
   bool done = clean;
   for (unsigned i = 0; scope->answers && i < GEX_SCOPE_FILTERS; ++i) {
      done &= gex_wgpu_await(scope->futures[i], &scope->answers[i].done);
      clean &= done && scope->answers[i].clean;
   }
   /* An answer that never came may still be written: its device is lost. */
   if (done)
      FREE(scope->answers);
   scope->answers = NULL;
   scope->open = false;
   return clean;
}

/* ---- Depth history ----
 *
 * Whether every value of a layer of a depth texture came from a full clear or
 * from draws that the hardware tested. A draw whose fragment shader stores
 * leaves its own position.z behind, and a plain draw of the same triangles does
 * not equal that.
 *
 * The generation says which context the history belongs to, and the bits of
 * depth_clean_layers which layers are clean. A layer starts unknown, and a later
 * plain draw does not repair it. Where another context draws, the whole texture
 * is unknown. */

/* The bit of a layer. None in a texture with more levels, or past the last bit. */
static uint64_t
gex_wgpu_depth_layer_bit(const struct pipe_resource *depth, unsigned layer)
{
   return depth->last_level == 0 && layer < 64 ? BITFIELD64_BIT(layer) : 0;
}

static uint64_t
gex_wgpu_depth_generation(struct gex_wgpu_context *ctx)
{
   static uint64_t last;
   if (!ctx->depth_generation)
      ctx->depth_generation = p_atomic_inc_return(&last);
   return ctx->depth_generation;
}

/* Of the layer that is attached. */
static bool
gex_wgpu_depth_is_clean(struct gex_wgpu_context *ctx)
{
   const struct gex_wgpu_resource *depth = gex_resource(ctx->depth);
   return depth->depth_generation == gex_wgpu_depth_generation(ctx) &&
          (depth->depth_clean_layers &
           gex_wgpu_depth_layer_bit(ctx->depth, ctx->depth_layer));
}

static void
gex_wgpu_depth_unknown(struct pipe_resource *depth)
{
   gex_resource(depth)->depth_generation = 0;
}

/* A clear of all the depth of a layer, once it is recorded. */
static void
gex_wgpu_depth_cleared(struct gex_wgpu_context *ctx,
                       struct pipe_resource *resource, unsigned layer)
{
   struct gex_wgpu_resource *depth = gex_resource(resource);
   const uint64_t generation = gex_wgpu_depth_generation(ctx);
   if (depth->depth_generation != generation)
      depth->depth_clean_layers = 0;
   depth->depth_generation = generation;
   depth->depth_clean_layers |= gex_wgpu_depth_layer_bit(resource, layer);
}

static bool
gex_wgpu_draw_keeps_depth_clean(const struct gex_wgpu_context *ctx,
                                const WGPURenderPipelineDescriptor *pipeline)
{
   const struct gex_wgpu_fs_effects *e = ctx->fs ? &ctx->fs->effects : NULL;
   if (e && (e->stores || e->frag_depth || e->sample_shading))
      return false;
   if (ctx->rasterizer && ctx->rasterizer->depth_bias_enabled)
      return false;
   return !pipeline->primitive.unclippedDepth;
}

/* A draw that was really recorded, whatever began its pass. */
static void
gex_wgpu_depth_drawn(struct gex_wgpu_context *ctx,
                     const WGPURenderPipelineDescriptor *pipeline)
{
   if (!ctx->depth || !pipeline->depthStencil ||
       pipeline->depthStencil->depthWriteEnabled != WGPUOptionalBool_True)
      return;
   struct gex_wgpu_resource *depth = gex_resource(ctx->depth);
   if (depth->depth_generation != gex_wgpu_depth_generation(ctx))
      gex_wgpu_depth_unknown(ctx->depth);
   else if (!gex_wgpu_draw_keeps_depth_clean(ctx, pipeline))
      depth->depth_clean_layers &=
         ~gex_wgpu_depth_layer_bit(ctx->depth, ctx->depth_layer);
}

/* ---- What a fragment shader does ---- */

/* The slot of a storage block of the application's, or -1: the driver's own
 * blocks and uniform blocks spilled to storage are read-only. */
static int
gex_wgpu_effects_ssbo_slot(const nir_intrinsic_instr *intr)
{
   nir_deref_instr *deref = nir_src_as_deref(intr->src[0]);
   const nir_variable *var = deref ? nir_deref_instr_get_variable(deref) : NULL;
   if (!var || var->data.mode != nir_var_mem_ssbo ||
       var->data.binding < GEX_WGPU_SSBO_FIRST_BINDING ||
       gex_wgpu_driver_owned_block(var))
      return -1;
   return (int)var->data.driver_location;
}

static void
gex_wgpu_effects_ssbo(const nir_intrinsic_instr *intr, uint32_t *slots)
{
   const int slot = gex_wgpu_effects_ssbo_slot(intr);
   if (slot >= 0)
      *slots |= BITFIELD_BIT(slot);
}

static void
gex_wgpu_effects_image(struct gex_wgpu_fs_effects *e,
                       const nir_intrinsic_instr *intr, uint32_t *units)
{
   nir_deref_instr *deref = nir_src_as_deref(intr->src[0]);
   const nir_variable *var = deref ? nir_deref_instr_get_variable(deref) : NULL;
   if (!var || var->data.driver_location >= GEX_WGPU_MAX_SHADER_IMAGES) {
      e->unknown = true;
      return;
   }
   /* An array of images takes one unit each. Which one is chosen at run time,
    * so all of them count. */
   const unsigned count = MAX2(1u, glsl_get_aoa_size(var->type));
   *units |= BITFIELD_RANGE(var->data.driver_location, count);
}

static bool
gex_wgpu_atomic_commutes(nir_atomic_op op)
{
   switch (op) {
   case nir_atomic_op_iadd:
   case nir_atomic_op_imin:
   case nir_atomic_op_umin:
   case nir_atomic_op_imax:
   case nir_atomic_op_umax:
   case nir_atomic_op_iand:
   case nir_atomic_op_ior:
   case nir_atomic_op_ixor:
      return true;
   default:
      return false;
   }
}

/* An atomic of the application's. A split draw runs the fragments of a pixel in
 * no particular order, and gives zero for the result of an atomic that it
 * skips, which a derivative carries to the neighbours. So the result must be
 * unused, and all atomics of the shader the same operation. */
static void
gex_wgpu_effects_atomic(struct gex_wgpu_fs_effects *e,
                        const nir_intrinsic_instr *intr)
{
   const nir_atomic_op op = nir_intrinsic_atomic_op(intr);
   const bool first = !e->ssbo_atomic && !e->image_atomic;
   e->ordered_atomics |= !list_is_empty(&intr->def.uses) ||
                         !gex_wgpu_atomic_commutes(op) ||
                         (!first && op != e->atomic_op);
   e->atomic_op = op;
}

static void
gex_wgpu_effects_intrinsic(struct gex_wgpu_fs_effects *e,
                           const nir_intrinsic_instr *intr)
{
   switch (intr->intrinsic) {
   case nir_intrinsic_load_deref:
      gex_wgpu_effects_ssbo(intr, &e->ssbo_read);
      break;
   case nir_intrinsic_store_deref:
      gex_wgpu_effects_ssbo(intr, &e->ssbo_write);
      break;
   case nir_intrinsic_image_deref_load:
   case nir_intrinsic_image_deref_sparse_load:
      gex_wgpu_effects_image(e, intr, &e->image_read);
      break;
   case nir_intrinsic_image_deref_store:
      gex_wgpu_effects_image(e, intr, &e->image_write);
      break;
   case nir_intrinsic_deref_atomic:
      gex_wgpu_effects_atomic(e, intr);
      e->unknown |= gex_wgpu_effects_ssbo_slot(intr) < 0;
      gex_wgpu_effects_ssbo(intr, &e->ssbo_atomic);
      break;
   case nir_intrinsic_image_deref_atomic:
      gex_wgpu_effects_atomic(e, intr);
      gex_wgpu_effects_image(e, intr, &e->image_atomic);
      break;
   case nir_intrinsic_deref_atomic_swap:
   case nir_intrinsic_image_deref_atomic_swap:
      e->ordered_atomics = true;
      break;
   case nir_intrinsic_load_ssbo:
   case nir_intrinsic_store_ssbo:
   case nir_intrinsic_ssbo_atomic:
   case nir_intrinsic_ssbo_atomic_swap:
   case nir_intrinsic_image_load:
   case nir_intrinsic_image_store:
   case nir_intrinsic_image_atomic:
   case nir_intrinsic_image_atomic_swap:
      e->unknown = true;
      break;
   case nir_intrinsic_ddx:
   case nir_intrinsic_ddx_fine:
   case nir_intrinsic_ddx_coarse:
   case nir_intrinsic_ddy:
   case nir_intrinsic_ddy_fine:
   case nir_intrinsic_ddy_coarse:
      e->derivatives = true;
      break;
   case nir_intrinsic_load_helper_invocation:
   case nir_intrinsic_is_helper_invocation:
      e->helper = true;
      break;
   case nir_intrinsic_load_sample_id:
   case nir_intrinsic_load_sample_pos:
      e->sample_shading = true;
      break;
   default:
      break;
   }
}

static void
gex_wgpu_effects_instr(struct gex_wgpu_fs_effects *e, const nir_instr *instr)
{
   if (instr->type == nir_instr_type_tex)
      e->derivatives |=
         nir_tex_instr_has_implicit_derivative(nir_instr_as_tex(instr));
   if (instr->type == nir_instr_type_intrinsic)
      gex_wgpu_effects_intrinsic(e, nir_instr_as_intrinsic(instr));
}

/* Before images are lowered to buffers, while each access names its unit. The
 * lowering stores a texel smaller than a word with two atomics, which clear and
 * set its own bits. Those are a store and count as one: nothing uses their
 * results, and they leave the word's other texels alone. */
static void
gex_wgpu_effects_scan(nir_shader *nir, struct gex_wgpu_fs_effects *e)
{
   nir_foreach_function_impl(impl, nir)
      nir_foreach_block(block, impl)
         nir_foreach_instr(instr, block)
            gex_wgpu_effects_instr(e, instr);
   e->discards = nir->info.fs.uses_discard;
   e->subgroup = nir->info.uses_wide_subgroup_intrinsics;
   e->sample_shading |= nir->info.fs.uses_sample_shading ||
                        nir->info.fs.uses_sample_qualifier;
   nir_foreach_shader_out_variable(var, nir) {
      e->sample_mask |= var->data.location == FRAG_RESULT_SAMPLE_MASK;
      e->stencil_export |= var->data.location == FRAG_RESULT_STENCIL;
   }
}

/* After images were lowered and gl_FragDepth of an early shader dropped. */
static void
gex_wgpu_effects_lowered(nir_shader *nir, struct gex_wgpu_fs_effects *e)
{
   e->stores = gex_wgpu_has_storage_side_effects(nir);
   nir_foreach_shader_out_variable(var, nir)
      e->frag_depth |= var->data.location == FRAG_RESULT_DEPTH;
}

/* ---- The key ---- */

#define GEX_SPLIT_KEY_WGSL                                                    \
   "enable primitive_index;\n"                                                \
   "fn key(number: u32) -> vec4f {\n"                                         \
   "  let id = f32(number);\n"                                                \
   "  let part = select(0.0, id * 0x1p-22, id <= 0x1p20);\n"                  \
   "  return vec4f(id, 0x1p24 - id, 0.0, 1.0 + part);\n"                      \
   "}\n"
static const char gex_wgpu_split_key_wgsl[] =
   GEX_SPLIT_KEY_WGSL
   "@fragment fn main(@builtin(primitive_index) i: u32)"
   " -> @location(0) vec4f {\n"
   "  return key(i + 1u);\n"
   "}\n";
static const char gex_wgpu_split_instanced_key_wgsl[] =
   GEX_SPLIT_KEY_WGSL
   "@fragment fn main(@builtin(primitive_index) i: u32,"
   " @location(%u) @interpolate(flat) before: u32) -> @location(0) vec4f {\n"
   "  return key(before + i + 1u);\n"
   "}\n";
static_assert(GEX_SPLIT_TOP == 1u << 24 && GEX_SPLIT_SUM_UNITS == 1u << 22 &&
              GEX_SPLIT_SUM_TOP == 1u << 20,
              "the key's WGSL spells these numbers out");

static WGPUShaderModule
gex_wgpu_split_module(struct gex_wgpu_screen *screen, const char *wgsl)
{
   WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
   source.code = (WGPUStringView){wgsl, WGPU_STRLEN};
   WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
   desc.nextInChain = &source.chain;
   desc.label = (WGPUStringView){"depth split", WGPU_STRLEN};
   return wgpuDeviceCreateShaderModule(screen->device, &desc);
}

/* The key's fragment stage, for a draw whose vertex shader writes `before`
 * there. */
static WGPUShaderModule
gex_wgpu_split_key_module(struct gex_wgpu_screen *screen, unsigned before)
{
   char instanced[sizeof(gex_wgpu_split_instanced_key_wgsl)];
   const char *wgsl = gex_wgpu_split_key_wgsl;
   if (before != GEX_SPLIT_ONE_INSTANCE) {
      snprintf(instanced, sizeof(instanced), gex_wgpu_split_instanced_key_wgsl, before);
      wgsl = instanced;
   }
   mtx_lock(&screen->split_lock);
   WGPUShaderModule *module = &screen->split_key_modules[before];
   if (!*module)
      *module = gex_wgpu_split_module(screen, wgsl);
   mtx_unlock(&screen->split_lock);
   return *module;
}

static WGPUBlendState
gex_wgpu_split_key_blend(void)
{
   WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
   blend.color.operation = WGPUBlendOperation_Max;
   blend.color.srcFactor = WGPUBlendFactor_One;
   blend.color.dstFactor = WGPUBlendFactor_One;
   blend.alpha.operation = WGPUBlendOperation_Add;
   blend.alpha.srcFactor = WGPUBlendFactor_One;
   blend.alpha.dstFactor = WGPUBlendFactor_One;
   return blend;
}

static WGPURenderPassColorAttachment
gex_wgpu_split_key_attachment(WGPUTextureView view)
{
   WGPURenderPassColorAttachment color =
      WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
   color.view = view;
   color.loadOp = WGPULoadOp_Clear;
   color.storeOp = WGPUStoreOp_Store;
   color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
   return color;
}

/* ---- The check ----
 *
 * Asks the device the two questions the split rests on: does a storage write
 * change which fragments pass GL_EQUAL, and does the real pair of passes give
 * back what a plain draw passes. Small triangles of many slopes, some of them
 * twice and three times in the list with hidden ones between. */

#define GEX_CHECK_SIZE 64
#define GEX_CHECK_BASE 32
#define GEX_CHECK_THIRD 8
#define GEX_CHECK_TRIANGLES (2 * GEX_CHECK_BASE + GEX_CHECK_THIRD)
#define GEX_CHECK_PIXELS (GEX_CHECK_SIZE * GEX_CHECK_SIZE)
/* Stores of the shading pass: one word for the highest triangle of a pixel,
 * one for the lowest, one for any other. */
#define GEX_CHECK_SLOTS 3
#define GEX_CHECK_STORE_BYTES (GEX_CHECK_PIXELS * GEX_CHECK_SLOTS * 4)
/* Added to the numbers that the storing draws write, so that the blending is
 * tried with neighbours just below 2^24. */
#define GEX_CHECK_HIGH (GEX_SPLIT_MAX_TRIANGLES - GEX_CHECK_TRIANGLES)

enum gex_check_image {
   GEX_CHECK_PLAIN,
   GEX_CHECK_PLAIN_AGAIN,
   GEX_CHECK_STORING,
   GEX_CHECK_STORING_AGAIN,
   GEX_CHECK_SPLIT,
   GEX_CHECK_INVERSE,
   GEX_CHECK_SCRATCH,
   GEX_CHECK_IMAGES,
};
#define GEX_CHECK_READ_IMAGES GEX_CHECK_SCRATCH
#define GEX_CHECK_IMAGE_BYTES (GEX_CHECK_PIXELS * 16)

static const char gex_wgpu_split_check_wgsl[] =
   "enable primitive_index;\n"
   "const size = 64u;\n"
   "const high = 16777143.0;\n"
   "@group(0) @binding(0) var<storage, read_write> stored: array<u32>;\n"
   "@group(0) @binding(1) var seen: texture_2d<f32>;\n"
   "@group(0) @binding(2) var depth: texture_2d<f32>;\n"
   "@vertex fn vs(@location(0) p: vec4f) -> @builtin(position) vec4f {\n"
   "  return p;\n"
   "}\n"
   "fn key(id: f32) -> vec4f {\n"
   "  return vec4f(id, 16777216.0 - id, 0.0, 1.0);\n"
   "}\n"
   "@fragment fn storing(@builtin(position) at: vec4f,"
   " @builtin(primitive_index) i: u32) -> @location(0) vec4f {\n"
   "  stored[u32(at.y) * size + u32(at.x)] = i + 1u;\n"
   "  return key(high + f32(i + 1u));\n"
   "}\n"
   "@fragment fn shading(@builtin(position) at: vec4f,"
   " @builtin(primitive_index) i: u32) -> @location(0) vec4f {\n"
   "  let id = f32(i + 1u);\n"
   "  let k = textureLoad(seen, vec2i(at.xy), 0);\n"
   "  let low = 16777216.0 - k.y;\n"
   "  let today = at.z == textureLoad(depth, vec2i(at.xy), 0).x;\n"
   "  let count = floor(k.w);\n"
   "  let third = (k.w - count) * 0x1p22 - k.x - low;\n"
   "  let between = count > 3.0 && id > low && id < k.x && today;\n"
   "  let middle = select(between, id == third, count == 3.0);\n"
   "  if (!(id == k.x || id == low || middle)) { discard; return vec4f(); }\n"
   "  let slot = select(select(2u, 1u, id == low), 0u, id == k.x);\n"
   "  stored[(u32(at.y) * size + u32(at.x)) * 3u + slot] = i + 1u;\n"
   "  return key(high + id);\n"
   "}\n";
static_assert(GEX_CHECK_SIZE == 64 && GEX_CHECK_SLOTS == 3 &&
              GEX_CHECK_HIGH == 16777143,
              "the check's WGSL spells these numbers out");

enum gex_check_pipeline {
   GEX_CHECK_PREPASS,
   GEX_CHECK_STORING_PREPASS,
   GEX_CHECK_VISIBILITY,
   GEX_CHECK_STORING_DRAW,
   GEX_CHECK_SHADING,
   GEX_CHECK_PIPELINES,
};

/* Everything the check makes, gone once it is settled. */
struct gex_wgpu_split_run {
   struct gex_wgpu_scope scope;
   struct gex_wgpu_scope_answer mapped;
   WGPUFuture map;
   int64_t started;
   int64_t start_ns;
   bool complete;
   WGPUShaderModule module;
   WGPUBindGroupLayout layouts[2];
   WGPUPipelineLayout pipeline_layouts[2];
   WGPURenderPipeline pipelines[GEX_CHECK_PIPELINES];
   WGPUTexture colors;
   WGPUTextureView color_views[GEX_CHECK_IMAGES];
   WGPUTexture depths[2];
   WGPUTextureView depth_views[2];
   WGPUTextureView depth_read;
   WGPUBuffer vertices;
   WGPUBuffer stored;
   WGPUBuffer readback;
   WGPUBindGroup groups[2];
};

static float
gex_wgpu_check_random(uint32_t *state, float low, float high)
{
   *state = *state * 1664525u + 1013904223u;
   return low + (high - low) * (float)(*state >> 8) / 16777216.0f;
}

/* Large triangles that cut through each other, each with its own slope and
 * perspective. Many have a corner before the near plane: an Apple M1 loses
 * fragments in 4 to 7 of 30 such triangles, but in 1 of 30 without them. */
static void
gex_wgpu_check_triangles(float (*out)[4])
{
   uint32_t seed = 11;
   for (unsigned v = 0; v < GEX_CHECK_BASE * 3; ++v) {
      const float w = gex_wgpu_check_random(&seed, 0.6f, 12.0f);
      out[v][0] = gex_wgpu_check_random(&seed, -1.2f, 1.2f) * w;
      out[v][1] = gex_wgpu_check_random(&seed, -1.2f, 1.2f) * w;
      out[v][2] = gex_wgpu_check_random(&seed, -0.6f, 0.99f) * w;
      out[v][3] = w;
   }
   const unsigned base = GEX_CHECK_BASE * 3;
   memcpy(out + base, out, base * sizeof(*out));
   memcpy(out + 2 * base, out, GEX_CHECK_THIRD * 3 * sizeof(*out));
}

/* What the visibility pipeline puts where a group is not its own. */
static WGPUBindGroupLayout
gex_wgpu_split_empty_layout(struct gex_wgpu_screen *screen)
{
   WGPUBindGroupLayoutDescriptor desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
   desc.label = (WGPUStringView){"depth split empty", WGPU_STRLEN};
   return wgpuDeviceCreateBindGroupLayout(screen->device, &desc);
}

static WGPUBindGroupLayoutEntry
gex_wgpu_check_layout_texture(uint32_t binding)
{
   WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
   entry.binding = binding;
   entry.visibility = WGPUShaderStage_Fragment;
   entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
   entry.texture.viewDimension = WGPUTextureViewDimension_2D;
   return entry;
}

/* Layout 0 is for the storing draws, which may also write the depth that
 * layout 1 reads. */
static void
gex_wgpu_check_layouts(struct gex_wgpu_screen *screen,
                       struct gex_wgpu_split_run *run)
{
   WGPUBindGroupLayoutEntry entries[3];
   entries[0] = (WGPUBindGroupLayoutEntry)WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
   entries[0].visibility = WGPUShaderStage_Fragment;
   entries[0].buffer.type = WGPUBufferBindingType_Storage;
   entries[1] = gex_wgpu_check_layout_texture(1);
   entries[2] = gex_wgpu_check_layout_texture(2);
   for (unsigned i = 0; i < ARRAY_SIZE(run->layouts); ++i) {
      WGPUBindGroupLayoutDescriptor desc =
         WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
      desc.entryCount = i ? 3 : 1;
      desc.entries = entries;
      run->layouts[i] = wgpuDeviceCreateBindGroupLayout(screen->device, &desc);
      WGPUPipelineLayoutDescriptor whole = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
      whole.bindGroupLayoutCount = 1;
      whole.bindGroupLayouts = &run->layouts[i];
      run->pipeline_layouts[i] =
         wgpuDeviceCreatePipelineLayout(screen->device, &whole);
   }
}

struct gex_wgpu_check_kind {
   const char *entry;   /* NULL is the key's own module */
   int layout;          /* negative is none */
   WGPUCompareFunction compare;
   bool writes_depth;
};

static const struct gex_wgpu_check_kind gex_wgpu_check_kinds[] = {
   [GEX_CHECK_PREPASS] = {NULL, -1, WGPUCompareFunction_Less, true},
   [GEX_CHECK_STORING_PREPASS] = {"storing", 0, WGPUCompareFunction_Less, true},
   [GEX_CHECK_VISIBILITY] = {NULL, -1, WGPUCompareFunction_Equal, false},
   [GEX_CHECK_STORING_DRAW] = {"storing", 0, WGPUCompareFunction_Equal, false},
   [GEX_CHECK_SHADING] = {"shading", 1, WGPUCompareFunction_Always, false},
};

static WGPURenderPipeline
gex_wgpu_check_pipeline(struct gex_wgpu_screen *screen,
                        const struct gex_wgpu_split_run *run,
                        const struct gex_wgpu_check_kind *kind,
                        WGPUTextureFormat format)
{
   WGPUVertexAttribute attribute = WGPU_VERTEX_ATTRIBUTE_INIT;
   attribute.format = WGPUVertexFormat_Float32x4;
   WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
   buffer.arrayStride = 16;
   buffer.stepMode = WGPUVertexStepMode_Vertex;
   buffer.attributeCount = 1;
   buffer.attributes = &attribute;
   const WGPUBlendState blend = gex_wgpu_split_key_blend();
   WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
   target.format = GEX_SPLIT_KEY_FORMAT;
   target.blend = &blend;
   WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
   fragment.module = kind->entry ? run->module
      : gex_wgpu_split_key_module(screen, GEX_SPLIT_ONE_INSTANCE);
   fragment.entryPoint =
      (WGPUStringView){kind->entry ? kind->entry : "main", WGPU_STRLEN};
   fragment.targetCount = 1;
   fragment.targets = &target;
   WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
   depth.format = format;
   depth.depthCompare = kind->compare;
   depth.depthWriteEnabled =
      kind->writes_depth ? WGPUOptionalBool_True : WGPUOptionalBool_False;
   depth.stencilReadMask = 0;
   depth.stencilWriteMask = 0;
   WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
   desc.vertex.module = run->module;
   desc.vertex.entryPoint = (WGPUStringView){"vs", WGPU_STRLEN};
   desc.vertex.bufferCount = 1;
   desc.vertex.buffers = &buffer;
   desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
   desc.multisample.count = 1;
   desc.multisample.mask = 0xffffffffu;
   desc.depthStencil = &depth;
   desc.fragment = &fragment;
   desc.layout = kind->layout < 0 ? NULL : run->pipeline_layouts[kind->layout];
   desc.label = (WGPUStringView){"depth split check", WGPU_STRLEN};
   return wgpuDeviceCreateRenderPipeline(screen->device, &desc);
}

static WGPUTexture
gex_wgpu_check_texture(struct gex_wgpu_screen *screen, WGPUTextureFormat format,
                       uint32_t layers, WGPUTextureUsage usage)
{
   WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
   desc.usage = usage | WGPUTextureUsage_RenderAttachment |
                WGPUTextureUsage_TextureBinding;
   desc.dimension = WGPUTextureDimension_2D;
   desc.size = (WGPUExtent3D){GEX_CHECK_SIZE, GEX_CHECK_SIZE, layers};
   desc.format = format;
   desc.mipLevelCount = 1;
   desc.sampleCount = 1;
   return wgpuDeviceCreateTexture(screen->device, &desc);
}

static WGPUTextureView
gex_wgpu_check_view(WGPUTexture texture, WGPUTextureFormat format,
                    uint32_t layer, WGPUTextureAspect aspect)
{
   if (!texture)
      return NULL;
   WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
   desc.format = format;
   desc.dimension = WGPUTextureViewDimension_2D;
   desc.mipLevelCount = 1;
   desc.baseArrayLayer = layer;
   desc.arrayLayerCount = 1;
   desc.aspect = aspect;
   return wgpuTextureCreateView(texture, &desc);
}

static void
gex_wgpu_check_targets(struct gex_wgpu_screen *screen,
                       struct gex_wgpu_split_run *run, WGPUTextureFormat format)
{
   run->colors = gex_wgpu_check_texture(screen, GEX_SPLIT_KEY_FORMAT,
                                        GEX_CHECK_IMAGES,
                                        WGPUTextureUsage_CopySrc);
   for (unsigned i = 0; i < GEX_CHECK_IMAGES; ++i)
      run->color_views[i] = gex_wgpu_check_view(
         run->colors, GEX_SPLIT_KEY_FORMAT, i, WGPUTextureAspect_All);
   for (unsigned i = 0; i < ARRAY_SIZE(run->depths); ++i) {
      run->depths[i] = gex_wgpu_check_texture(screen, format, 1, 0);
      run->depth_views[i] = gex_wgpu_check_view(run->depths[i], format, 0,
                                                WGPUTextureAspect_All);
   }
   run->depth_read = gex_wgpu_check_view(run->depths[0],
                                         WGPUTextureFormat_Depth32Float, 0,
                                         WGPUTextureAspect_DepthOnly);
}

static WGPUBuffer
gex_wgpu_check_buffer(struct gex_wgpu_screen *screen, uint64_t size,
                      WGPUBufferUsage usage)
{
   WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
   desc.size = size;
   desc.usage = usage;
   return wgpuDeviceCreateBuffer(screen->device, &desc);
}

/* The stores of the storing draws go to the second half of the buffer, and
 * nobody reads them. */
static void
gex_wgpu_check_buffers(struct gex_wgpu_screen *screen,
                       struct gex_wgpu_split_run *run)
{
   float vertices[GEX_CHECK_TRIANGLES * 3][4];
   gex_wgpu_check_triangles(vertices);
   run->vertices = gex_wgpu_check_buffer(
      screen, sizeof(vertices), WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
   run->stored = gex_wgpu_check_buffer(
      screen, 2 * GEX_CHECK_STORE_BYTES,
      WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
   run->readback = gex_wgpu_check_buffer(
      screen,
      GEX_CHECK_READ_IMAGES * GEX_CHECK_IMAGE_BYTES + GEX_CHECK_STORE_BYTES,
      WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
   if (run->vertices)
      wgpuQueueWriteBuffer(screen->queue, run->vertices, 0, vertices,
                           sizeof(vertices));
}

static void
gex_wgpu_check_groups(struct gex_wgpu_screen *screen,
                      struct gex_wgpu_split_run *run)
{
   for (unsigned i = 0; i < ARRAY_SIZE(run->groups); ++i) {
      WGPUBindGroupEntry entries[3];
      for (unsigned e = 0; e < ARRAY_SIZE(entries); ++e) {
         entries[e] = (WGPUBindGroupEntry)WGPU_BIND_GROUP_ENTRY_INIT;
         entries[e].binding = e;
      }
      entries[0].buffer = run->stored;
      entries[0].offset = i ? 0 : GEX_CHECK_STORE_BYTES;
      entries[0].size = GEX_CHECK_STORE_BYTES;
      entries[1].textureView = run->color_views[GEX_CHECK_PLAIN];
      entries[2].textureView = run->depth_read;
      WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
      desc.layout = run->layouts[i];
      desc.entryCount = i ? 3 : 1;
      desc.entries = entries;
      run->groups[i] = wgpuDeviceCreateBindGroup(screen->device, &desc);
   }
}

struct gex_wgpu_check_pass {
   enum gex_check_pipeline pipeline;
   enum gex_check_image image;
   unsigned depth;
   bool clears_depth;
};

/* In this order: the visibility pass before the pass that reads its key. */
static const struct gex_wgpu_check_pass gex_wgpu_check_passes[] = {
   {GEX_CHECK_PREPASS, GEX_CHECK_SCRATCH, 0, true},
   {GEX_CHECK_VISIBILITY, GEX_CHECK_PLAIN, 0, false},
   {GEX_CHECK_VISIBILITY, GEX_CHECK_PLAIN_AGAIN, 0, false},
   {GEX_CHECK_STORING_DRAW, GEX_CHECK_STORING, 0, false},
   {GEX_CHECK_STORING_DRAW, GEX_CHECK_STORING_AGAIN, 0, false},
   {GEX_CHECK_SHADING, GEX_CHECK_SPLIT, 0, false},
   {GEX_CHECK_STORING_PREPASS, GEX_CHECK_SCRATCH, 1, true},
   {GEX_CHECK_VISIBILITY, GEX_CHECK_INVERSE, 1, false},
};

static void
gex_wgpu_check_encode_pass(const struct gex_wgpu_split_run *run,
                           WGPUCommandEncoder encoder,
                           const struct gex_wgpu_check_pass *p, bool has_stencil)
{
   const int layout = gex_wgpu_check_kinds[p->pipeline].layout;
   const WGPURenderPassColorAttachment color =
      gex_wgpu_split_key_attachment(run->color_views[p->image]);
   WGPURenderPassDepthStencilAttachment depth =
      WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
   depth.view = run->depth_views[p->depth];
   depth.depthReadOnly = p->pipeline == GEX_CHECK_SHADING;
   depth.depthClearValue = 1.0f;
   if (!depth.depthReadOnly) {
      depth.depthLoadOp = p->clears_depth ? WGPULoadOp_Clear : WGPULoadOp_Load;
      depth.depthStoreOp = WGPUStoreOp_Store;
   }
   if (has_stencil)
      depth.stencilReadOnly = depth.depthReadOnly;
   if (has_stencil && !depth.stencilReadOnly) {
      depth.stencilLoadOp = p->clears_depth ? WGPULoadOp_Clear : WGPULoadOp_Load;
      depth.stencilStoreOp = WGPUStoreOp_Store;
   }
   WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
   desc.colorAttachmentCount = 1;
   desc.colorAttachments = &color;
   desc.depthStencilAttachment = &depth;
   WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
   wgpuRenderPassEncoderSetPipeline(pass, run->pipelines[p->pipeline]);
   wgpuRenderPassEncoderSetVertexBuffer(pass, 0, run->vertices, 0,
                                        GEX_CHECK_TRIANGLES * 3 * 16);
   if (layout >= 0)
      wgpuRenderPassEncoderSetBindGroup(pass, 0, run->groups[layout], 0, NULL);
   wgpuRenderPassEncoderDraw(pass, GEX_CHECK_TRIANGLES * 3, 1, 0, 0);
   wgpuRenderPassEncoderEnd(pass);
   wgpuRenderPassEncoderRelease(pass);
}

static bool
gex_wgpu_check_encode(struct gex_wgpu_screen *screen,
                      const struct gex_wgpu_split_run *run,
                      WGPUTextureFormat format)
{
   WGPUCommandEncoder encoder = gex_wgpu_local_encoder(screen);
   if (!encoder)
      return false;
   const bool has_stencil = format == WGPUTextureFormat_Depth32FloatStencil8;
   for (unsigned i = 0; i < ARRAY_SIZE(gex_wgpu_check_passes); ++i)
      gex_wgpu_check_encode_pass(run, encoder, &gex_wgpu_check_passes[i],
                                 has_stencil);
   WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
   from.texture = run->colors;
   WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
   to.buffer = run->readback;
   to.layout.bytesPerRow = GEX_CHECK_SIZE * 16;
   to.layout.rowsPerImage = GEX_CHECK_SIZE;
   const WGPUExtent3D extent = {GEX_CHECK_SIZE, GEX_CHECK_SIZE,
                                GEX_CHECK_READ_IMAGES};
   wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
   wgpuCommandEncoderCopyBufferToBuffer(
      encoder, run->stored, 0, run->readback,
      GEX_CHECK_READ_IMAGES * GEX_CHECK_IMAGE_BYTES, GEX_CHECK_STORE_BYTES);
   WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, NULL);
   gex_wgpu_local_encoder_release(screen, encoder);
   if (!commands)
      return false;
   gex_wgpu_queue_submit(screen, 1, &commands);
   wgpuCommandBufferRelease(commands);
   return true;
}

static void
gex_wgpu_check_mapped(WGPUMapAsyncStatus status, WGPUStringView message,
                      void *userdata1, void *userdata2)
{
   (void)message;
   (void)userdata2;
   struct gex_wgpu_scope_answer *answer = userdata1;
   answer->clean = status == WGPUMapAsyncStatus_Success;
   p_atomic_set(&answer->done, true);
#ifndef __wasi__
   gex_wgpu_jspi_signal();
#endif
}

static int
gex_wgpu_split_format_slot(enum pipe_format format)
{
   switch (format) {
   case PIPE_FORMAT_Z32_FLOAT:
      return 0;
   case PIPE_FORMAT_Z32_FLOAT_S8X24_UINT:
      return 1;
   default:
      return -1;
   }
}

static void
gex_wgpu_check_run(struct gex_wgpu_screen *screen,
                   struct gex_wgpu_split_run *run, WGPUTextureFormat format)
{
   run->module = gex_wgpu_split_module(screen, gex_wgpu_split_check_wgsl);
   gex_wgpu_check_layouts(screen, run);
   for (unsigned i = 0; i < GEX_CHECK_PIPELINES; ++i)
      run->pipelines[i] =
         gex_wgpu_check_pipeline(screen, run, &gex_wgpu_check_kinds[i], format);
   gex_wgpu_check_targets(screen, run, format);
   gex_wgpu_check_buffers(screen, run);
   gex_wgpu_check_groups(screen, run);
   run->complete = run->readback && gex_wgpu_check_encode(screen, run, format);
}

/* Records and submits the check and asks for its result, without waiting. */
static void
gex_wgpu_split_check_start(struct gex_wgpu_screen *screen, unsigned slot)
{
   struct gex_wgpu_split_check *check = &screen->split_checks[slot];
   if (!screen->split_supported ||
       p_atomic_read(&check->state) != GEX_SPLIT_UNKNOWN)
      return;
   p_atomic_set(&check->state, GEX_SPLIT_REFUSED);
   struct gex_wgpu_split_run *run = CALLOC_STRUCT(gex_wgpu_split_run);
   if (!run)
      return;
   run->started = os_time_get_nano();
   gex_wgpu_scope_enter(screen, &run->scope);
   gex_wgpu_scope_open(screen);
   if (!screen->split_empty_layout)
      screen->split_empty_layout = gex_wgpu_split_empty_layout(screen);
   gex_wgpu_check_run(screen, run,
                      slot ? WGPUTextureFormat_Depth32FloatStencil8
                           : WGPUTextureFormat_Depth32Float);
   if (run->complete) {
      WGPUBufferMapCallbackInfo info = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
      info.mode = GEX_SCOPE_CALLBACK_MODE;
      info.callback = gex_wgpu_check_mapped;
      info.userdata1 = &run->mapped;
      run->map = wgpuBufferMapAsync(
         run->readback, WGPUMapMode_Read, 0,
         GEX_CHECK_READ_IMAGES * GEX_CHECK_IMAGE_BYTES + GEX_CHECK_STORE_BYTES,
         info);
   }
   gex_wgpu_scope_leave(screen);
   run->start_ns = os_time_get_nano() - run->started;
   /* Another context may ask at once, and does so under this lock. */
   mtx_lock(&screen->split_lock);
   check->run = run;
   p_atomic_set(&check->state, GEX_SPLIT_RUNNING);
   mtx_unlock(&screen->split_lock);
}

/* One pixel of the key, or of a colour that a storing draw blended the same
 * way with GEX_CHECK_HIGH added. */
struct gex_wgpu_check_key {
   uint32_t highest;
   uint32_t lowest;
   uint32_t count;
   /* The sum of the numbers, which only the key has. */
   uint32_t sum;
};

static struct gex_wgpu_check_key
gex_wgpu_check_key_at(const float *image, unsigned pixel, uint32_t added)
{
   const float *k = image + pixel * 4;
   if (k[3] <= 0.0f)
      return (struct gex_wgpu_check_key){0};
   const float count = floorf(k[3]);
   return (struct gex_wgpu_check_key){
      .highest = (uint32_t)k[0] - added,
      .lowest = GEX_SPLIT_TOP - (uint32_t)k[1] - added,
      .count = (uint32_t)count,
      .sum = (uint32_t)((k[3] - count) * GEX_SPLIT_SUM_UNITS),
   };
}

static bool
gex_wgpu_check_keys_equal(const struct gex_wgpu_check_key *a,
                          const struct gex_wgpu_check_key *b)
{
   return a->highest == b->highest && a->lowest == b->lowest &&
          a->count == b->count;
}

/* The storing draw may only lose fragments. */
static bool
gex_wgpu_check_only_loses(const struct gex_wgpu_check_key *plain,
                          const struct gex_wgpu_check_key *storing)
{
   if (storing->count == plain->count)
      return gex_wgpu_check_keys_equal(plain, storing);
   return storing->count < plain->count &&
          (!storing->count || (storing->highest <= plain->highest &&
                               storing->lowest >= plain->lowest));
}

static bool
gex_wgpu_check_split_exact(const struct gex_wgpu_check_key *plain,
                           const struct gex_wgpu_check_key *split,
                           const uint32_t *stored)
{
   const uint32_t lowest = plain->count > 1 ? plain->lowest : 0;
   if (split->highest != plain->highest || split->lowest != plain->lowest ||
       stored[0] != plain->highest || stored[1] != lowest)
      return false;
   if (plain->count > 3)
      return split->count >= 2 && split->count <= plain->count;
   const uint32_t third =
      plain->count == 3 ? plain->sum - plain->highest - plain->lowest : 0;
   return split->count == plain->count && stored[2] == third;
}

struct gex_wgpu_check_totals {
   uint32_t passing;
   uint32_t lost;
   uint32_t overlapping;
   uint32_t inverse;
   uint32_t wrong;
};

static void
gex_wgpu_check_pixel(const float *images, const uint32_t *stored,
                     unsigned pixel, struct gex_wgpu_check_totals *totals)
{
   const unsigned words = GEX_CHECK_PIXELS * 4;
   const struct gex_wgpu_check_key plain =
      gex_wgpu_check_key_at(images + GEX_CHECK_PLAIN * words, pixel, 0);
   const struct gex_wgpu_check_key again =
      gex_wgpu_check_key_at(images + GEX_CHECK_PLAIN_AGAIN * words, pixel, 0);
   const struct gex_wgpu_check_key storing = gex_wgpu_check_key_at(
      images + GEX_CHECK_STORING * words, pixel, GEX_CHECK_HIGH);
   const struct gex_wgpu_check_key storing_again = gex_wgpu_check_key_at(
      images + GEX_CHECK_STORING_AGAIN * words, pixel, GEX_CHECK_HIGH);
   const struct gex_wgpu_check_key split = gex_wgpu_check_key_at(
      images + GEX_CHECK_SPLIT * words, pixel, GEX_CHECK_HIGH);
   const struct gex_wgpu_check_key inverse =
      gex_wgpu_check_key_at(images + GEX_CHECK_INVERSE * words, pixel, 0);
   totals->passing += plain.count;
   totals->lost += plain.count - MIN2(plain.count, storing.count);
   totals->overlapping += plain.count >= 3;
   totals->inverse += !gex_wgpu_check_keys_equal(&plain, &inverse);
   totals->wrong +=
      !gex_wgpu_check_keys_equal(&plain, &again) ||
      !gex_wgpu_check_keys_equal(&storing, &storing_again) ||
      !gex_wgpu_check_only_loses(&plain, &storing) ||
      !gex_wgpu_check_split_exact(&plain, &split,
                                  stored + pixel * GEX_CHECK_SLOTS);
}

/* GEX_WGPU_DEPTH_SPLIT=1 splits on a device without the defect too, for
 * tests. "0" leaves the check out, and with it the split. */
static enum gex_wgpu_split_state
gex_wgpu_check_verdict(const struct gex_wgpu_check_totals *t)
{
   if (t->wrong || !t->passing || !t->overlapping)
      return GEX_SPLIT_REFUSED;
   const char *forced = getenv("GEX_WGPU_DEPTH_SPLIT");
   if (forced && *forced == '1')
      return GEX_SPLIT_REPAIRS;
   if (!t->lost)
      return GEX_SPLIT_NOT_NEEDED;
   return t->inverse ? GEX_SPLIT_REPAIRS : GEX_SPLIT_REFUSED;
}

static bool
gex_wgpu_check_read(struct gex_wgpu_split_run *run,
                    struct gex_wgpu_check_totals *totals)
{
   const size_t image_bytes = GEX_CHECK_READ_IMAGES * GEX_CHECK_IMAGE_BYTES;
   const size_t bytes = image_bytes + GEX_CHECK_STORE_BYTES;
   uint8_t *data = MALLOC(bytes);
   const bool read =
      data && gex_wgpu_read_mapped(run->readback, 0, data, bytes);
   for (unsigned pixel = 0; read && pixel < GEX_CHECK_PIXELS; ++pixel)
      gex_wgpu_check_pixel((const float *)data,
                           (const uint32_t *)(data + image_bytes), pixel, totals);
   wgpuBufferUnmap(run->readback);
   FREE(data);
   return read;
}

static void
gex_wgpu_check_release(struct gex_wgpu_split_run *run)
{
   for (unsigned i = 0; i < ARRAY_SIZE(run->groups); ++i)
      if (run->groups[i]) wgpuBindGroupRelease(run->groups[i]);
   for (unsigned i = 0; i < GEX_CHECK_PIPELINES; ++i)
      if (run->pipelines[i]) wgpuRenderPipelineRelease(run->pipelines[i]);
   for (unsigned i = 0; i < ARRAY_SIZE(run->layouts); ++i) {
      if (run->pipeline_layouts[i])
         wgpuPipelineLayoutRelease(run->pipeline_layouts[i]);
      if (run->layouts[i]) wgpuBindGroupLayoutRelease(run->layouts[i]);
   }
   for (unsigned i = 0; i < GEX_CHECK_IMAGES; ++i)
      if (run->color_views[i]) wgpuTextureViewRelease(run->color_views[i]);
   if (run->depth_read) wgpuTextureViewRelease(run->depth_read);
   for (unsigned i = 0; i < ARRAY_SIZE(run->depths); ++i) {
      if (run->depth_views[i]) wgpuTextureViewRelease(run->depth_views[i]);
      gex_wgpu_free_texture(run->depths[i]);
   }
   gex_wgpu_free_texture(run->colors);
   gex_wgpu_free_buffer(run->vertices);
   gex_wgpu_free_buffer(run->stored);
   gex_wgpu_free_buffer(run->readback);
   if (run->module) wgpuShaderModuleRelease(run->module);
}

static bool
gex_wgpu_check_answered(struct gex_wgpu_split_run *run)
{
   if (run->complete && !gex_wgpu_poll(run->map, &run->mapped.done))
      return false;
   struct gex_wgpu_scope *scope = &run->scope;
   for (unsigned i = 0; scope->answers && i < GEX_SCOPE_FILTERS; ++i)
      if (!gex_wgpu_poll(scope->futures[i], &scope->answers[i].done))
         return false;
   return true;
}

static const char *const gex_wgpu_split_verdicts[] = {
   [GEX_SPLIT_NOT_NEEDED] = "not needed",
   [GEX_SPLIT_REPAIRS] = "split storage draws",
   [GEX_SPLIT_REFUSED] = "refused",
};

/* The verdict of a check that is answered. */
static void
gex_wgpu_check_settle(struct gex_wgpu_split_check *check, unsigned slot)
{
   struct gex_wgpu_split_run *run = check->run;
   const int64_t from = os_time_get_nano();
   const bool clean = gex_wgpu_scope_settle(&run->scope) && run->complete;
   struct gex_wgpu_check_totals totals = {0};
   const bool read = run->mapped.clean && gex_wgpu_check_read(run, &totals);
   const int64_t now = os_time_get_nano();
   const enum gex_wgpu_split_state state =
      clean && read ? gex_wgpu_check_verdict(&totals) : GEX_SPLIT_REFUSED;
   check->run = NULL;
   p_atomic_set(&check->state, state);
   log_dbg("depth split check %s: %s (EQUAL passes %u fragments, "
           "storing loses %u, %u pixels of three, inverse differs on %u, wrong "
           "%u); %.1f ms to start, %.1f ms to read, seen after %.1f ms, %u draws "
           "before it\n",
           slot ? "depth32float-stencil8" : "depth32float",
           gex_wgpu_split_verdicts[state], totals.passing, totals.lost,
           totals.overlapping, totals.inverse, totals.wrong,
           run->start_ns / 1e6, (now - from) / 1e6,
           (now - run->started) / 1e6,
           (unsigned)gex_wgpu_depth_early_draws);
   gex_wgpu_check_release(run);
   FREE(run);
}

/* Takes the check's result if it is there. Nothing waits for it: until then
 * the draws take the emulated test, which leaves the depth as it was. The
 * lock is not the device's, so a context that asks holds up no other. */
static void
gex_wgpu_split_check_poll(struct gex_wgpu_screen *screen, unsigned slot)
{
   struct gex_wgpu_split_check *check = &screen->split_checks[slot];
   mtx_lock(&screen->split_lock);
   if (check->run && !gex_wgpu_depth_hold_answer &&
       gex_wgpu_check_answered(check->run))
      gex_wgpu_check_settle(check, slot);
   if (check->run)
      ++gex_wgpu_depth_early_draws;
   mtx_unlock(&screen->split_lock);
}

/* ---- Which draws ---- */

static bool
gex_wgpu_split_wants_depth(const struct gex_wgpu_context *ctx)
{
   return ctx->fs && ctx->fs->early_fragment_tests_writes &&
          !ctx->fs->split_refused && ctx->depth && ctx->dsa &&
          ctx->dsa->depth_enabled && !ctx->dsa->depth_writemask &&
          ctx->dsa->depth_func == PIPE_FUNC_EQUAL;
}

/* At the outermost entry of a draw, before it borrows any state. */
static void
gex_wgpu_split_prepare(struct gex_wgpu_context *ctx)
{
   struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   if (!screen->split_supported || !gex_wgpu_split_wants_depth(ctx))
      return;
   const int slot = gex_wgpu_split_format_slot(ctx->depth->format);
   if (slot < 0)
      return;
   const enum gex_wgpu_split_state *state = &screen->split_checks[slot].state;
   if (p_atomic_read(state) == GEX_SPLIT_UNKNOWN) {
      GEX_DEVICE_GUARD(screen);
      gex_wgpu_split_check_start(screen, slot);
   }
   if (p_atomic_read(state) == GEX_SPLIT_RUNNING)
      gex_wgpu_split_check_poll(screen, slot);
}

static const struct pipe_resource *
gex_wgpu_view_texture(struct pipe_sampler_view *const *views, unsigned slot)
{
   return views[slot] ? views[slot]->texture : NULL;
}

/* Whether one of these buffer slots or image units has `resource` in this draw.
 * By resource, so two bindings of one buffer or image are one. */
static bool
gex_wgpu_fragment_binds(const struct gex_wgpu_context *ctx, uint32_t ssbos,
                        uint32_t images, const struct pipe_resource *resource)
{
   u_foreach_bit(slot, ssbos)
      if (ctx->shader_buffers[MESA_SHADER_FRAGMENT][slot].buffer == resource)
         return true;
   u_foreach_bit(slot, images)
      if (ctx->shader_images[MESA_SHADER_FRAGMENT][slot].resource == resource)
         return true;
   return false;
}

/* Whether the fragment shader reads `resource` other than with an atomic. */
static bool
gex_wgpu_fragment_reads(const struct gex_wgpu_context *ctx,
                        const struct pipe_resource *resource)
{
   const struct gex_wgpu_shader *fs = ctx->fs;
   const struct gex_wgpu_fs_effects *e = &fs->effects;
   if (gex_wgpu_fragment_binds(ctx, e->ssbo_read, e->image_read, resource))
      return true;
   for (unsigned i = 0; i < fs->texture_count; ++i)
      if (gex_wgpu_view_texture(ctx->sampler_views, fs->texture_slots[i]) == resource)
         return true;
   for (unsigned i = 0; i < fs->buftex_count; ++i)
      if (gex_wgpu_view_texture(ctx->sampler_views, fs->buftex_slots[i]) == resource)
         return true;
   for (unsigned i = 0; i < fs->ubo_count; ++i)
      if (ctx->constant_buffers[MESA_SHADER_FRAGMENT][fs->ubo_slots[i]].buffer == resource)
         return true;
   return false;
}

/* Whether what the shader stores in `resource` depends on the fragments' order,
 * or reaches the shader again. A value read back is another one where the store
 * was skipped, and a derivative carries that to the neighbours. */
static bool
gex_wgpu_store_matters(const struct gex_wgpu_context *ctx,
                       const struct pipe_resource *resource)
{
   const struct gex_wgpu_fs_effects *e = &ctx->fs->effects;
   if (!resource)
      return false;
   return gex_wgpu_fragment_reads(ctx, resource) ||
          (gex_wgpu_fragment_binds(ctx, e->ssbo_atomic, e->image_atomic, resource) &&
           gex_wgpu_fragment_binds(ctx, e->ssbo_write, e->image_write, resource));
}

static bool
gex_wgpu_reads_own_stores(const struct gex_wgpu_context *ctx)
{
   const struct gex_wgpu_fs_effects *e = &ctx->fs->effects;
   u_foreach_bit(slot, e->ssbo_write | e->ssbo_atomic)
      if (gex_wgpu_store_matters(ctx, ctx->shader_buffers[MESA_SHADER_FRAGMENT][slot].buffer))
         return true;
   u_foreach_bit(slot, e->image_write | e->image_atomic)
      if (gex_wgpu_store_matters(ctx, ctx->shader_images[MESA_SHADER_FRAGMENT][slot].resource))
         return true;
   return false;
}

static bool
gex_wgpu_reads_attachment(const struct gex_wgpu_context *ctx)
{
   if (gex_wgpu_fragment_reads(ctx, ctx->depth))
      return true;
   for (unsigned i = 0; i < ctx->color_count; ++i)
      if (ctx->colors[i] && gex_wgpu_fragment_reads(ctx, ctx->colors[i]))
         return true;
   return false;
}

static bool
gex_wgpu_blends(const struct gex_wgpu_context *ctx)
{
   if (!ctx->blend)
      return false;
   if (ctx->blend->logicop_enable || ctx->blend->alpha_to_coverage)
      return true;
   for (unsigned i = 0; i < ctx->color_count; ++i)
      if (ctx->blend->rt[ctx->blend->independent_blend_enable ? i : 0].blend_enable)
         return true;
   return false;
}

static bool
gex_wgpu_split_shader_ok(const struct gex_wgpu_context *ctx)
{
   const struct gex_wgpu_shader *fs = ctx->fs;
   const struct gex_wgpu_fs_effects *e = &fs->effects;
   const struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   if (e->ordered_atomics || e->discards || e->frag_depth || e->sample_mask ||
       e->stencil_export || e->sample_shading || e->helper || e->subgroup ||
       e->unknown || fs->fb_fetch)
      return false;
   unsigned sampled = fs->texture_count;
   for (unsigned i = 0; i < fs->image_count; ++i)
      sampled += fs->image_access[i] == WGPUStorageTextureAccess_ReadOnly;
   /* The depth of the emulated test and the key. */
   if (screen->max_sampled_textures && sampled + 2 > screen->max_sampled_textures)
      return false;
   return !gex_wgpu_blends(ctx) && !gex_wgpu_reads_own_stores(ctx) &&
          !gex_wgpu_reads_attachment(ctx);
}

static bool
gex_wgpu_stencil_face_simple(const struct pipe_stencil_state *face)
{
   return face->func == PIPE_FUNC_ALWAYS &&
          (face->zpass_op == PIPE_STENCIL_OP_KEEP ||
           face->zpass_op == PIPE_STENCIL_OP_REPLACE) &&
          (face->zfail_op == PIPE_STENCIL_OP_KEEP ||
           face->zfail_op == PIPE_STENCIL_OP_REPLACE);
}

/* Off, or ALWAYS with KEEP and REPLACE on every face that can be seen, with
 * one reference and one write mask: the visibility pass then does all of the
 * stencil's work once. */
static bool
gex_wgpu_stencil_simple(const struct gex_wgpu_context *ctx)
{
   if (!ctx->dsa->stencil[0].enabled ||
       !util_format_has_stencil(util_format_description(ctx->depth->format)))
      return true;
   const struct pipe_stencil_state *front = &ctx->dsa->stencil[0];
   const bool own_back = ctx->dsa->stencil[1].enabled;
   const struct pipe_stencil_state *back = own_back ? &ctx->dsa->stencil[1] : front;
   const unsigned cull = ctx->rasterizer ? ctx->rasterizer->cull_face : PIPE_FACE_NONE;
   const bool see_front = cull != PIPE_FACE_FRONT;
   const bool see_back = cull != PIPE_FACE_BACK;
   if ((see_front && !gex_wgpu_stencil_face_simple(front)) ||
       (see_back && !gex_wgpu_stencil_face_simple(back)))
      return false;
   if (!see_front || !see_back || !own_back)
      return true;
   return front->writemask == back->writemask &&
          ctx->stencil_ref.ref_value[0] == ctx->stencil_ref.ref_value[1];
}

static bool
gex_wgpu_any_query(const struct gex_wgpu_context *ctx)
{
   for (unsigned slot = 0; slot < GEX_WGPU_QUERY_SLOTS; ++slot)
      for (unsigned st = 0; st < GEX_WGPU_MAX_VERTEX_STREAMS; ++st)
         if (ctx->active_queries[slot][st])
            return true;
   return false;
}

static bool
gex_wgpu_split_state_ok(struct gex_wgpu_context *ctx)
{
   const struct gex_wgpu_rasterizer *rast = ctx->rasterizer;
   if (ctx->depth->nr_samples || ctx->fb_samples > 1 || ctx->fb_layer_count > 1 ||
       !gex_wgpu_depth_is_clean(ctx))
      return false;
   if (rast && (rast->depth_bias_enabled || rast->unclipped_depth ||
                (rast->poly_stipple && ctx->poly_stipple_set)))
      return false;
   return gex_wgpu_stencil_simple(ctx) && !gex_wgpu_any_query(ctx) &&
          !ctx->so_target_count && !ctx->vs->writes_storage &&
          !ctx->vs->raster_invalid && !ctx->gs && !ctx->tes;
}

/* Where the vertex shader can say how many triangles the instances before have:
 * the first location that neither stage uses, after the driver's own varyings.
 * GEX_SPLIT_ONE_INSTANCE if it can't. */
static unsigned
gex_wgpu_split_before_location(const struct gex_wgpu_context *ctx)
{
   const struct gex_wgpu_shader *vs = ctx->vs;
   const struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   const unsigned own = vs->clip_carrier_count + ctx->fs->reads_interp_offset +
                        ctx->fs->reads_primitive_id;
   unsigned free_locations[GEX_SPLIT_LOCATIONS];
   if (!vs->original_nir || own >= GEX_SPLIT_LOCATIONS ||
       !gex_wgpu_free_varying_locations(ctx, own + 1, free_locations))
      return GEX_SPLIT_ONE_INSTANCE;
   /* The packed images' header, and the block of the draw's parameters. */
   const unsigned storage_buffers =
      util_bitcount(vs->ubo_storage_mask) + vs->ssbo_count + vs->buftex_count +
      vs->packed_image_count + 2;
   if (!vs->reads_draw_params && screen->max_storage_buffers &&
       storage_buffers > screen->max_storage_buffers)
      return GEX_SPLIT_ONE_INSTANCE;
   return free_locations[own];
}

/* One command of the application's, recorded as it was issued. The triangle's
 * number restarts with every command. */
static bool
gex_wgpu_split_command_ok(const struct gex_wgpu_context *ctx,
                          const struct pipe_draw_info *info,
                          const struct pipe_draw_start_count_bias *draws,
                          unsigned num_draws, bool indirect)
{
   const struct gex_wgpu_command *command = &ctx->command;
   return !indirect && command->single && num_draws == 1 &&
          info->mode == MESA_PRIM_TRIANGLES && !ctx->stencil_face &&
          info->instance_count == command->instances &&
          draws[0].count == command->elements &&
          (uint64_t)info->instance_count * (draws[0].count / 3) <=
             GEX_SPLIT_MAX_TRIANGLES;
}

static void
gex_wgpu_split_key_release(struct gex_wgpu_context *ctx)
{
   struct gex_wgpu_split_key *key = &ctx->split_key;
   if (key->view)
      wgpuTextureViewRelease(key->view);
   gex_wgpu_doom_texture(gex_screen(ctx->base.screen), key->texture);
   key->view = NULL;
   key->texture = NULL;
}

/* The key target, as large as the depth attachment. One per context. */
static bool
gex_wgpu_split_key_ensure(struct gex_wgpu_context *ctx)
{
   struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   struct gex_wgpu_split_key *key = &ctx->split_key;
   const uint32_t width = ctx->depth->width0;
   const uint32_t height = ctx->depth->height0;
   if (key->width == width && key->height == height)
      return key->view != NULL;
   gex_wgpu_split_key_release(ctx);
   key->width = width;
   key->height = height;
   struct gex_wgpu_scope scope;
   gex_wgpu_scope_enter(screen, &scope);
   gex_wgpu_scope_open(screen);
   WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
   desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
   desc.dimension = WGPUTextureDimension_2D;
   desc.size = (WGPUExtent3D){width, height, 1};
   desc.format = GEX_SPLIT_KEY_FORMAT;
   desc.mipLevelCount = 1;
   desc.sampleCount = 1;
   desc.label = (WGPUStringView){"depth split key", WGPU_STRLEN};
   key->texture = wgpuDeviceCreateTexture(screen->device, &desc);
   key->view = key->texture ? wgpuTextureCreateView(key->texture, NULL) : NULL;
   gex_wgpu_scope_leave(screen);
   if (gex_wgpu_scope_settle(&scope))
      return key->view != NULL;
   /* The size stays, so it is not asked for again. */
   gex_wgpu_split_key_release(ctx);
   return false;
}

static bool
gex_wgpu_split_wanted(struct gex_wgpu_context *ctx,
                      const struct pipe_draw_info *info,
                      const struct pipe_draw_start_count_bias *draws,
                      unsigned num_draws, bool indirect)
{
   if (!gex_wgpu_split_wants_depth(ctx))
      return false;
   const struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   const int slot = gex_wgpu_split_format_slot(ctx->depth->format);
   return slot >= 0 &&
          p_atomic_read(&screen->split_checks[slot].state) == GEX_SPLIT_REPAIRS &&
          gex_wgpu_split_command_ok(ctx, info, draws, num_draws, indirect) &&
          gex_wgpu_split_state_ok(ctx) && gex_wgpu_split_shader_ok(ctx) &&
          gex_wgpu_split_key_ensure(ctx);
}

/* ---- The two passes ---- */

/* The draw's key, once the early tests are known. */
static void
gex_wgpu_split_begin(struct gex_wgpu_context *ctx, struct gex_wgpu_split *split,
                     struct gex_wgpu_early_test_key *early,
                     const struct pipe_draw_info *info,
                     const struct pipe_draw_start_count_bias *draws,
                     unsigned num_draws, bool indirect)
{
   split->visibility = NULL;
   split->cached = false;
   split->on = early->needs_depth_tex && !early->needs_stencil_tex &&
               gex_wgpu_split_wanted(ctx, info, draws, num_draws, indirect);
   split->before = GEX_SPLIT_ONE_INSTANCE;
   if (split->on && info->instance_count > 1) {
      split->before = gex_wgpu_split_before_location(ctx);
      split->on = split->before != GEX_SPLIT_ONE_INSTANCE;
   }
   early->split = split->on;
   if (split->on)
      early->split_before = split->before;
   early->split_keeps_quads = split->on && ctx->fs->effects.derivatives;
}

/* Around each of the draw's objects that only the split makes. */
static void
gex_wgpu_split_enter(struct gex_wgpu_screen *screen, struct gex_wgpu_split *split)
{
   if (split->on)
      gex_wgpu_scope_enter(screen, &split->scopes[split->scope_count++]);
}

static void
gex_wgpu_split_leave(struct gex_wgpu_screen *screen, struct gex_wgpu_split *split)
{
   if (split->on)
      gex_wgpu_scope_leave(screen);
}

/* The visibility pass has done the depth and stencil tests. */
static void
gex_wgpu_split_shading_state(WGPUDepthStencilState *depth)
{
   const WGPUTextureFormat format = depth->format;
   *depth = (WGPUDepthStencilState)WGPU_DEPTH_STENCIL_STATE_INIT;
   depth->format = format;
   depth->depthWriteEnabled = WGPUOptionalBool_False;
   depth->depthCompare = WGPUCompareFunction_Always;
   depth->stencilReadMask = 0;
   depth->stencilWriteMask = 0;
}

/* The bind groups of the vertex stage, which the visibility pass sets too. */
static bool
gex_wgpu_split_vertex_group(unsigned group)
{
   return group == 1 || group == 3;
}

/* The draw's own pipeline, still with the application's depth and stencil
 * state, and the key's fragment stage. */
static void
gex_wgpu_split_make_visibility(struct gex_wgpu_screen *screen,
                               struct gex_wgpu_split *split,
                               const WGPURenderPipelineDescriptor *draw,
                               const WGPUBindGroupLayout *group_layouts,
                               unsigned group_count)
{
   const WGPUBlendState blend = gex_wgpu_split_key_blend();
   WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
   target.format = GEX_SPLIT_KEY_FORMAT;
   target.blend = &blend;
   WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
   fragment.module = gex_wgpu_split_key_module(screen, split->before);
   fragment.entryPoint = (WGPUStringView){"main", WGPU_STRLEN};
   fragment.targetCount = 1;
   fragment.targets = &target;
   WGPURenderPipelineDescriptor desc = *draw;
   desc.fragment = &fragment;
   WGPUBindGroupLayout layouts[GEX_SPLIT_GROUPS];
   for (unsigned group = 0; group < GEX_SPLIT_GROUPS; ++group)
      layouts[group] = gex_wgpu_split_vertex_group(group) && group < group_count
         ? group_layouts[group] : screen->split_empty_layout;
   desc.layout = gex_wgpu_cached_pipeline_layout(
      screen, "depth split layout", layouts, GEX_SPLIT_GROUPS);
   if (desc.layout)
      split->visibility = gex_wgpu_cached_pipeline(screen, &desc, &split->cached);
}

/* Whether everything made so far is good. Leaves the scope too, which is still
 * open where the draw stops between gex_wgpu_split_enter and _leave. */
static bool
gex_wgpu_split_settle(struct gex_wgpu_screen *screen, struct gex_wgpu_split *split)
{
   if (screen->scope)
      gex_wgpu_scope_leave(screen);
   bool clean = true;
   for (unsigned i = 0; i < split->scope_count; ++i)
      clean &= gex_wgpu_scope_settle(&split->scopes[i]);
   split->scope_count = 0;
   return clean;
}

/* Whether everything the split needs is there and good. Waits for the answers
 * the first time a draw makes something. */
static bool
gex_wgpu_split_ready(struct gex_wgpu_screen *screen, struct gex_wgpu_split *split,
                     bool objects)
{
   return gex_wgpu_split_settle(screen, split) && objects &&
          split->visibility && split->cached && !gex_wgpu_depth_refuse_ready;
}

/* Something the split needs could not be made. The shader is not split again,
 * and nothing that may be invalid is found in a cache. */
static void
gex_wgpu_split_refuse(struct gex_wgpu_context *ctx, struct gex_wgpu_split *split)
{
   struct gex_wgpu_screen *screen = gex_screen(ctx->base.screen);
   gex_wgpu_split_settle(screen, split);
   if (split->visibility && !split->cached)
      wgpuRenderPipelineRelease(split->visibility);
   ctx->fs->split_refused = true;
   simple_mtx_lock(&screen->cache_lock);
   ++screen->cache_epoch;
   ++screen->pipeline_epoch;
   ++screen->pipeline_evict_gen;
   simple_mtx_unlock(&screen->cache_lock);
   log_wrn("early_fragment_tests with storage writes: %s is drawn without the "
           "depth split from now on\n", ctx->fs->name);
}

/* The draw is dropped for another reason. What it made is in the caches, and
 * the next draw that finds it there does not ask again. */
static void
gex_wgpu_split_drop(struct gex_wgpu_context *ctx, struct gex_wgpu_split *split)
{
   if (!split->on)
      return;
   if (!gex_wgpu_split_settle(gex_screen(ctx->base.screen), split))
      gex_wgpu_split_refuse(ctx, split);
   else if (split->visibility && !split->cached)
      wgpuRenderPipelineRelease(split->visibility);
}

/* The visibility pass's attachments: the key, and the shading pass's depth,
 * whose stencil this pass may write. */
struct gex_wgpu_split_pass {
   WGPURenderPassColorAttachment color;
   WGPURenderPassDepthStencilAttachment depth;
   WGPURenderPassDescriptor desc;
};

static void
gex_wgpu_split_pass_init(const struct gex_wgpu_context *ctx,
                         const WGPURenderPassDepthStencilAttachment *shading,
                         struct gex_wgpu_split_pass *pass)
{
   pass->color = gex_wgpu_split_key_attachment(ctx->split_key.view);
   pass->depth = *shading;
   if (util_format_has_stencil(util_format_description(ctx->depth->format)) &&
       gex_wgpu_pipeline_writes_stencil(ctx)) {
      pass->depth.stencilReadOnly = false;
      pass->depth.stencilLoadOp = WGPULoadOp_Load;
      pass->depth.stencilStoreOp = WGPUStoreOp_Store;
   }
   pass->desc = (WGPURenderPassDescriptor)WGPU_RENDER_PASS_DESCRIPTOR_INIT;
   pass->desc.colorAttachmentCount = 1;
   pass->desc.colorAttachments = &pass->color;
   pass->desc.depthStencilAttachment = &pass->depth;
}

static void
gex_wgpu_split_screen_fini(struct gex_wgpu_screen *screen)
{
   for (unsigned slot = 0; slot < GEX_SPLIT_FORMATS; ++slot) {
      struct gex_wgpu_split_run *run = screen->split_checks[slot].run;
      if (!run)
         continue;
      /* `run` stays: an answer that is still to come is written there. */
      gex_wgpu_check_release(run);
   }
   for (unsigned i = 0; i < ARRAY_SIZE(screen->split_key_modules); ++i)
      if (screen->split_key_modules[i])
         wgpuShaderModuleRelease(screen->split_key_modules[i]);
   if (screen->split_empty_layout)
      wgpuBindGroupLayoutRelease(screen->split_empty_layout);
   mtx_destroy(&screen->split_lock);
}
