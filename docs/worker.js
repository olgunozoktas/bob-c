// Bob-C Dedicated Web Worker (Portable Scalar + SIMD128 WebAssembly, zero Node.js)
let wasm = null;
let memory = null;
let activeTier = "scalar";
let activeRev = 0;
let cancelToken = 0;

function detectSimd128() {
  try {
    // Minimal valid WASM module containing one v128.const instruction
    const bytes = new Uint8Array([
      0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,
      0x01,0x05,0x01,0x60,0x00,0x01,0x7b,
      0x03,0x02,0x01,0x00,
      0x0a,0x16,0x01,0x14,0x00,0xfd,0x0c,
      0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x0b
    ]);
    return WebAssembly.validate(bytes);
  } catch (_) {
    return false;
  }
}

async function initWasm(preferSimd) {
  const canSimd = preferSimd && detectSimd128();
  const url = canSimd ? "./bobc_simd128.wasm" : "./bobc_scalar.wasm";
  activeTier = canSimd ? "wasm-simd128" : "wasm-scalar";
  const resp = await fetch(url);
  if (!resp.ok) throw new Error(`Failed to fetch ${url}: ${resp.status}`);
  const bytes = await resp.arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, {});
  wasm = instance.exports;
  memory = wasm.memory;
  wasm.bobc_wasm_init(256);
  const specPtr = wasm.bobc_wasm_spec_ptr();
  const spec = readCString(specPtr);
  return { tier: activeTier, wasmBytes: bytes.byteLength, spec };
}

function readCString(ptr) {
  const u8 = new Uint8Array(memory.buffer);
  let end = ptr;
  while (u8[end] !== 0) end++;
  return new TextDecoder("utf-8").decode(u8.subarray(ptr, end));
}

function writeUtf8(str) {
  const enc = new TextEncoder().encode(str);
  const ptr = wasm.bobc_wasm_alloc(enc.length + 1);
  if (ptr === 0) throw new Error("WASM linear memory allocation failed");
  // Always recreate typed view after allocation (memory may have grown!)
  const u8 = new Uint8Array(memory.buffer);
  u8.set(enc, ptr);
  u8[ptr + enc.length] = 0;
  return { ptr, len: enc.length };
}

function getTelemetry() {
  return {
    tier: activeTier,
    peakBytes: wasm.bobc_wasm_peak_bytes(),
    linearBytes: memory.buffer.byteLength,
    cacheHits: wasm.bobc_wasm_cache_hits(),
    validRev: wasm.bobc_wasm_valid_rev()
  };
}

async function renderPathTraceProgressive(msg, myToken) {
  const { width, height, spp, cam, rev } = msg;
  const tileSz = 32;
  const tilesX = Math.ceil(width / tileSz);
  const tilesY = Math.ceil(height / tileSz);
  const totalTiles = tilesX * tilesY;
  let done = 0;

  for (let ty = 0; ty < tilesY; ty++) {
    for (let tx = 0; tx < tilesX; tx++) {
      // Yield to event loop between tiles so Cancel / Orbit messages process in <16ms!
      await new Promise(r => setTimeout(r, 0));
      if (cancelToken !== myToken || rev !== activeRev) {
        return;
      }
      const px = tx * tileSz;
      const py = ty * tileSz;
      const ptr = wasm.bobc_wasm_render_pt_tile(
        width, height, px, py, tileSz, tileSz, 0, spp,
        cam.eye[0], cam.eye[1], cam.eye[2],
        cam.look[0], cam.look[1], cam.look[2], cam.use ? 1 : 0
      );
      done++;
      if (ptr && (done % 4 === 0 || done === totalTiles)) {
        const view = new Uint8ClampedArray(memory.buffer, ptr, width * height * 4);
        const copy = new Uint8ClampedArray(view);
        self.postMessage(
          { type: "frame", rev, width, height, progress: done / totalTiles, backend: "pathtrace", rgba: copy.buffer, stats: getTelemetry() },
          [copy.buffer]
        );
      }
    }
  }
}

self.onmessage = async (ev) => {
  const msg = ev.data;
  try {
    if (msg.type === "init") {
      const info = await initWasm(msg.preferSimd !== false);
      self.postMessage({ type: "ready", ...info, stats: getTelemetry() });
      return;
    }
    if (!wasm) return;

    if (msg.type === "cancel") {
      cancelToken++;
      self.postMessage({ type: "canceled", rev: activeRev });
      return;
    }

    if (msg.type === "eval") {
      cancelToken++;
      activeRev = msg.rev;
      const t0 = performance.now();
      const { ptr, len } = writeUtf8(msg.source);
      const setSt = wasm.bobc_wasm_set_source(ptr, len);
      wasm.bobc_wasm_free(ptr);
      if (setSt !== 0) {
        self.postMessage({ type: "evaluated", rev: msg.rev, status: setSt, elapsedMs: performance.now() - t0, report: { ok: false, error: `set_source failed (${setSt})` }, stats: getTelemetry() });
        return;
      }
      const st = wasm.bobc_wasm_eval(msg.strict ? 1 : 0, msg.critique ? 1 : 0);
      const elapsed = performance.now() - t0;
      const rptr = wasm.bobc_wasm_report_ptr();
      const rlen = wasm.bobc_wasm_report_len();
      const reportStr = new TextDecoder("utf-8").decode(new Uint8Array(memory.buffer, rptr, rlen));
      let report = {};
      try { report = JSON.parse(reportStr); } catch (_) { report = { ok: false, error: reportStr }; }
      self.postMessage({ type: "evaluated", rev: msg.rev, status: st, elapsedMs: elapsed, report, stats: getTelemetry() });
      return;
    }

    if (msg.type === "render") {
      cancelToken++;
      const myToken = cancelToken;
      if (msg.rev !== activeRev && activeRev !== 0) return;
      const t0 = performance.now();
      if (msg.mode === 1) {
        await renderPathTraceProgressive(msg, myToken);
        return;
      }
      const cam = msg.cam || { eye: [4,-5,3], look: [0,0,0], use: false };
      const ptr = wasm.bobc_wasm_render_draft(
        msg.width, msg.height, msg.view || 0, msg.mode || 0,
        cam.eye[0], cam.eye[1], cam.eye[2],
        cam.look[0], cam.look[1], cam.look[2], cam.use ? 1 : 0
      );
      const elapsed = performance.now() - t0;
      if (ptr) {
        const view = new Uint8ClampedArray(memory.buffer, ptr, msg.width * msg.height * 4);
        const copy = new Uint8ClampedArray(view);
        self.postMessage(
          { type: "frame", rev: msg.rev, width: msg.width, height: msg.height, progress: 1.0, elapsedMs: elapsed, backend: "draft", rgba: copy.buffer, stats: getTelemetry() },
          [copy.buffer]
        );
      }
      return;
    }

    if (msg.type === "export") {
      const ptr = wasm.bobc_wasm_export(msg.fmtId, msg.sceneAll ? 1 : 0, msg.callouts ? 1 : 0);
      const len = wasm.bobc_wasm_export_len();
      if (!ptr || len === 0) {
        self.postMessage({ type: "error", message: "Export failed (no valid scene)" });
        return;
      }
      const copy = new Uint8Array(memory.buffer, ptr, len).slice();
      self.postMessage({ type: "exported", filename: msg.filename, mime: msg.mime, bytes: copy.buffer }, [copy.buffer]);
    }
  } catch (err) {
    self.postMessage({ type: "error", message: String(err) });
  }
};
