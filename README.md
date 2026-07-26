# Memory Level Parallelism

Measures **memory level parallelism (MLP)**: how many memory requests a *single*
core can keep outstanding at once. The limit comes from miss-handling resources
(MSHRs / line-fill buffers at each cache level, plus the load queue and reorder
window), and it differs by level of the hierarchy.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/mlp > results.csv        # ~65 s; progress and the answer go to stderr
```

**stdout is always CSV**, one row per (buffer, K), with a single header line:

| column | meaning |
|---|---|
| `buffer_bytes` | buffer size for this sweep |
| `chains` | K, the number of independent chains |
| `step_ns` | time for one round — one dependent load per chain. **Flat as K rises means the hardware is overlapping; rising means it is saturated.** |
| `per_access_ns` | `step_ns / chains`, the effective cost per access |
| `concurrency` | `chains * solo_latency_ns / step_ns` — requests genuinely in flight. **This is the answer.** |
| `gbytes_per_s` | cache lines pulled in per second |
| `solo_latency_ns` | the K=1 baseline, median of the samples taken across this sweep |
| `solo_min_ns`, `solo_max_ns` | spread of those samples; every `concurrency` divides by the median, so a wide spread means a proportionally uncertain column |

stdout is the only output; stderr carries nothing but argument errors. Finding
the plateau is left to whatever reads the CSV — it is the largest `concurrency`
for a given `buffer_bytes`, and the knee is the first row within a few percent
of it.

## The experiment

**K-way pointer chase.** A buffer of fixed size is linked into one random
cycle. `K` pointers are placed on that cycle `nodes/K` apart, and each round
advances all `K` of them:

```
p0 = *p0;  p1 = *p1;  ...  pK-1 = *pK-1;   // K independent dependent-loads
```

Within a chain each load must wait for the previous one — that is the serial
latency. Across chains there is no dependence, so the core may have up to `K`
misses in flight and no more. `K` is therefore a *dial on the demanded
concurrency*, and the machine's response tells us how much it can actually
supply.

Because the chains always advance in lockstep they stay exactly `nodes/K` apart:
they never collide, never share a node, and the buffer size stays constant as `K`
varies. That last property is what makes the sweep a controlled experiment —
only concurrency changes, not cache pressure.

**Reading the result (Little's Law).** With `L₁` the unloaded latency measured
at `K=1`, and `L(K)` the per-chain step latency at `K` chains:

```
concurrency(K) = K · L₁ / L(K)
```

If the core overlapped all `K` misses perfectly, `L(K)` would equal `L₁` and
concurrency would be `K` — the `y = x` line. Once the miss handling resources
are exhausted, each extra chain queues instead of overlapping, `L(K)` grows in
proportion to `K`, and the curve flattens. **The plateau height is the MLP.**

## Controlling for the things that fake MLP

- **Hardware prefetch.** A prefetcher hides misses and makes latency look low
  and concurrency look high without any of it coming from the core's miss
  handling. The cycle is a uniform random permutation, so there is no stride to
  lock onto. This matters more than it sounds: an earlier version walked the
  cycle densely within one page at a time to limit TLB misses, and on an M2 Pro
  at 64 MB it reported a 12–18 ns "latency" against 67–100 ns for the global
  random order — the region prefetcher was fetching each page ahead of the
  chase. Anything short of a global permutation risks measuring the prefetcher.
- **Dead code.** Every kernel returns a checksum of the final pointers, which is
  stored to a `volatile` sink. Nothing can be elided.
- **Loop overhead between the loads.** The chain pointers live in a `vector`, so
  each round costs a load of the pointer and a store back on top of the chase
  load itself. That is invisible against a ~350-cycle DRAM round and a ~19-cycle
  L2 round, but it is *not* invisible against a ~3-cycle L1 round: measured
  against a version that pins K pointers in registers (K as a template
  parameter), L2 and DRAM agree to within noise while **L1 reads 3.7 instead of
  5.1**. Treat the 16 K row as a floor.
- **A noisy baseline.** Every concurrency figure divides by the K=1 latency, so
  one bad sample would scale the whole column. It is re-measured every 5 steps of
  the sweep and the median is used; the printed spread shows how steady it was.
- **Scheduler noise.** Each point is the minimum over 5 trials, so a migration or
  an interrupt lands in a discarded trial. On macOS the thread requests
  `QOS_CLASS_USER_INTERACTIVE` to prefer a P-core; on Linux it pins to CPU 0.
- **Page faults.** The arena is memset before use, so no measured trial takes a
  soft fault.
- **Structural bugs.** The order is a shuffled `iota`, so it contains every node
  exactly once and linking `order[i] -> order[i+1]` with a wrap is a single cycle
  by construction — a chase cannot short-circuit into a cache-resident subset.

**Known confound: address translation.** A global random walk over a large
buffer exceeds TLB reach, so most accesses also take a page walk. Page walks are
themselves memory accesses and consume concurrency, so the DRAM-level number is
really "MLP for demand misses *including* their translation" — honest for real
pointer-chasing workloads, but not a pure MSHR count.

It also makes the DRAM baseline genuinely unstable. Watch the printed spread: at
16 K–4 M the six baseline samples agree to within 2% (`5.35-5.46 ns`), but at
64 M they range over `55.84-110.30 ns` — a factor of two *within a single run*.
The L1 and L2 numbers are therefore solid; **treat the DRAM concurrency figures
as roughly ±25%.** Backing the buffer with large pages (`MAP_HUGETLB` on Linux)
is the fix, and would separate miss concurrency from translation concurrency.

## Sample result — Apple M2 Pro (P-core)

Peaks computed from the CSV, not by the program:

| buffer | resident in | unloaded latency | baseline spread | peak concurrency |
|---|---|---|---|---|
| 16 K  | L1d  | 0.88 ns | 0.87–0.93 | 3.7 (floor, see above) |
| 256 K | L2   | 5.54 ns | 5.32–5.72 | 9.7 |
| 4 M   | L2   | 5.75 ns | 5.56–6.46 | 9.8 |
| 64 M  | DRAM | 87.5 ns | 50.1–113.0 | 26.9 |
| 512 M | DRAM | 115.8 ns | 65.2–120.2 | 28.7 |

Three distinct regimes: ~5 concurrent L1 hits (load-port bound), ~9–10
outstanding L2 accesses, and ~25–30 outstanding memory accesses, the last
sustaining ~31 GB/s from a single core. Absolute latencies drift with thermal
state — an hour of back-to-back runs moved the L2 baseline from 5.5 to 7.0 ns —
so only compare figures from one sitting.

## Options

| flag | meaning |
|---|---|
| `--buffer-sizes L` | comma list of buffer sizes to sweep (default `16k,256k,4m,64m,512m`) |
| `--max-chains N` | highest `K` in the sweep (default and max 64) |

## Layout

`src/mlp.cpp`, ~195 lines: the chase loop, the buffer and cycle construction, the
K sweep with its calibration, and a small CLI. No templates — `chase()` takes a
`vector<char*>` and walks it. The program measures and prints; it does not
interpret.

## Extensions worth making

- **Stores and RFOs** — a store-based chase measures a different (usually
  smaller) set of buffers than loads.
- **Explicit prefetch distance** — replace the demand loads with
  `__builtin_prefetch` at varying depth to separate MSHR capacity from ROB
  capacity.
- **Large pages** — `MAP_HUGETLB` on Linux removes the page-walk confound and
  isolates pure miss concurrency.
- **Multi-core scaling** — run the sweep on `N` cores at once to find where the
  per-core MLP limit gives way to a shared fabric or DRAM bandwidth limit.
