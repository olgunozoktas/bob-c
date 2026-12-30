#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${1:-$ROOT/docs}"
mkdir -p "$OUT_DIR" "$ROOT/build/wasm"

SOURCES=(
  "$ROOT/src/wasm/wasm_libc.c"
  "$ROOT/src/wasm/wasm_exports.c"
  "$ROOT/src/core/mem.c"
  "$ROOT/src/core/simd.c"
  "$ROOT/src/core/api.c"
  "$ROOT/src/kernel/closed.c"
  "$ROOT/src/kernel/glb_pack.c"
  "$ROOT/src/kernel/invariants.c"
  "$ROOT/src/geom/mesh.c"
  "$ROOT/src/geom/primitives.c"
  "$ROOT/src/geom/sketch2d.c"
  "$ROOT/src/geom/csg.c"
  "$ROOT/src/geom/modifiers.c"
  "$ROOT/src/geom/beyond_blender.c"
  "$ROOT/src/geom/queries.c"
  "$ROOT/src/anim/anim.c"
  "$ROOT/src/anim/physics.c"
  "$ROOT/src/lang/lexer.c"
  "$ROOT/src/lang/parser.c"
  "$ROOT/src/lang/eval.c"
  "$ROOT/src/lang/spec.c"
  "$ROOT/src/render/draft.c"
  "$ROOT/src/render/pathtrace.c"
  "$ROOT/src/render/svg_draw.c"
  "$ROOT/src/codec/png_gif_y4m.c"
  "$ROOT/src/codec/mesh_export.c"
  "$ROOT/src/codec/mesh_import.c"
  "$ROOT/src/codec/img_import.c"
)

COMMON_FLAGS=(
  --target=wasm32
  -std=c23
  -Os
  -fno-builtin
  -flto
  -nostdlib
  -DBOBC_WASM_FREESTANDING=1
  -I"$ROOT/include"
  -I"$ROOT/src"
  -Wl,--no-entry
  -Wl,--export-dynamic
  -Wl,--initial-memory=16777216
  -Wl,--max-memory=268435456
  -Wl,--stack-first
  -Wl,-z,stack-size=1048576
)

echo "[wasm] Building portable scalar wasm32..."
clang "${COMMON_FLAGS[@]}" -mno-simd128 -DBOBC_FORCE_SCALAR=1 "${SOURCES[@]}" -o "$ROOT/build/wasm/bobc_scalar_raw.wasm"
if command -v wasm-opt >/dev/null 2>&1; then
  wasm-opt -Oz "$ROOT/build/wasm/bobc_scalar_raw.wasm" -o "$OUT_DIR/bobc_scalar.wasm"
else
  cp "$ROOT/build/wasm/bobc_scalar_raw.wasm" "$OUT_DIR/bobc_scalar.wasm"
fi

echo "[wasm] Building SIMD128 wasm32..."
clang "${COMMON_FLAGS[@]}" -msimd128 "${SOURCES[@]}" -o "$ROOT/build/wasm/bobc_simd128_raw.wasm"
if command -v wasm-opt >/dev/null 2>&1; then
  wasm-opt -O3 --enable-simd "$ROOT/build/wasm/bobc_simd128_raw.wasm" -o "$OUT_DIR/bobc_simd128.wasm"
else
  cp "$ROOT/build/wasm/bobc_simd128_raw.wasm" "$OUT_DIR/bobc_simd128.wasm"
fi

# Verify ZERO SIMD128 opcodes leaked into scalar artifact (Section 10 requirement)
if command -v wasm-dis >/dev/null 2>&1; then
  if wasm-dis "$OUT_DIR/bobc_scalar.wasm" | grep -q 'v128'; then
    echo "ERROR: v128 instruction found in scalar WASM artifact!" >&2
    exit 1
  fi
  echo "[wasm] Verified: bobc_scalar.wasm contains ZERO v128 instructions."
fi

ls -lh "$OUT_DIR/bobc_scalar.wasm" "$OUT_DIR/bobc_simd128.wasm"
