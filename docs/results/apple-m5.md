# Apple M5 benchmark comparison

Reported by Siddhant from local runs on the same MacBook Air M5. One run per version and dataset size, 100-byte values, WAL fsync enabled, default benchmark settings (64 KiB MemTable). These are embedded-engine microbenchmarks, not HTTP measurements or power-loss guarantees.

| Operations per phase | V2 PUT/s | V3 PUT/s | V2 successful GET/s | V3 successful GET/s | V2 DELETE/s | V3 DELETE/s |
|---:|---:|---:|---:|---:|---:|---:|
| 10,000 | 36,805.31 | 38,990.10 | 71,828.93 | 73,631.53 | 44,944.46 | 51,310.21 |
| 100,000 | 20,062.15 | 45,117.26 | 72,026.29 | 72,544.41 | 40,926.37 | 45,830.47 |
| 1,000,000 | 2,257.39 | 42,133.10 | 68,177.34 | 69,159.69 | 7,772.21 | 41,398.06 |

| Operations per phase | Flush bytes (both versions) | V2 compaction bytes | V3 compaction bytes |
|---:|---:|---:|---:|
| 10,000 | 1,418,244 | 2,513,655 | 2,116,675 |
| 100,000 | 14,382,228 | 234,170,175 | 36,846,546 |
| 1,000,000 | 145,822,612 | 22,753,572,855 | 543,576,260 |

V3 at one million operations: 18.66× PUT throughput, 97.61% fewer compaction output bytes, 3.73× compaction/flush ratio (V2: 156.04×). PUT p50/p95/p99 were 19.88/27.54/83.79 µs; V2 was 22.54/32.71/44.62 µs. Tail latency increased, a trade-off to address. The byte ratio excludes WAL and filesystem metadata writes. Repeated on-device trials and SSD/power-loss qualification are still needed.

See [verification](../verification.md) for separate Linux tests and benchmarks. The original benchmark logs remain on the user's MacBook; this report transcribes the results shared in conversation.
