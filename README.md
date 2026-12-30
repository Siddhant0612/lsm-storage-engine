# LSM Engine V3.0

A C++17 embedded key-value engine with an optional HTTP service and Python SDK.
V3 targets the repeated full rewrites observed in V2. Background compaction now
merges adjacent runs of equal rank. An explicit COMPACT still rewrites all
published runs. See [measurements](docs/verification.md) for results and limitations.

## Benchmark results on Apple M5

| One million operations per phase | V2 | V3 |
|---|---:|---:|
| PUT/s | 2,257 | 42,133 |
| Successful GET/s | 68,177 | 69,160 |
| DELETE/s | 7,772 | 41,398 |
| Compaction output | 22.75 GB | 543.58 MB |
| PUT p99 | 44.62 µs | 83.79 µs |

The tiered compaction design improved PUT throughput by **18.7×** and reduced
compaction output by **97.6%** in these single-run embedded microbenchmarks.
WAL fsync was enabled; results do not establish physical power-loss durability
or public service performance. P99 latency increased.
See [Apple M5 results](docs/results/apple-m5.md) and the
[verification report](docs/verification.md) for workload details and limitations.

## Start on macOS or Linux

Use a C++17 compiler, Make and Python 3.9+ with ctypes and ssl. The Python
service and client use the standard library. Open Terminal in the extracted folder.

```sh
make -j4
make test
make integration
```

To use the embedded CLI, run `./build/lsmdb ./data-v3`. To use the network
service, run the following from the project root in terminal A.

```sh
bash scripts/start.sh
```

This generates a private local token in .lsm-token and opens ./service-v3 on
127.0.0.1:8787. In terminal B, from the same folder, run

```sh
export LSM_TOKEN="$(cat .lsm-token)"
python3 network/client.py
curl -fsS -H "Authorization: Bearer $LSM_TOKEN" http://127.0.0.1:8787/metrics
```

The client writes demo:name, reads it back and runs a range scan. Stop the
service with Ctrl+C. Only one process can own the same database directory.
The CLI, server, Docker demo and temporary benchmark use separate directories.

## Bring forward your V2 data

Close V2, make a backup and use a fresh output directory. This example assumes
both projects are siblings in Downloads. V2 and V3 use different manifests.

```sh
python3 scripts/upgrade.py ../lsm-engine-v2/data-v2 ./from-v2
./build/lsmdb ./from-v2
```

Use GET name, GET university, VERIFY and EXIT. To serve the migrated copy run
`bash scripts/start.sh --db ./from-v2` after exiting the CLI. Keep the
original V2 directory until you have verified your application data.

## Measure the change

```sh
bash scripts/bench.sh
```

This writes results/run-10000.txt, run-100000.txt and run-1000000.txt. It keeps
the original 64 KiB benchmark MemTable, 100-byte values, sync mode, seeded
lookups and explicit compactions between phases. Compare compaction bytes,
stall time, p99, maximum latency and throughput. Use the same Mac, power mode,
filesystem and background workload. The benchmark bypasses HTTP.

## Deployment and maintenance

- [HTTP API, Python SDK, TLS, Docker Compose and Grafana](docs/service.md)
- [Recovery, migration and checkpoints](docs/operations.md)
- [Data structures, wire-on-disk layout and merge rules](docs/design.md)
- [Tests, benchmark logs and open risks](docs/verification.md)

For a local Docker demo stop the native server and run `bash scripts/stack.sh`.
This starts the TLS service, Prometheus and a provisioned Grafana dashboard.
Use a trusted development network. No public deployment is assumed.

For a separate CMake build use `cmake -S . -B build-cmake`, then
`cmake --build build-cmake --parallel 4` and
`(cd build-cmake && ctest --output-on-failure)`. The Python adapter expects
build/liblsm_bridge.so, so use Make for the quick start.

## Scope

Single host, one writer, concurrent readers, one background merge worker.
No distributed consensus, online replication, record-level access control,
snapshot transactions or encryption at rest. Foreground flushes, startup
index reconstruction and long scans can still delay requests. Qualify the
engine on the target hardware before relying on it for important data.
