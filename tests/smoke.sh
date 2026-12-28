#!/usr/bin/env bash
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
./build/lsmdb "$tmp/live" <<COMMANDS
BEGIN
PUT a "first value"
PUT b old
COMMIT
FLUSH
BEGIN
DELETE b
PUT c third
COMMIT
CHECKPOINT "$tmp/copy"
PUT a later
VERIFY
EXIT
COMMANDS
printf 'GET a\nGET b\nGET c\nVERIFY\n' | ./build/lsmdb "$tmp/copy" > "$tmp/results"
grep -Fq '> "first value"' "$tmp/results"
grep -Fq '> KEY_NOT_FOUND' "$tmp/results"
grep -Fq '> "third"' "$tmp/results"
printf 'GET a\n' | ./build/lsmdb "$tmp/live" > "$tmp/results"
grep -Fq '> "later"' "$tmp/results"
echo "CLI checkpoint isolation passed"
