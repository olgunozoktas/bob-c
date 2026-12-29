FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    clang \
    lld \
    cmake \
    ninja-build \
    binaryen \
    cbmc \
    python3 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
COPY . /work

RUN cmake --preset release && cmake --build --preset release -j"$(nproc)" \
    && cmake --preset release-scalar && cmake --build --preset release-scalar -j"$(nproc)" \
    && bash tools/build_wasm.sh

ENTRYPOINT ["/work/build/release/bobc"]
CMD ["--help"]
