# Temporal-KV

A persistent, time-versioned key-value store engine written from scratch in C++17.
Every write is versioned by a logical timestamp instead of overwriting the previous
value, so the engine supports **point-in-time ("as-of") reads** and **full version
history** for any key, on top of a real LSM-tree storage layout (memtable, WAL,
SSTables, bloom filters, compaction).

Built to explore how systems like RocksDB/LevelDB and time-travel databases
(Datomic, DynamoDB point-in-time recovery) actually implement MVCC on disk.

## Why this design

A plain hash map or B-tree only ever remembers the latest value of a key. To answer
"what was `user:42`'s balance at logical time 8000?" you need every version kept,
indexed, and mergeable without O(n) rewrites on every write. An LSM-tree fits that
requirement naturally: writes are always sequential appends (fast), and reads fan
out across a small number of sorted, immutable files that bloom filters let you
skip cheaply.

## Architecture

```
put(key, value)
   │
   ▼
[ Write-Ahead Log ] ──durability, replayed on restart──┐
   │                                                    │
   ▼                                                    │
[ Memtable: skip list, ordered by (key asc, ts desc) ] ◄┘
   │  once it crosses a size threshold
   ▼
[ flush() ] ── writes a new immutable SSTable file
   │
   ▼
[ SSTable ]: data section (sorted entries)
             + sparse index (binary-searchable, one entry per key-boundary block)
             + Bloom filter (skip the whole file with O(1) probability check)
   │  once too many small SSTables pile up
   ▼
[ compact() ] ── k-way merges the oldest N SSTables into one, preserving
                  every version (nothing is dropped -- this is a temporal store)
```

**get(key, as_of)**: check the memtable first (writes are monotonically
timestamped, so the memtable always holds the newest data); if not found there,
walk the SSTables newest-to-oldest, using each one's Bloom filter to skip files
that provably don't contain the key, and its sparse index to binary-search
straight to the right disk block instead of scanning the whole file.

**history(key)**: same walk, but collects every version instead of stopping at
the first match -- gives you the full audit trail for a key.

## What's implemented

- Skip-list memtable (expected O(log n) insert/lookup)
- Write-ahead log with crash recovery (replayed on startup)
- Custom binary SSTable format: data section + sparse index + serialized Bloom
  filter + fixed-size footer
- Bloom filters sized per-table via the standard `m = -n·ln(p) / (ln2)²` formula,
  with `k` hash functions derived by double hashing (Kirsch–Mitzenmacher), so
  false-positive rate is tunable (default 1%)
- MVCC: `get(key, as_of_timestamp)` for point-in-time reads, `get(key)` for latest
- Tombstone-based deletes that are still versioned (a delete at ts=50 doesn't
  erase what the key was at ts=40)
- Background-style compaction that merges the oldest SSTables once an L0
  threshold is hit, keeping file count (and thus worst-case read amplification)
  bounded, without discarding history
- 6 correctness tests covering MVCC time-travel, tombstones, flush-then-read,
  compaction correctness, and WAL crash recovery
- A benchmark harness with real latency percentiles and peak RSS measurement

## Benchmark results

Measured on this container (`g++ -O3`, single-threaded), 50,000 keys × 4 versions
each = 200,000 total writes, 256 KB memtable flush threshold:

```
Write throughput:   ~48,000-54,000 ops/sec  (200,000 writes in ~3.7-4.2s)
SSTables after all flushes+compaction: 3     (93 flushes, 30 compactions)

Point read latency (latest value), n=5000:
  p50 = 0.01 ms   p95 = 0.03-0.06 ms   p99 = 0.05-0.11 ms

Time-travel read latency (as-of an earlier snapshot), n=2000:
  p50 = 0.01-0.02 ms   p95 = 0.02-0.03 ms   p99 = 0.04-0.06 ms

Full version-history query (all versions of one key): ~45-60 ms
  (this path is a linear scan across all SSTables + memtable by design --
   it's an audit-trail query, not a hot path, so it isn't index-accelerated)

Peak RSS: ~73 MB
```

**Compaction ablation** (same workload, compaction effectively disabled by
raising the L0 trigger so 93 small SSTables accumulate instead of being merged
down to 3):

```
compaction on  (3 SSTables):   p50 = 0.012 ms   p99 = 0.051 ms
compaction off (93 SSTables):  p50 = 0.006 ms   p99 = 0.035 ms
```

Honest finding: at this scale, Bloom filters already make per-file negative
lookups cheap enough that going from 93 files down to 3 doesn't move point-read
latency much. Compaction's real payoff here is bounding open file handles and
on-disk space growth (93 files vs 3), and it would start dominating latency at
much larger key counts or with slower storage (real SSD/HDD I/O instead of page
cache) where each additional file is an extra seek instead of a cheap in-memory
probe. That's a more accurate and defensible claim than overstating the win --
worth knowing (and being ready to explain) in an interview.

Re-run it yourself: `./build/tkv_bench`.

## Build & run

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j4

./tkv_tests      # correctness tests (6/6 should pass)
./tkv_bench      # benchmark suite, prints the numbers above
./tkv_cli        # interactive REPL, see commands below
```

CLI commands:
```
PUT k v          store a new version of k
GET k [ts]       read k, optionally as-of a logical timestamp (default: latest)
DEL k            tombstone k (versioned -- old values still queryable)
HISTORY k        print every version of k, newest first
FLUSH            force memtable -> SSTable
COMPACT          force compaction of the oldest SSTables
STATS            engine stats (sstable count, flush/compaction counts, clock)
```

## Known limitations / next steps

- Compaction does a full in-memory sort-merge rather than a true streaming
  k-way merge -- fine at this scale, would need to change for datasets larger
  than memory.
- Single-threaded; the skip list and file layout were chosen with concurrent
  readers/writers in mind (this is exactly why LevelDB/RocksDB use skip lists),
  but locking is currently a single coarse mutex.
- No leveled compaction (just L0-style "merge everything over N files") --
  a proper LSM would introduce levels with exponentially larger size targets.
- `history()` is a full scan; a per-key version index would make it fast too.

## Repo layout

```
include/        headers (common types, skip list, WAL, SSTable, engine)
src/            implementations
benchmark/      benchmark harness
tests/          hand-rolled correctness test suite (no external framework)
```
