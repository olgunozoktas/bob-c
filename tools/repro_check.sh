#!/usr/bin/env bash
set -euo pipefail

# Bob-C Two-Path Reproducibility, Checksums & SBOM Generator (Zero Node.js)
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="$ROOT_DIR/dist"
mkdir -p "$DIST_DIR"

echo "[repro] Building Bob-C from two distinct build directories to verify deterministic outputs..."
DIR_A="/tmp/bobc_repro_path_a"
DIR_B="/tmp/bobc_repro_path_b"
rm -rf "$DIR_A" "$DIR_B"

COMMON_FLAGS="-O3 -DNDEBUG -ffile-prefix-map=$ROOT_DIR=/bobc -fdebug-prefix-map=$ROOT_DIR=/bobc"

cmake -S "$ROOT_DIR" -B "$DIR_A" -G Ninja \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="$COMMON_FLAGS" \
    -DCMAKE_CXX_FLAGS_RELEASE="$COMMON_FLAGS" \
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE="-fuse-ld=lld -Wl,--build-id=none" >/dev/null
cmake --build "$DIR_A" -j"$(nproc)" --target bobc-cli >/dev/null

cmake -S "$ROOT_DIR" -B "$DIR_B" -G Ninja \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="$COMMON_FLAGS" \
    -DCMAKE_CXX_FLAGS_RELEASE="$COMMON_FLAGS" \
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE="-fuse-ld=lld -Wl,--build-id=none" >/dev/null
cmake --build "$DIR_B" -j"$(nproc)" --target bobc-cli >/dev/null

HASH_A="$(sha256sum "$DIR_A/bobc" | awk '{print $1}')"
HASH_B="$(sha256sum "$DIR_B/bobc" | awk '{print $1}')"
echo "[repro] Path A bobc SHA256: $HASH_A"
echo "[repro] Path B bobc SHA256: $HASH_B"
if [[ "$HASH_A" != "$HASH_B" ]]; then
    echo "[repro] FAIL: bobc binary differs across build paths!" >&2
    exit 1
fi
echo "[repro] PASS: Bit-for-bit reproducible native bobc binary across distinct build paths!"

rm -rf "$DIR_A" "$DIR_B"

# Generate SHA256SUMS for release & WASM artifacts
{
    for f in \
        "$ROOT_DIR/build/release/bobc" \
        "$ROOT_DIR/build/release/libbobc.a" \
        "$ROOT_DIR/build/release-scalar/bobc" \
        "$ROOT_DIR/build/release-static/bobc" \
        "$ROOT_DIR/docs/bobc_scalar.wasm" \
        "$ROOT_DIR/docs/bobc_simd128.wasm" \
        "$ROOT_DIR/docs/index.html" \
        "$ROOT_DIR/docs/worker.js"; do
        if [[ -f "$f" ]]; then
            rel="${f#$ROOT_DIR/}"
            printf "%s  %s\n" "$(sha256sum "$f" | awk '{print $1}')" "$rel"
        fi
    done
} > "$DIST_DIR/SHA256SUMS.txt"

# Generate valid CycloneDX 1.5 JSON SBOM (zero third-party runtime dependencies!)
python3 - "$ROOT_DIR" "$DIST_DIR/bobc.sbom.cdx.json" <<'PY'
import hashlib, json, os, sys, datetime
root, out = sys.argv[1], sys.argv[2]
def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(65536), b""): h.update(b)
    return h.hexdigest()

components = []
dep_refs = []
for rel, ctype, ref in [
    ("build/release/bobc", "application", "bobc-cli-avx2"),
    ("build/release/libbobc.a", "library", "libbobc-static"),
    ("build/release-scalar/bobc", "application", "bobc-cli-scalar"),
    ("build/release-static/bobc", "application", "bobc-cli-musl-static"),
    ("docs/bobc_scalar.wasm", "library", "bobc-wasm-scalar"),
    ("docs/bobc_simd128.wasm", "library", "bobc-wasm-simd128"),
    ("docs/index.html", "file", "bobc-studio-html"),
    ("docs/worker.js", "file", "bobc-studio-worker"),
]:
    full = os.path.join(root, rel)
    if os.path.isfile(full):
        dep_refs.append(ref)
        components.append({
            "bom-ref": ref,
            "type": ctype,
            "name": os.path.basename(rel),
            "version": "1.0.0",
            "hashes": [{"alg": "SHA-256", "content": sha256(full)}],
            "licenses": [{"license": {"id": "MIT"}}],
            "properties": [
                {"name": "path", "value": rel},
                {"name": "size_bytes", "value": str(os.path.getsize(full))}
            ]
        })

sbom = {
    "bomFormat": "CycloneDX",
    "specVersion": "1.5",
    "version": 1,
    "metadata": {
        "timestamp": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "component": {
            "bom-ref": "bob-c",
            "type": "application",
            "name": "bob-c",
            "version": "1.0.0",
            "description": "Portable ISO C23 + freestanding WebAssembly procedural 3D CAD, CSG, and path-tracing engine (zero third-party runtime deps, zero Node.js)",
            "licenses": [{"license": {"id": "MIT"}}]
        }
    },
    "components": components,
    "dependencies": [{"ref": "bob-c", "dependsOn": dep_refs}]
}
with open(out, "w") as f:
    json.dump(sbom, f, indent=2)
print(f"[repro] Wrote SBOM -> {out} and checksums -> {os.path.dirname(out)}/SHA256SUMS.txt")
PY
