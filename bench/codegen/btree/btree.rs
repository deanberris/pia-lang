// The B+ tree benchmark's workload (#666) on std's BTreeMap: n inserts of
// key key(i) with value i, n hits, n misses, a walk in key order, and erases
// of every even i, printing the same six numbers as the Pia port.

use std::collections::BTreeMap;

fn key(i: u64) -> u32 {
    i.wrapping_mul(2654435761) as u32
}

fn main() {
    let n: u64 = std::env::args().nth(1).map_or(1000, |a| a.parse().unwrap());
    assert!((1..=10_000_000).contains(&n));
    let mut m: BTreeMap<u32, u64> = BTreeMap::new();
    for i in 0..n {
        m.insert(key(i), i);
    }
    let (mut hits, mut misses, mut seen, mut sum, mut erased) = (0u64, 0u64, 0u64, 0u64, 0u64);
    for i in 0..n {
        if let Some(v) = m.get(&key(i)) {
            hits += v;
        }
    }
    for i in 0..n {
        if m.contains_key(&key(i + n)) {
            misses += 1;
        }
    }
    for (k, _) in &m {
        seen += 1;
        sum += *k as u64;
    }
    for i in (0..n).step_by(2) {
        if m.remove(&key(i)).is_some() {
            erased += 1;
        }
    }
    println!("size {}\nhits {}\nmisses {}\nseen {}\nsum {}\nerased {}", m.len(), hits, misses, seen, sum, erased);
}
