FROM debian:trixie-slim AS toolchain
ARG TARGETARCH
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl g++ xz-utils && rm -rf /var/lib/apt/lists/*
RUN set -eu; \
    case "$TARGETARCH" in \
      arm64) host=aarch64; sha=b2cf20bc5e8ca2a1c9a15b4d060ab8de51cde47df4c98dd3eb4e7fab755bf4b7 ;; \
      amd64) host=x86_64; sha=a6e2251b0e80035795726afe6b8f5be7c095826ff28434188ce18c4b82f0802b ;; \
      *) echo "Unsupported build host: $TARGETARCH"; exit 1 ;; \
    esac; \
    file="llvm-mingw-20261202-ucrt-ubuntu-22.04-$host.tar.xz"; \
    curl --fail --location --retry 3 "https://github.com/mstorsjo/llvm-mingw/releases/download/20261202/$file" -o "/tmp/$file"; \
    printf '%s  %s\n' "$sha" "/tmp/$file" | sha256sum --check; \
    mkdir /opt/llvm-mingw; \
    tar -xf "/tmp/$file" --strip-components=1 -C /opt/llvm-mingw; \
    rm "/tmp/$file"

FROM toolchain AS build
ARG MODEL_SANITIZERS=address,undefined
WORKDIR /app
COPY assets/ assets/
COPY src/ src/
COPY tests/ tests/
COPY build.sh .
RUN sh build.sh

FROM scratch AS release
COPY --from=build /release/ /
