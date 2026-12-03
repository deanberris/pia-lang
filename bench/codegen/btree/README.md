# btree

Ordered maps (#666, [ADR 0092](../../../docs/adr/0092-maps-and-sets.md) step 7): `Pia.Mem.BtreeMap` against C++'s `std::map` and Rust's `BTreeMap`, on one workload written for this benchmark. With `n` keys, key `i` is `i * 2654435761 mod 2^32`, which is a bijection, so the keys are distinct and spread out:

1. `n` inserts of key `i` with value `i`,
2. `n` hits, adding up the values found,
3. `n` misses, the keys of `n .. 2n`, counting any found (0),
4. a walk in key order, counting the keys and adding them up,
5. erases of every even `i`, counting them, then the size left.

Each program prints those six numbers. The benchmark input is n = 1,000,000, the instruction count runs n = 10,000, and the test runs n = 2.

| Program | Source |
| --- | --- |
| `btree_pia` | [btree.pia](btree.pia), linked with its library modules as one unit (`pia_link`) and called from [main.c](main.c) |
| `btree_cpp` | [btree.cpp](btree.cpp), `std::map<uint32_t, uint64_t>` |
| `btree_rust` | [btree.rs](btree.rs), `std::collections::BTreeMap<u32, u64>` |

## How the programs differ

- **Allocation.** `std::map` and `BTreeMap` call `malloc` for each node and free it on erase. The Pia map takes an allocator per element type (ADR 0026). For now each one is a bump allocator over a buffer that `main.c` allocates once, so the Pia map never frees (see below).
- **Node layout.** `std::map` is a red-black tree with one entry per node. `BTreeMap` has up to 11 entries per node, and the Pia B+ tree up to 8 per leaf. Pia stores its pools as struct of arrays, one array per field.
- **The walk.** C++ and Rust walk with an iterator. Pia has no cursor yet (the walk protocol comes with ADR 0105), so it walks with `first` and then `next m x`, and each step searches down from the root again. That makes the walk O(n log n) where the others are O(n).
- **Overflow.** The sums saturate (`+|`) in Pia, because the verifier has no bound on them. At these sizes they never reach 2^64.

654 of 654 goals prove with the prebuilt `piac`.

## Not comparable yet

The Pia map here never frees: its bump allocators keep every node, `erase` leaves a dead node unused, and growing the pools keeps the old ones. `std::map` and `BTreeMap` free each node as it goes. So no numbers are published until the Pia side does the same memory work: erase gives its nodes back to a free list in the pools, insert reuses them, the pools grow from a small capacity through an allocator that takes the old ones back, and the map starts as small as the others do.
