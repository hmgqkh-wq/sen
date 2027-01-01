# RIFT scalar SSA uniformity analysis

## Purpose

This is a compiler foundation for later Adreno wave-level and uniform-memory
optimizations. It does not issue GPU instructions, alter shader semantics, or
claim a performance gain by itself.

## Input contract

The caller supplies one uniformity seed for each GraphFunction parameter.
A source frontend must derive those facts from Vulkan/SPIR-V semantics:
push constants and draw-uniform state may be subgroup-uniform, while
invocation IDs and per-invocation values are not. The analysis never guesses.
Unknown seeds are not upgraded to uniform without proof.

## Lattice and guarantees

- uniform: proven equal across invocations in the relevant subgroup.
- divergent: may vary across invocations; wave-uniform rewrites are unsafe.
- unknown: no proof either way; consumers must not treat it as uniform.

Constants are uniform. Pure scalar operations propagate operand uniformity.
A select with equivalent arms is independent of its condition. Phi nodes account
for incoming values and branch reconvergence. Structured conditional/switch
regions use the CFG merge target; unstructured regions are conservatively
marked through their reachable successors. Invalid CFGs and incorrect
parameter seed counts fail closed with diagnostics and no partial facts.

The current scalar IR has no memory operations. This pass therefore does not
infer uniform loads, cache behavior, memory aliasing, or subgroup intrinsic
semantics. Those must be added alongside a typed memory/effect model before
uniform-load transformations are enabled.

## Adreno 840 application path

The next compiler steps are to add typed buffer-load operations with explicit
address/value provenance, propagate uniformity through pointer arithmetic,
and only then select a wave-broadcast lowering for uniform loads. Candidate
lowerings must preserve Vulkan memory ordering, descriptor bounds, robustness,
and subgroup participation semantics. Uniformity is an optimization
precondition, not permission to bypass those rules.

The analysis lives in RIFT's own IR and does not link, copy, or call Mesa/Turnip.

## Vulkan SPIR-V BuiltIn facts

The SPIR-V module reflector records BuiltIn decorations on variables and on
interface-block members. The current conservative subgroup-uniform set is
WorkgroupSize, WorkgroupId, NumWorkgroups, SubgroupSize, NumSubgroups,
SubgroupId and DeviceIndex. GlobalInvocationId, LocalInvocationId,
LocalInvocationIndex and SubgroupLocalInvocationId are classified as
subgroup-divergent. Other BuiltIns remain unknown rather than being guessed.

PushConstant reflection separately marks only the base pointer as
subgroup-uniform. It does not claim that a dynamic access chain or a loaded
value is uniform. These source facts are not yet wired to OpLoad lowering;
the next stage must propagate pointer/index uniformity and preserve memory
ordering, access qualifiers and subgroup participation before any wave-broadcast
rewrite is enabled.

## BuiltIn scalar-load lowering

The CFG frontend now lifts direct scalar u32 BuiltIn input loads and constant
component accesses to u32 vec3 Compute BuiltIns into synthetic scalar SSA
parameters. `CfgLoweringResult::parameter_uniformity` carries one explicit
seed for each transformed function parameter, allowing the existing
`analyze_uniformity` pass to classify values originating from the shader.

Supported component indices are compile-time u32 constants in the range [0, 2].
GlobalInvocationId and LocalInvocationId components are divergent;
WorkgroupId, WorkgroupSize and NumWorkgroups components are subgroup-uniform.
Scalar SubgroupSize, NumSubgroups and SubgroupId values are subgroup-uniform;
LocalInvocationIndex and SubgroupLocalInvocationId are divergent. Other
BuiltIns remain unknown.

This is a compiler analysis input transform, not executable entry-point
binding: the emitted helper module validates, but does not yet invoke the helper
or load BuiltIns from a Vulkan dispatch. Dynamic access chains, non-u32 values,
non-BuiltIn pointers, and memory operands on OpLoad fail closed. SSBO/UBO
loads, stores, alias analysis, atomics and Vulkan memory ordering remain a
separate typed memory-IR milestone.

## Descriptor-backed buffer-load provenance

The scalar CFG importer now recognizes a conservative subset of descriptor
backed buffer reads: one directly bound Uniform/StorageBuffer block, explicit
struct member offsets, u32 scalar members or u32 arrays with ArrayStride, and
at most one dynamic array index. It records descriptor set/binding, resource
class, static byte offset, dynamic index SSA ID, stride, fixed array length
when available, and load size in `CfgLoweringResult::buffer_loads`.

For now each imported load is represented in the scalar helper as an opaque
u32 function parameter. The sidecar record preserves the source memory
operation without pretending that it has been emitted as a GPU memory load.
All buffer-loaded values are seeded `unknown`; uniform addresses do not by
themselves prove uniform loaded contents. Extra OpLoad memory operands,
descriptor arrays, multiple dynamic array indices, unsupported types, missing
Offset/ArrayStride decorations and non-u32 loads fail closed. The executable
Vulkan wrapper does not yet bind or execute these descriptor-backed accesses.
A typed memory/effect IR and descriptor-aware backend are still required.

For each extracted buffer load, the frontend also classifies its effective
address separately. A static descriptor plus static offset is uniform; when
there is one dynamic array index, the CFG uniformity pass classifies that index
and records the result as `address_uniformity`. This fact does not upgrade the
loaded value: the value remains unknown until aliasing, write effects, and
Vulkan synchronization semantics are modeled and proven.

## Explicit buffer memory-effect SSA

A restricted descriptor-backed subset imports plain scalar-u32 `OpLoad` and
`OpStore` operations from one Uniform/StorageBuffer block. Reads remain opaque
SSA input parameters; stores remain sidecar effects and are never inserted into
the pure scalar instruction list. Each access records its descriptor, static
byte offset, optional dynamic array index/stride, source block and source
instruction order.

A token chain orders every load/store within a block. Non-entry CFG blocks
receive effect phis whose incoming tokens are the exit tokens of their actual
predecessors. This includes loop back-edges and multi-predecessor joins.
`verify_memory_effect_ssa` reconstructs this graph from source ordering and
CFG edges; it checks block entry/exit tokens, effect chains and phi inputs and
rejects deliberate token corruption. Member-level and descriptor-level
NonReadable/NonWritable access qualifiers are preserved. Stores are accepted
only for writable StorageBuffer locations.

The accepted memory instructions must have no extra SPIR-V memory operands.
Volatile, aligned, non-temporal, availability/visibility, atomics, memory and
execution barriers, alias sets, descriptor-array indexing, robust-buffer
semantics and inter-dispatch synchronization are not implemented. The sidecar
is not yet consumed by the executable wrapper, Vulkan runtime or native A840
backend. Therefore this is a validated frontend/effect model, not GPU memory
code generation.

## SPIR-V memory and execution barriers

The CFG importer now preserves `OpMemoryBarrier` and `OpControlBarrier` when
all scope and Memory Semantics operands resolve to compile-time u32 constants.
The raw execution scope (for control barriers), memory scope and semantics bit
mask are retained without rewriting. Barriers join the same effect-token chain
as buffer loads and stores, including barrier-only functions and CFG phis.
The effect verifier checks barrier kind, scope/mask metadata, source order and
input/output tokens.

This is semantic preservation in the frontend only. RIFT does not yet emit
native A840 barrier packets or Vulkan commands from these records. It does not
yet lower atomics, Vulkan availability/visibility operations, inter-dispatch
dependencies, or memory operands on individual loads/stores. No barrier is
removed, weakened or treated as a no-op by the optimizer.
