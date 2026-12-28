# Operator guide

## Deployment assumptions

Use an application-owned directory on a local filesystem with advisory locks,
atomic same-directory rename and working file and directory fsync. Keep the
parent directory durable and restrict access with OS permissions. Use a trusted
path with no symlinks or competing file managers. Engine-owned orphan files
matching the SSTable naming convention can be deleted during open. Use a
separate database per directory. Keep the default sync option on for important
writes. The optional --no-sync mode can lose acknowledged data after system
failure. No filesystem-independent power-loss guarantee is claimed.

## Upgrade from v2

Use scripts/upgrade.py as shown in README.md with both engines closed. It
locks the source, validates the V2 manifest CRC, copies only referenced runs
and the active log, assigns initial tier zero and runs V3 VERIFY on a staging
copy. It rejects a torn source WAL. Publish uses a same-parent rename.
Reserve a new target path exclusively during migration. Never open the same
directory with two engine versions. Preserve the old directory for rollback.

## Upgrade from v1

Close the previous engine. Make a separate backup of its directory. From the
new build folder, substitute your actual paths and use a fresh destination.

```sh
./build/lsm_migrate /path/to/closed-v1 /path/to/new-v3
printf 'VERIFY\nSTATS\nEXIT\n' | ./build/lsmdb /path/to/new-v3
```

The utility locks and reads the old database, merges the original sorted files
with WAL updates, checks every live key after reopening the staging copy and
publishes it by rename. It rejects torn legacy WAL records. A failed conversion
can leave a .migrating directory. Preserve it for diagnosis and use a new
destination when retrying. v1 has no catalog, so missing legacy tables cannot
be detected reliably. Compare counts and sample records against an external
reference. Keep v1 offline during cutover. Reverting to the original directory
loses any writes accepted only by v3.

## Backup and restore rehearsal

1. Issue CHECKPOINT with a fresh sibling path. The destination parent must exist.
   The copy blocks readers and writers during creation. Allow room for a full copy,
   an overlapping compaction and temporary outputs.
2. After success, upload or copy the closed checkpoint to independent storage.
   Never copy a live directory file by file. Keep your only backup closed.
3. Restore to a new local directory from a copy of the checkpoint. Open with v3,
   run VERIFY, compare application-level counts and sample keys, then switch
   the application to the restored path. Test this regularly.
4. A failed operation can leave a .partial staging directory or a published
   destination if the final directory sync failed. Inspect it before reuse.

## Responding to an error

Stop traffic and save the error, software revision, filesystem status and
available disk space. Close the handle. Preserve a byte copy before recovery,
because opening can trim a torn WAL tail and reclaim orphan tables. Correct the
underlying storage issue. Reopen a working copy and run VERIFY. Check the
affected keys before retrying any operation whose result was uncertain. For
checksum failures or missing live files, restore a known-good checkpoint.
Deleting the WAL or rebuilding the manifest from filenames can lose data or
resurrect deletions. An interruption during first-time initialization may leave
only LOCK, active.wal and temporary metadata. Preserve the directory and
initialize a separate fresh path if there were no acknowledged writes.

## Qualification before real traffic

- Establish a target dataset, read/write mix, durability policy, throughput and
  tail latency budget. Measure p50/p95/p99 with the intended filesystem and
  sustained load beyond RAM capacity. Track write amplification and disk space.
- Run the CI matrix on the target revision, including macOS, ASan/UBSan and
  ThreadSanitizer. Exercise file descriptor exhaustion, actual full disks,
  storage I/O errors, power loss and restart loops in a disposable test system.
- Measure checkpoint time and restore time against the application's recovery
  targets. Set up independent backups, metrics export and disk-capacity alerts.
- Review directory permissions, data retention and encryption requirements.
  Use an external service boundary if clients require authentication.
- For large datasets consider partitioned leveled compaction, persisted indexes
  and asynchronous immutable MemTables. Current startup scans all live bytes,
  foreground flushes block access and a large tier promotion can still stall writes.
