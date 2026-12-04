# 106. Senders and receivers: one protocol for sequential, parallel and async pipelines

Date: 2026-12-02

Status: Accepted (Dean, 2026-12-02)

Builds on [ADR 0027](0027-coroutines-and-race-freedom.md) (tasks, `@linear`, protocol checking), [ADR 0060](0060-spread-v0-ownership-and-runtime.md) and [ADR 0086](0086-spread-collectives.md) (`spread` and its collectives), [ADR 0089](0089-shared-loop-invariants.md) (a spread proved equal to its sequential loop) and [ADR 0105](0105-ranges-walks-and-set-operators.md) (views and the range DSL).

## Context

Dean (2026-12-02), on ADR 0105's range DSL: "We need to formalise the protocol to account for fork/join as well -- we may need to model sources and sinks directly or go straight to Sender Receiver." He chose Sender/Receiver, with views as its synchronous case, on a card the same day.

ADR 0105's views are pull: a consumer asks for the next element. Pull joins well (`zip`, a merge) and forks badly, since a tee into two consumers must buffer. A push model of sources and sinks is the reverse. Two models would need a bridge. Sender/Receiver (C++26's `std::execution`, P2300) is one model that covers a call that completes in place, a parallel bulk operation and an asynchronous one, and it carries errors and cancellation on channels of their own.

## Decision

### 1. The protocol

A **sender** describes work and does nothing until it is connected to a **receiver** and started. A receiver has three completions, and exactly one of them is called, exactly once:

- `value r x`: the work produced `x`;
- `error r e`: it failed with `e`, as `oom`;
- `stopped r`: it was cancelled.

In Pia these are concepts. `Sender s t e` describes work that completes with a `t` or an error from the set `e`. `Receiver r t e` has the three completions. A receiver is `@linear` (ADR 0027), and each completion takes it `moved`, so "exactly once" is a build-time check with no new rule: a path that completes twice uses a moved value, and a path that never completes leaves a linear value undropped.

### 2. Views are senders that complete in place

A view of ADR 0105 is a sender whose `start` runs the walk in the caller's thread and completes before it returns. Its adaptors are sender adaptors. So the sequential pipeline, its fusion into one loop and its proofs are unchanged; they are the synchronous case of this protocol.

### 3. Errors travel on the error channel

An operation that may fail inside a pipeline, as `extend` growing a container, completes with `error` instead of needing `?` at that point. The pipeline's error set is the union of its stages' sets, in its type, and the one place that handles it is where the pipeline is run:

```
let n = run (a & b |> map (let (x) => x.id) |> into out) ? in
```

So no operator in the middle of a pipeline fails where it is written, which is ADR 0105's rule for operators, carried to every stage.

### 4. Fork and join, proved equal to the sequential fold

- `fork v k` splits a view into `k` parts that do not overlap, whose union is `v`.
- `spread` over a forked sender is the bulk sender: each part runs as one iteration, on the existing runtime (ADR 0060).
- `join op` combines the parts' results.

A join is a fold, and it equals the sequential fold only if `op` is associative, with an identity, and also commutative when the parts may finish in any order. So `join` requires `op` to meet `Monoid` (or `Commutative_monoid` for unordered completion), a concept whose laws are proved for each instance, as every concept's are. The theorem the library proves once is:

```
join op (spread f (fork v k)) = fold op (map f v)
```

This is ADR 0089's proof that a spread equals its sequential loop, generalised from one program to every pipeline. An `op` with no proved laws, as floating-point `+` without `@fp(reassoc)`, cannot be joined in parallel. The error names the law that failed and offers the sequential `fold`.

A fork that writes, as `v ~> d` from many parts into one container, needs the parts' writes to be disjoint. It goes through `@owns` (ADR 0060), or through a join that merges per-part containers, which is a `Monoid` on containers under `|`.

### 5. Placement is a scheduler

A **scheduler** gives a sender that completes on some execution resource. `on cpu`, `on gpu` and `@place(auto)` (ADR 0068) are schedulers, and `transfer s sch` moves the rest of a pipeline onto one. A placed pipeline can fail at run time, if there is no GPU, which is its error channel's `Gpu_unavailable`, as for a placed spread today.

### 6. Async

A coroutine (ADR 0027) awaits a sender: `wait s` suspends until `s` completes, then returns its value, raises its error or propagates `stopped`. Tasks, channels and pipelines then compose through one protocol. A lock held across `wait` stays the compile error it is.

### 7. The sequential case lowers to one fused, vectorised loop

Dean (2026-12-02): "We need to make this so that the sequential case still lowers to a fully fused data pipeline with auto-vectorisation, hoisting, buffering, etc." The protocol must cost nothing there, and that is guaranteed by construction and checked, not left to LLVM:

