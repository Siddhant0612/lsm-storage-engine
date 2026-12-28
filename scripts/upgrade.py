"""Make a v3 database from a closed v2 directory without modifying v2."""
import argparse
import fcntl
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib


def sync(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def upgrade(src, dst):
    src, dst = src.resolve(strict=True), dst.resolve()
    if dst.exists() or src in dst.parents or dst.is_symlink():
        raise ValueError("select a fresh destination outside v2")
    with (src/"LOCK").open("rb") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        data = (src/"MANIFEST").read_bytes()
        body = data[:-4]
        if not body.startswith(b"LSM2\n") or struct.pack("<I", zlib.crc32(body)) != data[-4:]:
            raise ValueError("expected intact v2 manifest")
        lines = body[5:].splitlines()
        manifest = bytearray(b"LSM3\n")
        files = ["active.wal"]
        seen = set()
        for line in lines:
            n, size = map(int, line.split())
            name = f"sst-{n:020}.sst"
            if n <= 0 or n in seen or (src/name).stat().st_size != size:
                raise ValueError("invalid v2 run")
            seen.add(n)
            files.append(name)
            manifest.extend(f"{n} {size} 0\n".encode())
        manifest.extend(struct.pack("<I",zlib.crc32(manifest)))
        with tempfile.TemporaryDirectory(dir=dst.parent, prefix=".upgrade-") as tmp:
            work = Path(tmp)/"db"
            work.mkdir(mode=0o700)
            for name in files:
                if (src/name).is_symlink():
                    raise ValueError("symlink in database")
                shutil.copyfile(src/name,work/name)
                (work/name).chmod(0o600)
                sync(work/name)
            (work/"MANIFEST").write_bytes(manifest)
            sync(work/"MANIFEST")
            cli = Path(__file__).resolve().parents[1]/"build/lsmdb"
            check = subprocess.run([cli, work],input="VERIFY\nSTATS\nEXIT\n",
                                   text=True, capture_output=True, check=True)
            if "discarded tail bytes: 0\n" not in check.stdout:
                raise ValueError("torn source WAL; recover v2 on a separate copy first")
            sync(work)
            if dst.exists():
                raise FileExistsError(dst)
            work.rename(dst)
            sync(dst.parent)
            print("Verified v3 copy at",dst)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("destination", type=Path)
    args = p.parse_args()
    upgrade(args.source, args.destination)
