/*
 * Copyright © 2026 A840 FORGE contributors
 * SPDX-License-Identifier: MIT
 */

#include "nir.h"
#include "nir_builder.h"
#include "nir_test.h"

class nir_opt_if_store_forward_test : public nir_test {
protected:
   nir_opt_if_store_forward_test()
      : nir_test("nir_opt_if_store_forward_test")
   {
   }
};

TEST_F(nir_opt_if_store_forward_test, forwards_structurally_equal_branch_offsets)
{
   nir_def *buffer = nir_imm_int(b, 0);
   nir_def *index = nir_load_local_invocation_index(b);

   nir_push_if(b, nir_imm_true(b));
   nir_def *then_offset = nir_iadd_imm(b, index, 16);
   nir_store_ssbo(b, nir_imm_int(b, 11), buffer, then_offset, .align_mul = 4);

   nir_push_else(b, NULL);
   nir_def *else_offset = nir_iadd_imm(b, index, 16);
   nir_store_ssbo(b, nir_imm_int(b, 22), buffer, else_offset, .align_mul = 4);
   nir_pop_if(b, NULL);

   /* The merge block recomputes the same address instead of reusing either SSA value. */
   nir_def *load_offset = nir_iadd_imm(b, index, 16);
   nir_def *loaded = nir_load_ssbo(b, 1, 32, buffer, load_offset, .align_mul = 4);
   nir_def *use = nir_iadd(b, loaded, nir_imm_int(b, 1));

   nir_validate_shader(b->shader, "before store forwarding");
   ASSERT_TRUE(nir_opt_if_store_forward(b->shader));
   nir_validate_shader(b->shader, "after store forwarding");

   nir_alu_instr *use_alu = nir_def_as_alu(use);
   ASSERT_NE(use_alu, nullptr);
   EXPECT_EQ(nir_def_instr(use_alu->src[0].src.ssa)->type, nir_instr_type_phi);
}

TEST_F(nir_opt_if_store_forward_test, rejects_different_alu_source_modifiers)
{
   nir_def *buffer = nir_imm_int(b, 0);
   nir_def *index = nir_load_local_invocation_index(b);

   nir_push_if(b, nir_imm_true(b));
   nir_def *then_offset = nir_iadd_imm(b, index, 16);
   nir_def_as_alu(then_offset)->src[0].negate = true;
   nir_store_ssbo(b, nir_imm_int(b, 11), buffer, then_offset, .align_mul = 4);

   nir_push_else(b, NULL);
   nir_def *else_offset = nir_iadd_imm(b, index, 16);
   nir_def_as_alu(else_offset)->src[0].negate = true;
   nir_store_ssbo(b, nir_imm_int(b, 22), buffer, else_offset, .align_mul = 4);
   nir_pop_if(b, NULL);

   /* Same opcode and SSA inputs, but a different source modifier means a different address. */
   nir_def *load_offset = nir_iadd_imm(b, index, 16);
   nir_def *loaded = nir_load_ssbo(b, 1, 32, buffer, load_offset, .align_mul = 4);
   nir_def *use = nir_iadd(b, loaded, nir_imm_int(b, 1));

   nir_validate_shader(b->shader, "before store forwarding");
   EXPECT_FALSE(nir_opt_if_store_forward(b->shader));
   nir_validate_shader(b->shader, "after rejected store forwarding");

   nir_alu_instr *use_alu = nir_def_as_alu(use);
   ASSERT_NE(use_alu, nullptr);
   EXPECT_EQ(nir_def_instr(use_alu->src[0].src.ssa)->type, nir_instr_type_intrinsic);
}

TEST_F(nir_opt_if_store_forward_test, skips_sysval_intrinsic_without_memory_access)
{
   nir_def *buffer = nir_imm_int(b, 0);
   nir_def *index = nir_load_local_invocation_index(b);
   nir_def *offset_then = nir_iadd_imm(b, index, 16);
   nir_def *offset_else = nir_iadd_imm(b, index, 16);

   nir_push_if(b, nir_imm_true(b));
   nir_store_ssbo(b, nir_imm_int(b, 11), buffer, offset_then, .align_mul = 4);
   nir_push_else(b, NULL);
   nir_store_ssbo(b, nir_imm_int(b, 22), buffer, offset_else, .align_mul = 4);
   nir_pop_if(b, NULL);

   /* A scalar 32-bit sysval has no memory-access metadata. It must be ignored. */
   nir_def *unrelated = nir_load_local_invocation_index(b);
   (void)unrelated;
   nir_def *load_offset = nir_iadd_imm(b, index, 16);
   nir_def *loaded = nir_load_ssbo(b, 1, 32, buffer, load_offset, .align_mul = 4);
   nir_def *use = nir_iadd(b, loaded, nir_imm_int(b, 1));

   nir_validate_shader(b->shader, "before store forwarding");
   ASSERT_TRUE(nir_opt_if_store_forward(b->shader));
   nir_validate_shader(b->shader, "after store forwarding");

   nir_alu_instr *use_alu = nir_def_as_alu(use);
   ASSERT_NE(use_alu, nullptr);
   EXPECT_EQ(nir_def_instr(use_alu->src[0].src.ssa)->type, nir_instr_type_phi);
}


TEST_F(nir_opt_if_store_forward_test, rejects_volatile_load)
{
   nir_def *buffer = nir_imm_int(b, 0);
   nir_def *offset = nir_imm_int(b, 0);

   nir_push_if(b, nir_imm_true(b));
   nir_store_ssbo(b, nir_imm_int(b, 11), buffer, offset, .align_mul = 4);
   nir_push_else(b, NULL);
   nir_store_ssbo(b, nir_imm_int(b, 22), buffer, offset, .align_mul = 4);
   nir_pop_if(b, NULL);

   nir_def *loaded = nir_load_ssbo(b, 1, 32, buffer, offset,
                                   .access = ACCESS_VOLATILE, .align_mul = 4);
   nir_def *use = nir_iadd(b, loaded, nir_imm_int(b, 1));

   nir_validate_shader(b->shader, "before store forwarding");
   EXPECT_FALSE(nir_opt_if_store_forward(b->shader));
   nir_validate_shader(b->shader, "after rejected store forwarding");

   nir_alu_instr *use_alu = nir_def_as_alu(use);
   ASSERT_NE(use_alu, nullptr);
   EXPECT_EQ(nir_def_instr(use_alu->src[0].src.ssa)->type, nir_instr_type_intrinsic);
}
