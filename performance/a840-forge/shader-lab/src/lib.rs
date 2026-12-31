#![cfg_attr(target_arch = "spirv", no_std)]
#![deny(warnings)]

use spirv_std::{glam::UVec3, spirv};

/// Arithmetic recurrence probe for NIR strength-reduction and loop-unrolling.
#[spirv(compute(threads(64)))]
pub fn affine_lsr_probe(
    #[spirv(global_invocation_id)] global_id: UVec3,
    #[spirv(storage_buffer, descriptor_set = 0, binding = 0)] output: &mut [u32],
    #[spirv(storage_buffer, descriptor_set = 0, binding = 1)] params: &[u32],
) {
    let index = global_id.x as usize;
    if index >= output.len() || params.len() < 4 {
        return;
    }

    let base = params[0];
    let step = params[1];
    let scale = params[2];
    let bias = params[3];

    let mut accumulator = 0u32;
    for iteration in 0..32u32 {
        let induction = base
            .wrapping_add(global_id.x)
            .wrapping_add(iteration.wrapping_mul(step));
        let term = induction.wrapping_add(bias).wrapping_mul(scale);
        accumulator = accumulator.wrapping_add(term);
    }
    output[index] = accumulator;
}

/// Alternating control-flow and arithmetic probe for divergence and scheduling.
#[spirv(compute(threads(64)))]
pub fn divergent_loop_probe(
    #[spirv(global_invocation_id)] global_id: UVec3,
    #[spirv(storage_buffer, descriptor_set = 0, binding = 0)] input: &[u32],
    #[spirv(storage_buffer, descriptor_set = 0, binding = 1)] output: &mut [u32],
) {
    let index = global_id.x as usize;
    if index >= input.len() || index >= output.len() {
        return;
    }

    let mut value = input[index];
    if (global_id.x & 1) == 0 {
        for lane_step in 0..16u32 {
            value = value.wrapping_add((lane_step + 1).wrapping_mul(33));
        }
    } else {
        for lane_step in 0..16u32 {
            value = value.rotate_left(1) ^ lane_step.wrapping_mul(17);
        }
    }
    output[index] = value;
}

/// Strided SSBO probe. The host sweeps stride=1,2,4,... for locality analysis.
#[spirv(compute(threads(64)))]
pub fn memory_stride_probe(
    #[spirv(global_invocation_id)] global_id: UVec3,
    #[spirv(storage_buffer, descriptor_set = 0, binding = 0)] input: &[u32],
    #[spirv(storage_buffer, descriptor_set = 0, binding = 1)] output: &mut [u32],
    #[spirv(storage_buffer, descriptor_set = 0, binding = 2)] params: &[u32],
) {
    let index = global_id.x as usize;
    if index >= output.len() || params.is_empty() {
        return;
    }

    let stride = params[0].max(1) as usize;
    let source_index = index.saturating_mul(stride);
    output[index] = if source_index < input.len() {
        input[source_index].wrapping_add(global_id.x)
    } else {
        0
    };
}

/// Shared-memory reduction probe for work-item order and barrier behavior.
#[spirv(compute(threads(64)))]
pub fn shared_reduce_probe(
    #[spirv(global_invocation_id)] global_id: UVec3,
    #[spirv(local_invocation_id)] local_id: UVec3,
    #[spirv(workgroup_id)] workgroup_id: UVec3,
    #[spirv(storage_buffer, descriptor_set = 0, binding = 0)] input: &[u32],
    #[spirv(storage_buffer, descriptor_set = 0, binding = 1)] output: &mut [u32],
    #[spirv(workgroup)] shared: &mut [u32; 64],
) {
    let index = global_id.x as usize;
    let lane = local_id.x as usize;
    shared[lane] = if index < input.len() { input[index] } else { 0 };
    spirv_std::arch::workgroup_memory_barrier_with_group_sync();

    let mut offset = 32u32;
    while offset > 0 {
        if local_id.x < offset {
            let other = lane + offset as usize;
            shared[lane] = shared[lane].wrapping_add(shared[other]);
        }
        spirv_std::arch::workgroup_memory_barrier_with_group_sync();
        offset >>= 1;
    }

    if local_id.x == 0 && (workgroup_id.x as usize) < output.len() {
        output[workgroup_id.x as usize] = shared[0];
    }
}
