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

- **Allocation.** `std::map` and `BTreeMap` call `malloc` for each node. The Pia map takes an allocator per element type (ADR 0026). Here each one is a bump allocator over a buffer that `main.c` allocates once, sized for `with_capacity n` twice over, so Pia never calls `malloc` in the timed work and never frees a node.
- **Node layout.** `std::map` is a red-black tree with one entry per node. `BTreeMap` has up to 11 entries per node, and the Pia B+ tree up to 8 per leaf. Pia stores its pools as struct of arrays, one array per field.
- **The walk.** C++ and Rust walk with an iterator. Pia has no cursor yet (the walk protocol comes with ADR 0105), so it walks with `first` and then `next m x`, and each step searches down from the root again. That makes the walk O(n log n) where the others are O(n).
- **Overflow.** The sums saturate (`+|`) in Pia, because the verifier has no bound on them. At these sizes they never reach 2^64.

654 of 654 goals prove with the prebuilt `piac`.

## First numbers

These are from the prebuilt `piac` (`0.1.0+930`) in a cloud container (a 4-core Intel Xeon at 2.1 GHz), with the objects linked one by one and not as one unit. C++ was built with g++ `-O3 -std=c++20` and Rust with `rustc -O`. Wall times are for n = 1,000,000, three runs each.

| Program | Wall time (s) |
| --- | ---: |
| pia | 0.98, 0.98, 1.01 |
| cpp | 0.84, 0.90, 0.95 |
| rust | 0.85, 0.83, 0.78 |

[docs/build-times.md](../../../docs/build-times.md) gives the build times. The Pia build proves the ten B+ tree modules as well as the port, so it is far slower to build than the other two.
