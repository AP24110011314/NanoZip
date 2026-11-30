# Multi-stage production Dockerfile for NanoZip (EC2 / ECS / container hosts)
FROM ubuntu:24.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    libsodium-dev \
    pkg-config \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

ARG BUILD_JOBS=2
RUN cmake --preset default -DNANOZIP_WERROR=ON -DNANOZIP_BUILD_TESTS=OFF \
    && cmake --build build --target nanozip -j"${BUILD_JOBS}"

FROM ubuntu:24.04 AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    libsodium23 \
    curl \
    gzip \
    bzip2 \
    xz-utils \
    zip \
    unzip \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --create-home --shell /usr/sbin/nologin nanozip

WORKDIR /app
COPY --from=builder /src/build/nanozip /app/nanozip
COPY --from=builder /src/web /app/web

RUN mkdir -p /data && chown -R nanozip:nanozip /data /app

USER nanozip

ENV NANOZIP_HOST=0.0.0.0 \
    NANOZIP_PORT=8080 \
    NANOZIP_HOME=/data \
    NANOZIP_LOG=info

EXPOSE 8080
VOLUME ["/data"]

HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 \
    CMD curl -fsS http://127.0.0.1:8080/api/v1/health || exit 1

ENTRYPOINT ["/app/nanozip"]
CMD ["serve", "--web-dir", "/app/web"]
