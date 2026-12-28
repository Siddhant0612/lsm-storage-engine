# Storage and concurrency design

## Data path

```text
writer -> validate + encode -> WAL append and sync -> Skip List
                                                       |
                                               synchronous flush
                                                       v
reader -> Skip List -> newest run ... oldest run <- MANIFEST
                             |              |
                          heap merge in worker
                                  |
                          publish replacement
```

The DB admits parallel readers and serializes mutations with a shared mutex.
An exclusive advisory file lock prevents another cooperating DB handle from
opening the same directory. A scan holds the reader lock through materialization.
Large scans and integrity checks can delay writers. Fairness depends on the
platform's shared mutex implementation.

## Commit and recovery

Each WAL frame has a 20-byte header. The four ASCII bytes WAL2 precede
little-endian uint32 fields for body length, operation count, body CRC32 and
CRC32 of the preceding 16 header bytes. A frame contains 1 to 65,536 operations
and at most 32 MiB of encoded body. The engine validates a complete batch before
exposing any part to readers. Replay accepts complete valid frames and truncates
an incomplete final header or body. Complete headers with invalid checksums and
bad complete payloads cause open to fail. Recovery cannot distinguish a truncated
log at a valid boundary from a shorter correct file. CRC detects accidental
corruption and provides no tamper resistance.

Each operation uses the original record format. Two little-endian uint32s
store payload length and CRC32. A one-byte flag (1 put, 0 delete) and uint32 key
length precede key and value bytes. Payload maximum is 16 MiB including those
five bytes. Empty keys and values are legal. SSTables begin with LSMSST01, hold
strictly increasing records and end with eight zero bytes. Startup validates
each live table and reconstructs its in-memory Bloom filter and sparse offset
index. A lookup probes at most 32 records per candidate block.

The MANIFEST starts with LSM3 and a newline. Each line contains decimal table
ID, byte count and tier separated by spaces, then a newline. The trailing four bytes are a little-endian
CRC32 of all preceding bytes. File order defines age. IDs identify files only.
A worker can reserve an ID before a concurrent flush publishes a higher ID.
Sorting files by ID at recovery would break this ordering.

1. Flush streams memory into a temporary file, syncs it, renames it and syncs the directory.
2. The new manifest is synced, renamed over MANIFEST and followed by a directory sync.
3. The WAL can now be truncated and synced. Replay of the old complete WAL after
   a process exit between steps 2 and 3 is idempotent.
4. On open the engine validates the manifest, live tables and WAL before cleaning
   engine-named orphan output files. An absent manifest in a nonempty directory,
   a missing active WAL, or a missing live table causes an error.

A failed mutation or maintenance operation poisons the handle. The original
exception is propagated to later calls. Closing and reopening runs recovery.
An acknowledgement lost after a durable WAL append creates an ambiguous result.

## Merge algorithm and costs

An incoming flush has tier zero. With fan-in K (default eight), the worker
selects the oldest contiguous K runs at the same tier. It keeps immutable
references, drops the lock for the heap merge and promotes the output one
tier. Unrelated older runs and all newer runs retain their manifest order.
A single merge may run at once. Foreground flushes can append during it.
A delete must survive when the group has older neighbors. Only a merge
beginning at the oldest run may discard tombstones. Manual COMPACT explicitly
selects every published run. Output writes are buffered in 128 KiB chunks.

This is tiered compaction by merge history. It allows overlapping key ranges.
Each automatic promotion combines K input runs. For a steady stream of equal
flushes with fixed fan-in the number of promotions along a record's path grows
logarithmically. This reduces rewriting of older runs at the expense of extra
read probes and space for old versions. Unlike partitioned leveled compaction,
no key-range overlap planner is involved. The Bloom filters and sparse indexes
still narrow candidate reads.

For N records and T participating tables the heap uses O(N log T) comparisons
and O(T) current entries plus metadata. Scans seek into each input and hold
a shared lock. Point reads probe the memory table first. The native scan API
accepts a result byte budget as well as a row limit.

A normal DB uses a 4 MiB logical MemTable threshold and a WAL trigger at four
times that threshold. The benchmark uses 64 KiB. When a merge is eligible
and the live run count reaches 4K (32 by default), writers wait up to 50
microseconds for the backlog to ease. Actual waits include scheduling and
lock acquisition. At 8K runs they wait for progress without a timeout.
Here K denotes fan-in. Disabling automatic compaction with zero disables
these controls. Stats report wait count, wait microseconds, flush time and
merge time. Overlapping durations cannot be added to compute wall time.
