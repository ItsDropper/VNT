# VNT Compiler Optimization Roadmap

This document tracks implementation work against observable compiler behavior. It is not a claim that planned features already exist.

## Baseline (existing implementation)

- AST-to-HIR lowering with HIR-owned payloads.
- HIR validation and bounded fixed-point optimization.
- Integer/boolean/floating-point constant folding where semantics are defined.
- Conservative constant propagation, including invalidation at control-flow merges, loops, calls, and indirect writes.
- Constant-branch simplification and pruning after unconditional terminators.
- Explicit CFG construction/validation and definite-assignment analysis (`include/vnt/cfg.h`, `src/compiler/cfg.c`).
- Direct HIR traversal by the x86-64 backend.
- Conservative unboxed signed 64-bit locals in the hosted x86-64 backend: integer-only definitions and non-escaping uses are stored as raw scalars; arithmetic and comparison branches use native instructions; self-updates operate directly on their destination register; values are boxed only at dynamic runtime boundaries. Checked overflow branches target shared cold stubs, preserving checked semantics without adding unconditional jumps to the hot path.
- A conservative seven-register allocator assigns eligible scalar locals to the complete Microsoft x64 nonvolatile GPR set other than the frame pointer (`rbx`, `rdi`, `rsi`, `r12`–`r15`), saves/restores assigned registers at function boundaries, and leaves excess or ineligible values in stack slots. Inline-assembly scopes preserve the full set.
- Conservative scalar-function inlining: a direct call to a single-return function is expanded when its arguments are only scalar literals/variable reads and its return expression contains only pure scalar operators over parameters. Calls with side-effecting arguments, local statements, memory operations, recursion, or non-scalar expressions are left untouched. This enables later constant folding and native scalar lowering without changing argument evaluation order.
- Bounded HIR inlining for small (at most 12-node) pure scalar return expressions. Arguments must be scalar literals or variable reads; calls with side effects, memory operations, multi-statement bodies, or larger expressions remain calls. Inlining runs before constant folding and native scalar analysis.
- Zero-argument leaf functions whose complete body is limited to non-global scalar locals and audited native arithmetic/comparisons allocate up to four Windows-x64 volatile registers for their final locals. Those functions avoid callee-saved register pushes; all other scopes retain the preserved-register allocator. Register-resident locals also receive no stack slots.
- Proven-safe signed integer overflow-check elimination for positive constant-step counted-loop induction variables with a literal bound and exactly one loop-body write. A stricter canonical accumulator proof also handles `total = total + i` when both locals start at zero, the loop body is exactly the accumulator update followed by the induction update, and a 128-bit conservative sum bound fits in `INT64_MAX`. Unproven updates retain the existing checked-overflow branch.
- Native unboxed integer expressions support checked signed division and modulo. They use `idivq` directly, branch to cold diagnostics for zero divisors and the `INT64_MIN / -1` overflow case, and avoid boxed runtime arithmetic helpers. Regression tests cover negative truncation semantics and both overflow cases.
- Hosted native executables link the C runtime with GCC `-O3 -flto`, enabling whole-program optimization among runtime translation units; generated assembly remains a normal object boundary.
- Equivalent VNT/C/Rust integer-loop comparison with output validation, warmups, repeated samples, median/min/max, CSV artifact, and a CI workflow. The three implementations execute the same 20 × 1,000,000 iteration workload; VNT expresses the loop update through a tiny pure helper that the HIR inliner removes.
- **Implemented on this branch:** safe literal unary folding for boolean NOT and integer/floating negation; integer minimum negation and unsupported/memory-affecting unary operations are intentionally left unfolded. Regression tests cover boolean NOT, integer negation, floating negation, and signed-negation overflow.
- **Implemented on this branch:** CFG construction folds branches whose condition is a literal boolean, then prunes the dead arm. The CFG verifier now checks terminator-specific instruction, condition, and successor invariants, including synthesized jumps. Tests cover dead-arm pruning and the synthetic jump representation.
- **Implemented on this branch:** backward variable liveness analysis computes `live_in`/`live_out` to a fixed point from CFG successors, block uses, and definitions. It exposes name-based queries and explicit cleanup, with tests for live-before-definition, live-through-definition, live-at-read, and dead-after-final-read. This is analysis infrastructure for future liveness-aware allocation; the hosted backend currently has a conservative four-register scalar-local allocator, not a general SSA register allocator.
- Runtime benchmark harness in `benchmarks/run.ps1`, including output checks, warmups, repeated timing, medians, and CSV output.

