# Network and monitoring guide

## Native service

The adapter calls a C++ shared library through ctypes. Each request runs
against one shared DB handle. The C++ mutex protects database operations.
There is no CLI subprocess per request. The library is built at
build/liblsm_bridge.so on Linux and macOS, using -dynamiclib on Darwin.

All endpoints require Authorization with the Bearer scheme. GET /health checks
whether the engine can return stats. GET /metrics returns Prometheus text.
POST /v1/kv takes application/json. Example payloads follow.

```json
{"op":"put","key":"user:1","value":"Siddhant"}
{"op":"get","key":"user:1"}
{"op":"scan","start":"user:0","end":"user:9","limit":20}
{"op":"batch","items":[{"op":"put","key":"a","value":"1"},{"op":"delete","key":"b"}]}
{"op":"delete","key":"user:1"}
```

Each line is a separate request. A missing value is JSON null. Keys and
values use UTF-8, and ranges include the lower bound and exclude the upper.
The native API can also store binary values. Use a dedicated UTF-8 database
for network access. The adapter limits requests to 1 MiB, batches to 1,024
operations and scans to 256 rows. Native response fields are limited to
8 MiB combined before JSON encoding. The listener admits 16 concurrent
requests, closes excess connections and applies a ten-second socket timeout.
A slow peer can still occupy a slot. Codes 400, 401, 404, 413 and 503 indicate
invalid input, authorization failure, unknown route, size limit and engine
failure. A timed-out write can already be durable. Verify its effect before
retrying. No automatic mutation retries are performed.

```python
from network.client import Client
db = Client()  # reads LSM_TOKEN
db.batch([{"op":"put","key":"a","value":"1"},
          {"op":"put","key":"b","value":"2"}])
print(db.scan("a", "c"))
db.delete("b")
print(db.get("b"))
```

One shared bearer token grants all read and write operations. The service
exposes no arbitrary filesystem, checkpoint or administrative shell commands.
For a non-loopback bind, provide --cert and --key and use a certificate whose
SAN matches the hostname. The client accepts a CA file and verifies the
certificate. For example, after setting LSM_TOKEN in the service environment,

```sh
python3 network/server.py --bind 0.0.0.0 --db ./service-v3 --cert cert.pem --key key.pem
```

Keep the listener on a private network behind an access-controlled gateway.
The standard-library HTTP adapter is intended for local integration. For
public traffic, add an audited application server, rate limits, identity-based
authorization and managed secrets. Avoid logging credentials and request bodies.

## Local Docker Compose stack

Requires Docker with Compose, bash and OpenSSL. Stop the standalone service
first so port 8787 is available. Run from the repository root.

```sh
bash scripts/stack.sh
export LSM_TOKEN="$(cat .secrets/token)"
export LSM_URL=https://127.0.0.1:8787 LSM_CA=.secrets/cert.pem
python3 network/client.py
curl --cacert "$LSM_CA" -H "Authorization: Bearer $LSM_TOKEN" "$LSM_URL/health"
```

The script creates local credentials and a 30-day self-signed certificate.
The database persists in stack-data/. Keep .secrets/ private. Docker users
able to inspect containers may read environment credentials. The Prometheus
and Grafana data stores are disposable. The dashboard definition is versioned.
Open http://127.0.0.1:3000, sign in as admin with the password in .secrets/admin
and open LSM Engine v3. Check scrape status on http://127.0.0.1:9090/targets.
The dashboard covers GET and mutation rates, WAL and SSTable bytes, table
count, compaction throughput, writer waits and cumulative compaction/flush ratio.
Allow several scrape intervals for rate panels. These are per-process counters.
GET counts point queries only.

To stop the stack, from the root run

```sh
export LSM_TOKEN="$(cat .secrets/token)" GRAFANA_PASSWORD="$(cat .secrets/admin)"
export RUN_UID="$(id -u)" RUN_GID="$(id -g)"
docker compose down
```

To renew certificates, first stop the stack, move the old cert.pem and key.pem
to a private archive outside the project, and rerun the startup script.
Review and update container image versions before any deployment. Container
execution was unavailable in the build environment.
