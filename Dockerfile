# syntax=docker/dockerfile:1

FROM ubuntu:26.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    build-essential \
    cmake \
    git \
    pkg-config \
    python3 \
    libssl-dev \
    libsqlite3-dev \
    libsqlitecpp-dev \
    libpq-dev \
    libmariadb-dev \
    nlohmann-json3-dev \
    librocksdb-dev \
    libgmp-dev \
    libsodium-dev \
    libgflags-dev \
    libxxhash-dev \
    libzstd-dev \
    liblz4-dev \
    libbz2-dev \
    libsnappy-dev \
    zlib1g-dev \
    libjitterentropy3-dev \
 && rm -rf /var/lib/apt/lists/*

# Ubuntu 26.04 ships only the shared yyjson library.  Build a static copy so
# the final binary can be linked with -static.
RUN git clone --depth 1 --branch 0.12.0 https://github.com/ibireme/yyjson.git /tmp/yyjson \
 && cmake -S /tmp/yyjson -B /tmp/yyjson-build \
      -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_SHARED_LIBS=OFF \
      -DYYJSON_BUILD_TESTS=OFF \
      -DYYJSON_BUILD_MISC=OFF \
      -DYYJSON_BUILD_DOC=OFF \
      -DYYJSON_INSTALL=ON \
      -DCMAKE_INSTALL_PREFIX=/usr/local \
 && cmake --build /tmp/yyjson-build -j"$(nproc)" \
 && cmake --install /tmp/yyjson-build \
 && rm -rf /tmp/yyjson /tmp/yyjson-build

# BLS12-381 backend used by the node.
RUN git clone --recursive https://github.com/supranational/blst.git /tmp/blst \
 && cd /tmp/blst \
 && ./build.sh \
 && cp bindings/*.h /usr/local/include \
 && cp libblst.a /usr/local/lib \
 && rm -rf /tmp/blst

COPY ./src /root/src

RUN cmake -S /root/src -B /root/build \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_EXE_LINKER_FLAGS="-static -static-libgcc -static-libstdc++" \
      -DCMAKE_CXX_STANDARD_LIBRARIES="-lsnappy -lbz2 -ljitterentropy -lm -lc" \
 && cmake --build /root/build --target mtjs -j"$(nproc)" \
 && install -m 0755 /root/build/bin/mtjs /usr/local/bin/mtjs \
 && strip /usr/local/bin/mtjs

FROM alpine:3.19

RUN apk add --no-cache ca-certificates

COPY --from=builder /usr/local/bin/mtjs /usr/local/bin/mtjs
COPY ./src/js/ts /mtjs

RUN mkdir -p /mtjs/storage /mtjs/db

WORKDIR /mtjs
ENTRYPOINT ["/usr/local/bin/mtjs"]
