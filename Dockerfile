FROM gcc:14-bookworm AS builder
WORKDIR /src
COPY src src
COPY include include
COPY Makefile .
RUN make -j2 build/liblsm_bridge.so build/lsmdb

FROM python:3.12-slim-bookworm
WORKDIR /app
RUN useradd -u 10001 -m engine && mkdir /data && chown engine:engine /data
COPY --from=builder /src/build/liblsm_bridge.so /src/build/lsmdb /app/build/
COPY network /app/network
USER engine
EXPOSE 8787
ENTRYPOINT ["python3","network/server.py","--db","/data/store"]
