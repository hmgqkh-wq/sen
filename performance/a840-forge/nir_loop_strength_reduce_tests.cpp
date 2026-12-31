/*
 * Copyright © 2026 OpenAI
 * SPDX-License-Identifier: MIT
 */

#include "nir_test.h"

class nir_opt_loop_strength_reduce_test : public nir_test {
protected:
   nir_opt_loop_strength_reduce_test()
      : nir_test::nir_test("nir_opt_loop_strength_reduce_test", MESA_SHADER_COMPUTE)
   {
   }
};

TEST_F(nir_opt_loop_strength_reduce_test, affine_integer_multiply_becomes_recurrence)
{
   /* i starts at 5 and advances by 2. The loop computes (i + 7) * 4,
    * so the replacement recurrence must start at 48 and advance by 8.
    */
   nir_def *init = nir_imm_int(b, 5);
   nir_def *step = nir_imm_int(b, 2);
   nir_def *seven = nir_imm_int(b, 7);
   nir_def *four = nir_imm_int(b, 4);

   nir_variable *tmp =
      nir_variable_create(b->shader, nir_var_function_temp, glsl_int_type(), "tmp");

   nir_loop *loop = nir_push_loop(b);
   nir_block *preheader = nir_cf_node_as_block(nir_cf_node_prev(&loop->cf_node));
   nir_block *header = nir_loop_first_block(loop);

   nir_phi_instr *iv = nir_phi_instr_create(b->shader);
   nir_def_init(&iv->instr, &iv->def, 1, 32);
   nir_phi_instr_add_src(iv, preheader, init);

   nir_def *offset = nir_iadd(b, &iv->def, seven);
   nir_def *mul = nir_imul(b, offset, four);
   nir_store_var(b, tmp, mul, 1);

   nir_def *next = nir_iadd(b, &iv->def, step);
   nir_block *latch = nir_def_block(next);
   nir_phi_instr_add_src(iv, latch, next);

   nir_pop_loop(b, loop);

   b->cursor = nir_after_phis(header);
   nir_builder_instr_insert(b, &iv->instr);
   nir_validate_shader(b->shader, "before loop strength reduction");

   ASSERT_TRUE(nir_opt_loop_strength_reduce(b->shader));
   nir_validate_shader(b->shader, "after loop strength reduction");

   nir_phi_instr *reduced = nullptr;
   nir_foreach_phi(phi, header) {
      if (phi != iv)
         reduced = phi;
   }
   ASSERT_NE(reduced, nullptr);

   NIR_PASS(_, b->shader, nir_opt_constant_folding);
   nir_validate_shader(b->shader, "after folding strength-reduction constants");

   nir_phi_src *initial = nir_phi_get_src_from_block(reduced, preheader);
   ASSERT_TRUE(nir_src_is_const(initial->src));
   EXPECT_EQ(nir_src_comp_as_uint(initial->src, 0), 48u);

   nir_phi_src *backedge = nir_phi_get_src_from_block(reduced, latch);
   ASSERT_TRUE(nir_def_is_alu(backedge->src.ssa));
   nir_alu_instr *update = nir_def_as_alu(backedge->src.ssa);
   ASSERT_EQ(update->op, nir_op_iadd);

   bool found_delta = false;
   for (unsigned i = 0; i < 2; i++) {
      if (nir_src_is_const(update->src[i].src)) {
         EXPECT_EQ(nir_src_comp_as_uint(update->src[i].src, 0), 8u);
         found_delta = true;
      }
   }
   EXPECT_TRUE(found_delta);
}
