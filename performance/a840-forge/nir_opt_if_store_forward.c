/*
 * Copyright © 2026 Joonhoe Kim
 * SPDX-License-Identifier: MIT
 */

#include "nir.h"

/*
 * Forward stores made at the end of both branches of an if to a load of the
 * same address right after it:
 *
 *    if (c) buf[a] = x; else buf[a] = y;
 *    v = buf[a];
 *
 * becomes v = phi(x, y). Each branch and the merge block often compute the
 * address separately, so addresses are compared structurally.
 */

static bool
defs_equal(nir_def *a, nir_def *b, unsigned depth)
{
   if (a == b)
      return true;
   if (!depth || a->num_components != b->num_components ||
       a->bit_size != b->bit_size)
      return false;

   nir_instr *ia = nir_def_instr(a), *ib = nir_def_instr(b);
   if (ia->type != ib->type)
      return false;

   switch (ia->type) {
   case nir_instr_type_load_const:
      return nir_instrs_equal(ia, ib);

   case nir_instr_type_alu: {
      nir_alu_instr *x = nir_instr_as_alu(ia), *y = nir_instr_as_alu(ib);
      if (x->op != y->op ||
          x->no_signed_wrap != y->no_signed_wrap ||
          x->no_unsigned_wrap != y->no_unsigned_wrap ||
          x->fp_math_ctrl != y->fp_math_ctrl)
         return false;
      for (unsigned i = 0; i < nir_op_infos[x->op].num_inputs; i++) {
         /*
          * This pinned NIR API represents source modifiers as explicit ALU
          * operations; nir_alu_src only carries the base SSA source and
          * swizzle. Compare the complete swizzle and recursively compare
          * each operand in order (not as a commutative expression).
          */
         if (memcmp(x->src[i].swizzle, y->src[i].swizzle,
                    sizeof(x->src[i].swizzle)) ||
             !defs_equal(x->src[i].src.ssa, y->src[i].src.ssa, depth - 1))
            return false;
      }
      return true;
   }

   /*
    * Non-identical intrinsics are deliberately not compared structurally.
    * Reusing the exact same SSA definition is handled by the pointer-identity
    * check above. For duplicated intrinsic definitions, hidden access and
    * execution metadata can affect semantics; refusing the match is safer
    * than trying to maintain an incomplete metadata whitelist.
    */

   default:
      return false;
   }
}

static bool
writes_memory(nir_instr *instr)
{
   if (instr->type == nir_instr_type_call)
      return true;
   if (instr->type != nir_instr_type_intrinsic)
      return false;
   nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
   return !(nir_intrinsic_infos[intr->intrinsic].flags & NIR_INTRINSIC_CAN_ELIMINATE);
}

static bool
is_forwardable_store(nir_intrinsic_instr *intr)
{
   if (intr->intrinsic != nir_intrinsic_store_ssbo &&
       intr->intrinsic != nir_intrinsic_store_global)
      return false;
   return !(nir_intrinsic_access(intr) & (ACCESS_VOLATILE | ACCESS_COHERENT)) &&
          nir_intrinsic_write_mask(intr) ==
             nir_component_mask(intr->src[0].ssa->num_components);
}

static nir_intrinsic_instr *
last_store(nir_block *block)
{
   if (nir_block_ends_in_jump(block))
      return NULL;

   nir_foreach_instr_reverse(instr, block) {
      if (!writes_memory(instr))
         continue;
      if (instr->type != nir_instr_type_intrinsic)
         return NULL;
      nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
      return is_forwardable_store(intr) ? intr : NULL;
   }
   return NULL;
}

static bool
load_matches_store(nir_intrinsic_instr *load, nir_intrinsic_instr *store)
{
   /* Only these two memory-load intrinsics have the address/access shape below. */
   if (load->intrinsic != nir_intrinsic_load_ssbo &&
       load->intrinsic != nir_intrinsic_load_global)
      return false;

   if (store->src[0].ssa->num_components != load->def.num_components ||
       store->src[0].ssa->bit_size != load->def.bit_size ||
       (nir_intrinsic_access(load) & (ACCESS_VOLATILE | ACCESS_COHERENT)))
      return false;

   if (load->intrinsic == nir_intrinsic_load_ssbo &&
       store->intrinsic == nir_intrinsic_store_ssbo)
      return nir_intrinsic_offset_shift(load) == nir_intrinsic_offset_shift(store) &&
             defs_equal(store->src[1].ssa, load->src[0].ssa, 8) &&
             defs_equal(store->src[2].ssa, load->src[1].ssa, 8);

   if (load->intrinsic == nir_intrinsic_load_global &&
       store->intrinsic == nir_intrinsic_store_global)
      return defs_equal(store->src[1].ssa, load->src[0].ssa, 8);

   return false;
}

static bool
opt_impl(nir_function_impl *impl)
{
   bool progress = false;

   nir_foreach_block(block, impl) {
      nir_cf_node *prev = nir_cf_node_prev(&block->cf_node);
      if (!prev || prev->type != nir_cf_node_if)
         continue;

      nir_if *nif = nir_cf_node_as_if(prev);
      nir_block *then_end = nir_if_last_then_block(nif);
      nir_block *else_end = nir_if_last_else_block(nif);
      nir_intrinsic_instr *st = last_store(then_end);
      nir_intrinsic_instr *se = st ? last_store(else_end) : NULL;
      if (!se)
         continue;

      nir_foreach_instr_safe(instr, block) {
         if (writes_memory(instr))
            break;
         if (instr->type != nir_instr_type_intrinsic)
            continue;

         nir_intrinsic_instr *ld = nir_instr_as_intrinsic(instr);
         if (!load_matches_store(ld, st) || !load_matches_store(ld, se))
            continue;

         nir_phi_instr *phi = nir_phi_instr_create(impl->function->shader);
         nir_phi_instr_add_src(phi, then_end, st->src[0].ssa);
         nir_phi_instr_add_src(phi, else_end, se->src[0].ssa);
         nir_def_init(&phi->instr, &phi->def, ld->def.num_components,
                      ld->def.bit_size);
         nir_instr_insert(nir_before_block(block), &phi->instr);
         nir_def_replace(&ld->def, &phi->def);
         progress = true;
      }
   }

   return nir_progress(progress, impl, nir_metadata_control_flow);
}

bool
nir_opt_if_store_forward(nir_shader *shader)
{
   bool progress = false;

   nir_foreach_function_impl(impl, shader)
      progress |= opt_impl(impl);

   return progress;
}