- **No protocol at run time.** A synchronous sender, its receiver and its operation state are concrete types, so `connect` and `start` are direct calls on stack values that inline away, as a lambda's call does (ADR 0044). A pipeline whose every stage is synchronous lowers to one loop with no completion calls left in it.
- **Structured ops before LLVM.** Each adaptor lowers, through `@lower` (ADR 0065), to a structured MLIR op whose meaning is its Pia body: `map` and `zip` to an elementwise `linalg.generic`, `fold` and `join` to a reduction, `filter` to a masked compaction. Adjacent elementwise stages are fused in MLIR, where it is a structural rewrite, before LLVM sees a loop.
- **Vectorisation from proved laws.** A reduction may be reassociated into vector lanes only when its `op` meets `Monoid` (section 4), so the same proved law licenses both the parallel join and the SIMD reduction. Float `+` vectorises only under `@fp(reassoc)`, as today.
- **Hoisting from purity.** A lambda with no `inout` capture is pure (ADR 0044), so anything in it that does not depend on the element is computed once, before the loop. A capture's value is fixed while the view lends, which the loan rule proves.
- **Buffering in tiles.** A stage that changes the element count, as `filter`, or a source whose elements are not contiguous, as a hash table's occupied slots, runs in tiles of a fixed size. Each tile is compacted into a small buffer on the stack, and the stages after it run vectorised over that buffer. For the dense hash map the walk scans its tag bytes 16 or 32 at a time and compacts the occupied indices, so a walk over a sparse table costs a vector compare per group, not a branch per slot. The tile size is a constant of the target (ADR 0091's tiles), never an allocation.
- **Pipeline breakers are explicit.** A stage that needs all its input first, as a sort, or a set operator probing a hash set, is named in the pipeline. Only `into` and `extend` allocate.

A lint, `unfused`, fires when a sequential pipeline does not lower to a single loop, naming the stage that broke it and why, such as a boxed lambda (ADR 0046) or a stage with no structured lowering, as `box_dispatch` does for boxes. **The bar is the hand-written Pia loop** (Dean, 2026-12-02): "I want these pipelines to be as optimal as hand-written Pia loops so that code written with the DSL is either at par or more optimal than the hand-written Pia." So every pipeline in the benchmark suite has a twin, the same computation written as plain Pia loops by hand, proved to the same contract. ADR 0099's codegen benchmark counts both, and a gate fails when the pipeline's instructions or its object size exceed its twin's, as counters gate today; run times are reported beside them. The DSL may beat its twin, since its laws license vectorising that a hand loop must earn with an `@fp` licence or an invariant, but may never lose to it. The twins also give proof cost: a pipeline's contract follows from the adaptor laws, so it should cost fewer goals than its twin's loop invariants, and both are reported. The same pipelines are compared with C++ ranges and Rust iterators, with build times.

## Steps

1. The concepts `Sender`, `Receiver` and `Scheduler`, the linear completion check, and views as synchronous senders (section 2), with `run`.
2. The error channel through the range DSL's stages (section 3), and the lowering of section 7: structured ops, fusion, tiles, the tag scan for hash tables and the `unfused` lint.
3. `fork`, `join` and `Monoid`, with the join theorem proved once in the library, and `spread` as the bulk sender (section 4).
4. Schedulers over the existing CPU and GPU placement (section 5).
5. `wait` on a sender in coroutines, once ADR 0027's tasks are built (section 6).

**Steps 1 and 3 as built (2026-12-03).** `lib/Pia/Exec.pia` holds both. A receiver is a `@linear` record whose completions take it `moved`, so completing it twice or on only some paths is the existing linear error (`tests/std/exec_errors.pia`). The synchronous sender's `start` returns a `completion t e`, so senders and `run` need no closures. `Monoid`'s `empty` is a value, so concepts gained value requirements, and values with no parameters may be overloaded by their types. `fork` writes cut points rather than computing `i * n / k`, which kept Z3 off nonlinear bit-vector goals. The join theorem, `join_fold`, and `reduce` are proved once for every monoid and every mapped function; the recursive lemmas over a function argument are still proved again at each importer's instance, where they also hold. A law that fails at an instance is named at that instance's first function (`tests/std/exec_laws.pia`). Views as senders wait on ADR 0105's `Iterable`, and step 2 follows them.

## Consequences

- One protocol covers sequential, parallel and async pipelines; a view is its simplest case and costs nothing more than it did.
- "Exactly one completion" is the linear check Pia already has, not a new analysis.
- A parallel join is proved equal to the sequential result, or is a build-time error naming the missing law.
- Errors leave the middle of pipelines, so `?` appears once, where a pipeline runs.
- The sequential case is one fused loop, vectorised where a proved law allows, or a lint says which stage stopped it, and a gate keeps every benchmarked pipeline at or below its hand-written twin.
