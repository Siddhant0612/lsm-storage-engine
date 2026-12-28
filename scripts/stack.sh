#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
mkdir -p .secrets
if [ ! -e .secrets/token ]; then
  openssl rand -hex 32 > .secrets/token
fi
if [ ! -e .secrets/cert.pem ]; then
  cat > .secrets/openssl.cnf <<'CONFIG'
[req]
distinguished_name=dn
x509_extensions=extensions
prompt=no
[dn]
CN=engine
[extensions]
subjectAltName=DNS:engine,DNS:localhost,IP:127.0.0.1
basicConstraints=critical,CA:TRUE
CONFIG
  openssl req -x509 -newkey rsa:2048 -nodes -days 30 -config .secrets/openssl.cnf \
    -keyout .secrets/key.pem -out .secrets/cert.pem
fi
if [ ! -f .secrets/admin ]; then openssl rand -hex 24 > .secrets/admin; fi
export LSM_TOKEN="$(cat .secrets/token)"
export GRAFANA_PASSWORD="$(cat .secrets/admin)"
export RUN_UID="$(id -u)" RUN_GID="$(id -g)"
mkdir -p stack-data
docker compose up --build -d
