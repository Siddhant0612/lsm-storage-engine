#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
if [ ! -f .lsm-token ]; then
  python3 -c 'import secrets; print(secrets.token_hex(32))' > .lsm-token
fi
export LSM_TOKEN="$(cat .lsm-token)"
exec python3 network/server.py --db ./service-v3 "$@"
