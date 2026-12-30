#!/usr/bin/env python3
"""Install an A840-only exact interval-partition GMEM packer.

The candidate evaluates two deterministic orders and an exact weighted interval
partition for render passes with at most 12 GMEM requests. It minimizes the sum
of slot cpp capacities while allowing a slot to be reused across disjoint
subpass lifetimes. Larger passes retain the deterministic order candidates.
The exact max-min block allocator runs after this pass.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

RELATIVE_PATH = Path("src/freedreno/vulkan/tu_pass.cc")
A840_CHIP_ID = "0xffff44050A31"
GMEM_MARKER = "A840 FORGE: exact max-min GMEM block allocation"
LIFETIME_MARKER = "A840 FORGE: A840 GMEM lifetime-slot capacity promotion v1"
MARKER = "A840 FORGE: A840 multi-order GMEM lifetime packing v2 (exact interval optimizer)"

ORIGINAL_REQUEST_LOOP = '''      for (uint32_t i = 0; i < pass->attachment_count; i++) {
         struct tu_render_pass_attachment *att = &pass->attachments[i];
         bool cpp1 = (att->cpp == 1);
         if (att->gmem) {
            att_gmem_alloc[i * 2] =
               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,
                           att->first_subpass_idx, att->last_subpass_idx);

            /* take into account the separate stencil: */
            if (att->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
               cpp1 = (att->samples == 1);
               att_gmem_alloc[i * 2 + 1] =
                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,
                              att->first_subpass_idx, att->last_subpass_idx);
            }

            /* texture pitch must be aligned to 64, use a tile_align_w that is
             * a multiple of 64 for cpp==1 attachment to work as input
             * attachment
             */
            if (cpp1 && tile_align_w % 64 != 0) {
               tile_align_w *= 2;
               block_align_shift -= 1;
            }
         }
      }
'''

REPLACEMENT_REQUEST_LOOP = '''      /* A840 FORGE: A840 multi-order GMEM lifetime packing v2 (exact interval optimizer)
       * Retain Mesa's original plan, then evaluate two deterministic orders.
       * Only a strict reduction in aggregate allocation cpp is accepted.
       */
      struct a840_gmem_alloc_request {
         uint32_t target_index;
         uint32_t cpp;
         uint32_t first_subpass;
         uint32_t last_subpass;
      };
      STACK_ARRAY(struct a840_gmem_alloc_request, a840_requests, 2 * pass->attachment_count);
      uint32_t a840_request_count = 0;

      for (uint32_t i = 0; i < pass->attachment_count; i++) {
         struct tu_render_pass_attachment *att = &pass->attachments[i];
         bool cpp1 = (att->cpp == 1);
         if (att->gmem) {
            att_gmem_alloc[i * 2] =
               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,
                           att->first_subpass_idx, att->last_subpass_idx);
            a840_requests[a840_request_count++] = {
               i * 2, att->cpp, att->first_subpass_idx, att->last_subpass_idx
            };

            /* take into account the separate stencil: */
            if (att->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
               cpp1 = (att->samples == 1);
               att_gmem_alloc[i * 2 + 1] =
                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,
                              att->first_subpass_idx, att->last_subpass_idx);
               a840_requests[a840_request_count++] = {
                  i * 2 + 1, att->samples, att->first_subpass_idx, att->last_subpass_idx
               };
            }

            /* texture pitch must be aligned to 64, use a tile_align_w that is
             * a multiple of 64 for cpp==1 attachment to work as input
             * attachment
             */
            if (cpp1 && tile_align_w % 64 != 0) {
               tile_align_w *= 2;
               block_align_shift -= 1;
            }
         }
      }

      if (phys_dev->dev_id.chip_id == 0xffff44050A31 && a840_request_count > 1) {
         STACK_ARRAY(uint32_t, a840_order, 2 * pass->attachment_count);
         STACK_ARRAY(uint32_t, a840_best_slot, 2 * pass->attachment_count);
         STACK_ARRAY(uint32_t, a840_candidate_slot, 2 * pass->attachment_count);
         STACK_ARRAY(struct tu_gmem_alloc, a840_candidate_allocs, 2 * pass->attachment_count);

         uint64_t a840_best_cost = 0;
         for (uint32_t i = 0; i < num_gmem_alloc; i++)
            a840_best_cost += gmem_alloc[i].cpp;
         for (uint32_t i = 0; i < a840_request_count; i++) {
            const uint32_t target = a840_requests[i].target_index;
            a840_best_slot[target] = att_gmem_alloc[target] - gmem_alloc;
         }

         auto a840_try_order = [&](bool size_first) {
            for (uint32_t i = 0; i < a840_request_count; i++)
               a840_order[i] = i;

            /* Stable insertion sort: large cpp first, or early lifetime first. */
            for (uint32_t i = 1; i < a840_request_count; i++) {
               const uint32_t selected = a840_order[i];
               uint32_t j = i;
               while (j > 0) {
                  const auto &a = a840_requests[selected];
                  const auto &b = a840_requests[a840_order[j - 1]];
                  bool before = false;
                  if (size_first && a.cpp != b.cpp)
                     before = a.cpp > b.cpp;
                  else if (!size_first && a.first_subpass != b.first_subpass)
                     before = a.first_subpass < b.first_subpass;
                  else if (a.cpp != b.cpp)
                     before = a.cpp > b.cpp;
                  else if (a.first_subpass != b.first_subpass)
                     before = a.first_subpass < b.first_subpass;
                  else if (a.last_subpass != b.last_subpass)
                     before = a.last_subpass < b.last_subpass;
                  else
                     before = a.target_index < b.target_index;
                  if (!before)
                     break;
                  a840_order[j] = a840_order[j - 1];
                  j--;
               }
               a840_order[j] = selected;
            }

            uint32_t candidate_count = 0;
            for (uint32_t i = 0; i < 2 * pass->attachment_count; i++)
               a840_candidate_slot[i] = UINT32_MAX;
            for (uint32_t i = 0; i < a840_request_count; i++) {
               const auto &request = a840_requests[a840_order[i]];
               struct tu_gmem_alloc *allocation = tu_gmem_alloc(
                  a840_candidate_allocs, &candidate_count, request.cpp,
                  request.first_subpass, request.last_subpass);
               a840_candidate_slot[request.target_index] = allocation - a840_candidate_allocs;
            }

            uint64_t candidate_cost = 0;
            for (uint32_t i = 0; i < candidate_count; i++)
               candidate_cost += a840_candidate_allocs[i].cpp;
            if (candidate_cost < a840_best_cost) {
               mesa_logi("[A840-FORGE][GMEM-PACK] order=%s cpp=%u->%u slots=%u->%u",
                         size_first ? "size-first" : "lifetime-first",
                         (uint32_t) a840_best_cost, (uint32_t) candidate_cost,
                         num_gmem_alloc, candidate_count);
               memcpy(gmem_alloc, a840_candidate_allocs,
                      candidate_count * sizeof(struct tu_gmem_alloc));
               a840_best_cost = candidate_cost;
               num_gmem_alloc = candidate_count;
               for (uint32_t i = 0; i < a840_request_count; i++) {
                  const uint32_t target = a840_requests[i].target_index;
                  a840_best_slot[target] = a840_candidate_slot[target];
               }
            }
         };

         a840_try_order(true);
         a840_try_order(false);

         /* A840 FORGE: exact weighted interval partition v1
          * A slot may serve multiple requests only when every pair of their
          * subpass lifetimes is disjoint. Its cost is the maximum cpp in the
          * group. Minimize the sum of those costs exactly for common RPs.
          * The state space is bounded to 12 requests; larger passes retain the
          * deterministic order candidates above.
          */
         if (a840_request_count <= 12) {
            const uint32_t a840_state_count = 1u << a840_request_count;
            STACK_ARRAY(uint32_t, a840_compatible, a840_request_count);
            STACK_ARRAY(uint64_t, a840_exact_dp, a840_state_count);
            STACK_ARRAY(uint32_t, a840_exact_choice, a840_state_count);

            for (uint32_t i = 0; i < a840_request_count; i++) {
               a840_compatible[i] = 0;
               const auto &a = a840_requests[i];
               for (uint32_t j = 0; j < a840_request_count; j++) {
                  if (i == j)
                     continue;
                  const auto &b = a840_requests[j];
                  if (a.first_subpass > b.last_subpass ||
                      a.last_subpass < b.first_subpass)
                     a840_compatible[i] |= 1u << j;
               }
            }

            const uint64_t a840_infinite_cost = ~0ull;
            for (uint32_t mask = 0; mask < a840_state_count; mask++) {
               a840_exact_dp[mask] = a840_infinite_cost;
               a840_exact_choice[mask] = 0;
            }
            a840_exact_dp[0] = 0;

            /* dp[mask] = minimum cpp capacity to partition mask into
             * pairwise non-overlapping lifetime groups. Always anchor each
             * group on the lowest set bit to avoid exploring permutations.
             */
            for (uint32_t mask = 1; mask < a840_state_count; mask++) {
               uint32_t first = 0;
               while (!(mask & (1u << first)))
                  first++;
               const uint32_t first_bit = 1u << first;
               const uint32_t possible = mask & a840_compatible[first];

               for (uint32_t subset = possible;; subset = (subset - 1) & possible) {
                  bool independent = true;
                  for (uint32_t bits = subset; bits; bits &= bits - 1) {
                     const uint32_t bit = bits & (~bits + 1u);
                     uint32_t request_index = 0;
                     while (bit != (1u << request_index))
                        request_index++;
                     if ((subset ^ bit) & ~a840_compatible[request_index]) {
                        independent = false;
                        break;
                     }
                  }

                  if (independent) {
                     const uint32_t group = subset | first_bit;
                     uint32_t group_cpp = a840_requests[first].cpp;
                     for (uint32_t bits = group; bits; bits &= bits - 1) {
                        const uint32_t bit = bits & (~bits + 1u);
                        uint32_t request_index = 0;
                        while (bit != (1u << request_index))
                           request_index++;
                        group_cpp = MAX2(group_cpp, a840_requests[request_index].cpp);
                     }

                     const uint32_t remaining = mask ^ group;
                     if (a840_exact_dp[remaining] != a840_infinite_cost) {
                        const uint64_t cost = (uint64_t) group_cpp + a840_exact_dp[remaining];
                        if (cost < a840_exact_dp[mask]) {
                           a840_exact_dp[mask] = cost;
                           a840_exact_choice[mask] = group;
                        }
                     }
                  }

                  if (subset == 0)
                     break;
               }
            }

            const uint32_t a840_full_mask = a840_state_count - 1;
            if (a840_exact_dp[a840_full_mask] < a840_best_cost) {
               uint32_t a840_exact_slot_count = 0;
               uint32_t a840_exact_promotion_count = 0;
               bool a840_exact_valid = true;
               for (uint32_t i = 0; i < 2 * pass->attachment_count; i++)
                  a840_candidate_slot[i] = UINT32_MAX;

               for (uint32_t remaining = a840_full_mask; remaining;) {
                  const uint32_t group = a840_exact_choice[remaining];
                  if (!group) {
                     a840_exact_valid = false;
                     break;
                  }

                  struct tu_gmem_alloc *slot =
                     &a840_candidate_allocs[a840_exact_slot_count];
                  bool first_in_group = true;
                  uint32_t group_min_cpp = UINT32_MAX;
                  uint32_t group_max_cpp = 0;
                  for (uint32_t bits = group; bits; bits &= bits - 1) {
                     const uint32_t bit = bits & (~bits + 1u);
                     uint32_t request_index = 0;
                     while (bit != (1u << request_index))
                        request_index++;
                     const auto &request = a840_requests[request_index];
                     group_min_cpp = MIN2(group_min_cpp, request.cpp);
                     group_max_cpp = MAX2(group_max_cpp, request.cpp);

                     if (first_in_group) {
                        slot->gmem_offset = 0;
                        slot->cpp = request.cpp;
                        slot->first_subpass = request.first_subpass;
                        slot->last_subpass = request.last_subpass;
                        first_in_group = false;
                     } else {
                        slot->cpp = MAX2(slot->cpp, request.cpp);
                        slot->first_subpass = MIN2(slot->first_subpass, request.first_subpass);
                        slot->last_subpass = MAX2(slot->last_subpass, request.last_subpass);
                     }
                     a840_candidate_slot[request.target_index] = a840_exact_slot_count;
                  }

                  if (group_max_cpp > group_min_cpp)
                     a840_exact_promotion_count++;
                  a840_exact_slot_count++;
                  remaining ^= group;
               }

               if (a840_exact_valid) {
                  const uint64_t previous_cost = a840_best_cost;
                  const uint32_t previous_count = num_gmem_alloc;
                  mesa_logi("[A840-FORGE][GMEM-EXACT] requests=%u cpp=%llu->%llu slots=%u->%u promoted=%u",
                            a840_request_count,
                            (unsigned long long) previous_cost,
                            (unsigned long long) a840_exact_dp[a840_full_mask],
                            previous_count, a840_exact_slot_count,
                            a840_exact_promotion_count);
                  memcpy(gmem_alloc, a840_candidate_allocs,
                         a840_exact_slot_count * sizeof(struct tu_gmem_alloc));
                  num_gmem_alloc = a840_exact_slot_count;
                  a840_best_cost = a840_exact_dp[a840_full_mask];
                  /* A840_LIFETIME_PROMOTION_RESET */
                  for (uint32_t i = 0; i < a840_request_count; i++) {
                     const uint32_t target = a840_requests[i].target_index;
                     a840_best_slot[target] = a840_candidate_slot[target];
                  }
               }
            }

            STACK_ARRAY_FINISH(a840_exact_choice);
            STACK_ARRAY_FINISH(a840_exact_dp);
            STACK_ARRAY_FINISH(a840_compatible);
         }

         for (uint32_t i = 0; i < a840_request_count; i++) {
            const uint32_t target = a840_requests[i].target_index;
            att_gmem_alloc[target] = &gmem_alloc[a840_best_slot[target]];
         }

         STACK_ARRAY_FINISH(a840_candidate_allocs);
         STACK_ARRAY_FINISH(a840_candidate_slot);
         STACK_ARRAY_FINISH(a840_best_slot);
         STACK_ARRAY_FINISH(a840_order);
      }
      STACK_ARRAY_FINISH(a840_requests);
'''


def _with_lifetime_promotion(source_fragment: str, *, candidate: bool = False) -> str:
    # Preserve the exact indentation of each pinned call. The color and
    # stencil attachment calls use different continuation-column offsets in
    # Mesa; normalizing both to one indent makes the production patch fail.
    baseline_pattern = re.compile(
        r"(?m)^(?P<indent>[ \t]*)att->first_subpass_idx, "
        r"att->last_subpass_idx\);$"
    )
    matches = list(baseline_pattern.finditer(source_fragment))
    if len(matches) != 2:
        raise RuntimeError(
            "expected exactly two pinned baseline attachment calls; "
            f"found {len(matches)}"
        )

    def add_promotion_argument(match: re.Match[str]) -> str:
        indent = match.group("indent")
        return (
            f"{indent}att->first_subpass_idx, att->last_subpass_idx,\n"
            f"{indent}a840_lifetime_promotion, &a840_lifetime_promotion_count);"
        )

    updated, count = baseline_pattern.subn(add_promotion_argument, source_fragment)
    if count != 2:
        raise RuntimeError("could not adapt both pinned baseline attachment calls")
    if not candidate:
        return updated

    updated = updated.replace(
        "uint32_t candidate_count = 0;",
        "uint32_t candidate_count = 0;\n            uint32_t candidate_promotion_count = 0;",
        1,
    )
    old_candidate = "request.first_subpass, request.last_subpass);"
    new_candidate = ("request.first_subpass, request.last_subpass,\n"
                     "                  a840_lifetime_promotion, &candidate_promotion_count);")
    if updated.count(old_candidate) != 1:
        raise RuntimeError("could not adapt the candidate lifetime-promotion call")
    updated = updated.replace(old_candidate, new_candidate, 1)
    old_count = "num_gmem_alloc = candidate_count;"
    new_count = "num_gmem_alloc = candidate_count;\n               a840_lifetime_promotion_count = candidate_promotion_count;"
    if updated.count(old_count) != 1:
        raise RuntimeError("could not preserve the selected plan's promotion count")
    return updated.replace(old_count, new_count, 1)


def patch_source(source: str) -> str:
    if MARKER in source:
        required = (
            f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
            "a840_try_order(true)",
            "a840_try_order(false)",
            "candidate_cost < a840_best_cost",
            "a840_candidate_slot",
            "[A840-FORGE][GMEM-PACK]",
            "A840 FORGE: exact weighted interval partition v1",
            "a840_request_count <= 12",
            "a840_exact_dp",
            "a840_exact_choice",
            "[A840-FORGE][GMEM-EXACT]",
            "a840_exact_promotion_count",
            "promoted=%u",
        )
        if GMEM_MARKER not in source and LIFETIME_MARKER not in source:
            required += (GMEM_MARKER,)
        if LIFETIME_MARKER in source:
            required += ("candidate_promotion_count", "a840_lifetime_promotion_count = candidate_promotion_count",
                         "a840_lifetime_promotion_count = a840_exact_promotion_count")
        missing = [item for item in required if item not in source]
        if source.count(MARKER) != 1 or missing:
            raise RuntimeError("existing A840 GMEM packing patch is incomplete: " + ", ".join(missing))
        return source

    has_lifetime_promotion = source.count(LIFETIME_MARKER) == 1
    has_exact_allocator = source.count(GMEM_MARKER) == 1
    if not (has_lifetime_promotion or has_exact_allocator):
        raise RuntimeError("an explicit A840 GMEM allocator candidate must be installed first")

    if has_lifetime_promotion:
        original_loop = _with_lifetime_promotion(ORIGINAL_REQUEST_LOOP)
        replacement_loop = _with_lifetime_promotion(REPLACEMENT_REQUEST_LOOP, candidate=True)
    else:
        original_loop = ORIGINAL_REQUEST_LOOP
        replacement_loop = REPLACEMENT_REQUEST_LOOP

    lifetime_reset = "a840_lifetime_promotion_count = a840_exact_promotion_count;" if has_lifetime_promotion else ""
    replacement_loop = replacement_loop.replace(
        "/* A840_LIFETIME_PROMOTION_RESET */", lifetime_reset
    )

    if source.count(original_loop) != 1:
        raise RuntimeError(
            "expected exactly one pinned Mesa attachment-allocation loop; "
            f"found {source.count(original_loop)}"
        )

    updated = source.replace(original_loop, replacement_loop, 1)
    required = (
        MARKER,
        f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
        "a840_try_order(true)",
        "a840_try_order(false)",
        "candidate_cost < a840_best_cost",
        "a840_candidate_slot",
        "[A840-FORGE][GMEM-PACK]",
        "A840 FORGE: exact weighted interval partition v1",
        "a840_request_count <= 12",
        "a840_exact_dp",
        "a840_exact_choice",
        "[A840-FORGE][GMEM-EXACT]",
        "a840_exact_promotion_count",
        "promoted=%u",
    )
    if has_lifetime_promotion:
        required += ("candidate_promotion_count", "a840_lifetime_promotion_count = candidate_promotion_count",
                     "a840_lifetime_promotion_count = a840_exact_promotion_count")
    missing = [item for item in required if item not in updated]
    if missing or updated.count(MARKER) != 1 or original_loop in updated:
        raise RuntimeError("post-patch validation failed: " + ", ".join(missing or ["non-unique patch marker"]))
    return updated


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    path = args.mesa_dir / RELATIVE_PATH
    try:
        source = path.read_text(encoding="utf-8")
        updated = patch_source(source)
        changed = updated != source
        if changed:
            path.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] A840 exact interval GMEM packing " + ("installed" if changed else "already installed"))
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
