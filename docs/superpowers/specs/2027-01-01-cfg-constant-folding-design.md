# CFG constant-folding v1

## Decision
Add a conservative graph optimizer that folds only exact scalar integer and boolean operations whose operands are all known constants, then invokes the existing edge-aware dead-value eliminator.

## Supported operations
u32: add, subtract, multiply, xor, and, or, equal, unsigned-less-than.
bool: logical-not, logical-and, logical-or.
select_u32: fold when its condition and both values are known constants.

## Invariants
- Validate the input graph before any mutation and commit only a fully verified candidate.
- Preserve every basic block, edge, branch condition ID, selection/loop merge marker and phi node.
- Use u32 wraparound semantics; boolean constants remain canonical 0/1.
- Do not fold f32, fold through phi nodes, reassociate operations, apply algebraic identities or change branch structure.
- Run edge-aware DCE after folding; retain all function parameter definitions.
- Reset statistics for every call and return zeroed statistics on failure.

## Algorithm
Build a use index for pure scalar instructions and seed a worklist with u32/bool constants. When a value becomes constant, revisit its users. A user is rewritten to a same-result-ID constant only when all required inputs are known. This monotone worklist avoids relying on basic-block layout and terminates because each instruction is folded at most once. Run DCE on the candidate and publish it only after verification succeeds.

## Deferred
SCCP/branch pruning, phi simplification, CSE, f32 folding, vector and memory operations remain out of scope until their semantics and CFG rewrite invariants are separately specified.