## Implementation sequence

### Phase 0 — correctness and measurement (current gate)

Current branch delta: safe unary literal folding and constant-boolean CFG branch simplification are implemented with invariant tests. CFG already exists in the repository; the next architectural task is to extend it with verified analysis data rather than duplicate its builder.

- Keep every optimization covered by both HIR-level invariants and compile-and-run tests.
- Preserve overflow behavior: never fold signed overflow into a wrapped result when the language traps or leaves the operation unfolderable.
- Treat calls, raw pointers, references, indirect assignments, and memory effects conservatively.
- Capture benchmark results before and after compiler changes on the same machine and toolchain.
- Report runtime, executable size, compile time, and correctness separately. Do not claim a speedup from a single run.

### Phase 1 — CFG and SSA foundation

- Introduce an explicit basic-block representation with predecessor/successor edges.
- Define stable value IDs and explicit terminators before implementing SSA.
- Add dominance information and verified phi-node placement.
- **Completed groundwork:** backward CFG liveness (`vnt_cfg_compute_liveness`) is now available to later register allocation and dead-store analysis.
- Add verifier tests for malformed edges, unreachable blocks, dominance violations, and invalid phi inputs.
- Keep the current HIR pipeline as the supported path until the new representation passes differential tests.

### Phase 2 — safe scalar optimization

- Dead-code elimination based on explicit side-effect classification.
- **Implemented on this branch:** conservative straight-line copy propagation for local values. Variable-to-variable initializers and direct assignments are redirected to their original source, including flattened copy chains. A write to either the alias or its source invalidates dependent facts; calls, branches, loops, inline assembly, and indirect writes remain barriers. HIR invariant tests use dynamic string values so this is not merely literal constant propagation.
- Sparse conditional constant propagation.
- Common-subexpression elimination only when operands and memory effects make reuse sound.
- Algebraic simplification constrained by VNT's exact integer, floating-point, and evaluation semantics.
- Differential tests comparing optimized and unoptimized observable output.

### Phase 3 — backend quality

- Liveness analysis and register allocation.
- Instruction selection/combining and reduced redundant loads/stores.
- Calling-convention tests for both Windows x64 and System V AMD64 where supported.
- Assembly inspection tests for specific properties, backed by runtime tests rather than used as the sole correctness gate.

### Phase 4 — interprocedural optimization

- Small-function inlining with code-size limits.
- Interprocedural constant propagation and dead internal-function elimination.
- Link-time optimization only after module boundaries and symbol visibility are explicit.

### Phase 5 — loops and profiles

- Loop-invariant code motion and induction-variable simplification after CFG/SSA verification.
- Profile-guided optimization only after profile format/versioning, deterministic fallbacks, and representative workloads exist.

## Acceptance criteria for every pass

1. A focused regression test demonstrates the intended transformation.
2. Negative tests prove unsafe cases are not transformed.
3. The optimized HIR passes structural validation.
4. End-to-end compiled programs preserve expected output and exit status.
5. The benchmark suite remains correct; performance claims include repeated measurements and toolchain/environment details.
6. If a pass increases runtime or code size materially, its heuristic or default enablement is reconsidered.

## Non-goals for the first optimization milestone

- Do not replace the compiler pipeline wholesale.
- Do not assume pointers never alias.
- Do not treat `volatile` as a substitute for atomics or memory ordering.
- Do not enable aggressive loop transforms or PGO without correctness and measurement infrastructure.
- Do not claim SSA, register allocation, LTO, or PGO support until they are implemented and tested.
