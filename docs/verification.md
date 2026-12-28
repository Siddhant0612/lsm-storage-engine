# V3 verification report

## Comparison under identical local conditions

Three alternating V2 and V3 trials at 100,000 operations per phase on Linux
x86-64, GCC 14.2, Make -O2. Median of the three readings per column. The
temporary filesystem was tmpfs. Both binaries requested WAL fsync and used
64 KiB MemTables, fan-in eight and 100-byte values. Raw logs are under results/.

| Metric | V2 | V3 |
|---|---:|---:|
| PUT operations/s | 20,086 | 114,882 |
| DELETE operations/s | 64,498 | 338,828 |
| Random GET hits/s | 57,942 | 52,006 |
| PUT p99 in microseconds | 10.00 | 74.81 |
| Compaction output in bytes | 230,386,933 | 36,846,546 |
| Flush output in bytes | 14,382,228 | 14,382,228 |

The median compaction output fell by 84%. Median PUT throughput increased
5.72 times. Median GET hit throughput was about 10% lower. PUT p99 rose
as short deliberate waits spread merge pressure across more writes. These
are observations on a shared RAM-backed host. They cannot establish SSD
durability, performance on Apple Silicon or a guaranteed speedup. Reads
occur after manual compaction. Scheduler load, caching and the short sample
can affect measurements. Phase throughput excludes manual maintenance between
phases. Byte counters cover the entire workload including final cleanup.

## Million-operation experiment

See results/v3-million.txt for one run. The final build emitted 543,576,260
compaction bytes and 145,822,612 flush bytes, a 3.73 ratio. The earlier
user-supplied V2 Mac run reported 22,753,572,855 and 145,822,612 respectively,
a 156.04 ratio. These hosts differ. Use scripts/bench.sh on the same machine
to confirm. Ratios exclude log and filesystem metadata traffic.

The first V3 prototype waited at 16 runs. Its maximum observed PUT was about
924 ms. The final policy paces writers at 32 runs and forces progress at 64
for the default fan-in. The observed maximum PUT fell to 78 ms in the single
million-operation trial while p99 rose from 27 to 131 microseconds. This is
a throughput/latency tradeoff. Foreground flush and compaction stalls remain.

## Checks completed

- Make build and all 19 engine test groups, including crash points, rewrite
  budget, randomized mixed updates, tombstone preservation and repeated reopen.
- AddressSanitizer and UndefinedBehaviorSanitizer with leak detection off.
- CLI checkpoint isolation, HTTP authentication, bad request handling, limits,
  Unicode, embedded NUL, atomic batches, six concurrent clients, metrics,
  TLS certificate verification and service restart recovery.
- A V2 fixture with flushed rows, pending overwrite, deletion and unflushed
  insertion migrated successfully. Source file checksums remained unchanged.
- Parsed Compose and provisioning YAML and dashboard JSON. The CMake build,
  hosted CI, Docker images/stack, macOS V3, ThreadSanitizer, leak checks,
  physical disk faults, power loss and extended workloads remain unverified.

## Engine test output

```text
./build/lsm_tests
PASS: tiered deletes, scans and repeated recovery
PASS: compaction rewrite budget
PASS: batch, range and checkpoint isolation
PASS: every incomplete batch prefix and damaged header
PASS: missing/corrupt live files
PASS: atomic reader visibility during background merges
PASS: injected storage errors and fail-stop behavior
PASS: seven forced exit boundaries
PASS: skip-list insert, overwrite, order, tombstone
PASS: WAL reopen and binary keys/values
PASS: abrupt process exit recovery
PASS: torn WAL tail recovery
PASS: WAL checksum corruption rejected
PASS: SSTable indexing, overwrite and compaction
PASS: interrupted flush and compaction simulation
PASS: missing SSTable footer rejected
PASS: randomized operations against std::map
PASS: exclusive directory lock and concurrent writes
PASS: oversized input rejected safely
19/19 tests passed
```
