/*
 * SPDX-License-Identifier: MIT
 */

#include <vector>

#include <gtest/gtest.h>

#include "dxil_nir_lower_int_cubemaps.h"
#include "nir_builder.h"

namespace {

constexpr unsigned gathered_texels = 4;
constexpr uint32_t all_seamless = 0;
constexpr uint32_t first_not_seamless = 1;

class int_cubemaps : public ::testing::Test {
protected:
   int_cubemaps()
   {
      glsl_type_singleton_init_or_ref();
      static const nir_shader_compiler_options options = {};
      b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, &options, "int_cubemaps");
   }

   ~int_cubemaps()
   {
      ralloc_free(b.shader);
      glsl_type_singleton_decref();
   }

   /* An instruction on an integer cube map of its own, in one direction. */
   nir_tex_instr *add(nir_texop op, bool is_array, nir_alu_type result)
   {
      const glsl_type *type = glsl_sampler_type(GLSL_SAMPLER_DIM_CUBE, false, is_array, GLSL_TYPE_INT);
      nir_def *texture = &nir_build_deref_var(
         &b, nir_variable_create(b.shader, nir_var_uniform, type, "cube"))->def;
      nir_def *direction = nir_imm_vec3(&b, 8, -1, 7);
      nir_tex_instr *tex = nir_tex_instr_create(b.shader, 3);
      tex->op = op;
      tex->sampler_dim = GLSL_SAMPLER_DIM_CUBE;
      tex->is_array = is_array;
      tex->coord_components = direction->num_components;
      tex->dest_type = result;
      tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, direction);
      tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_texture_deref, texture);
      tex->src[2] = nir_tex_src_for_ssa(nir_tex_src_sampler_deref, texture);
      nir_def_init(&tex->instr, &tex->def, nir_tex_instr_dest_size(tex), 32);
      nir_builder_instr_insert(&b, &tex->instr);
      return tex;
   }

   void add_gather(unsigned component)
   {
      add(nir_texop_tg4, false, nir_type_int32)->component = component;
   }

   /* Lowers the shader and returns its texture instructions of one kind. */
   std::vector<nir_tex_instr *> lower(uint32_t one_face_samplers, nir_texop op)
   {
      nir_validate_shader(b.shader, "before the pass");
      EXPECT_TRUE(dxil_nir_lower_int_cubemaps(b.shader, true, one_face_samplers));
      nir_validate_shader(b.shader, "after the pass");
      std::vector<nir_tex_instr *> found;
      nir_foreach_block(block, b.impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type == nir_instr_type_tex && nir_instr_as_tex(instr)->op == op)
               found.push_back(nir_instr_as_tex(instr));
         }
      }
      return found;
   }

   nir_builder b;
};

/* What NIR validation checks too, but only in a build with assertions. */
void
expect_array_coordinate(const nir_tex_instr *tex, unsigned components)
{
   EXPECT_EQ(tex->sampler_dim, GLSL_SAMPLER_DIM_2D);
   EXPECT_TRUE(tex->is_array);
   EXPECT_EQ(tex->coord_components, components);
   const int coord = nir_tex_instr_src_index(tex, nir_tex_src_coord);
   ASSERT_GE(coord, 0);
   EXPECT_EQ(tex->src[coord].src.ssa->num_components, components);
}

} // namespace

TEST_F(int_cubemaps, seamless_gather_fetches_without_a_component)
{
   add_gather(2);
   const auto fetches = lower(all_seamless, nir_texop_txf);
   ASSERT_EQ(fetches.size(), gathered_texels);
   for (const nir_tex_instr *fetch : fetches) {
      EXPECT_EQ(fetch->component, 0u);
      expect_array_coordinate(fetch, 3);
      nir_foreach_use(use, &fetch->def) {
         const nir_alu_instr *channel = nir_instr_as_alu(nir_src_use_instr(use));
         EXPECT_EQ(channel->src[0].swizzle[0], 2);
      }
   }
}

TEST_F(int_cubemaps, gather_on_one_face_keeps_its_component)
{
   add_gather(2);
   const auto gathers = lower(first_not_seamless, nir_texop_tg4);
   ASSERT_EQ(gathers.size(), 1u);
   EXPECT_EQ(gathers[0]->component, 2u);
   expect_array_coordinate(gathers[0], 3);
}

/* A level query has no array layer in its coordinate, before or after. */
TEST_F(int_cubemaps, level_query)
{
   add(nir_texop_lod, false, nir_type_float32);
   add(nir_texop_lod, true, nir_type_float32);
   const auto queries = lower(all_seamless, nir_texop_lod);
   ASSERT_EQ(queries.size(), 2u);
   for (const nir_tex_instr *query : queries)
      expect_array_coordinate(query, 2);
}
