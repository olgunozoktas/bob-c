# Bob-C Formal Verification Status & Commands

Bob-C treats formal verification strictly: **no upstream Rattle/AnTT proof is inherited or claimed for C code.** Every property is stated directly against Bob-C's own C23 state machine, arithmetic/bit-packing primitives, and mesh/container invariants.

## Verification Matrix

| Gate | Target Artifact | Tool | Status on Tested Machine | Exact Result |
| --- | --- | --- | --- | --- |
| **Lifecycle & Concurrency Model** | `formal/tla/BobcLifecycle.tla` (`BobcLifecycle.cfg`) | TLA+ / TLC `2026.12.27.014309` | **PASSED** | `1573` states generated, `512` distinct states, depth `11`, `0` errors across all 6 safety invariants (`TypeOK`, `NoStalePublish`, `BoundedQueue`, `DeterministicTileOwnership`, `ExportCommitsValidOnly`, `CleanTeardown`) and temporal liveness (`EventuallyIdleAfterCancel`). Log: `formal/logs/tlc_lifecycle.log`. |
| **Kernel Arithmetic, Edge Bit-Packing & Production GLB Packer** | `formal/cbmc/verify_kernel.c` + `src/core/checked.h` + `src/kernel/glb_pack.c` | CBMC `5.95.1` | **PASSED** | `VERIFICATION SUCCESSFUL` with `--bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check --div-by-zero-check`. Proves `bobc_edge_pack`/`bobc_edge_flip` involution & injectivity across all `uint32_t` pairs, `bobc_pad4` alignment, LE16/LE32 round-trip, `bobc_checked_add_u64`/`sz`, `bobc_checked_mul_sz`, `bobc_checked_mul_u32`, and production `bobc_glb_compute_total_size` & `bobc_kernel_pack_glb` 4 GiB bounds & framing. Log: `formal/logs/cbmc_kernel.log`. |
| **Memory Safety & UB (Dynamic)** | `bobc_unit_tests`, `bobc_stress_tests` | Clang 18 ASan + UBSan (`sanitizer` preset) | **PASSED** | Zero leaks, zero OOB accesses, zero signed/UB traps across unit, OOM-budget, and 160-cut stress tests. |
| **Data-Race Freedom (Dynamic)** | `bobc_unit_tests`, `bobc_stress_tests` (multithreaded path tracer + concurrent `bobc_job_cancel`) | Clang 18 TSan (`tsan` preset) | **PASSED** | Zero data races detected. |
| **AnTT Dependent-Type Kernel Spec** | `formal/antt/BobcKernel.antt` | `antt` (from `Bndrwe/rattle`) | **BLOCKED (toolchain)** | `antt` requires Rust `nightly-2026-08-15` toolchain (~15 min / ~9 GiB build) not pre-installed in this sandbox (`rustc 1.100.0` only). Spec is authored and ready for verification once `antt` is installed. |
| **AnTT-Polyglot `@antt` C23 Contracts** | `src/core/checked.h`, `src/kernel/closed.c`, `src/kernel/glb_pack.c` | `antt-polyglot` (`olgunozoktas/antt-polyglot`) | **BLOCKED (toolchain)** | `olgunozoktas/antt-polyglot` is not accessible from this VM's GitHub integration (`HTTP 403`) and no binary is installed. `@antt` contracts are present in `src/core/checked.h`, `src/kernel/closed.c`, and `src/kernel/glb_pack.c` and independently checked by CBMC and runtime tests. |

## Reproducible Commands

```bash
# 1. TLA+ / TLC lifecycle & liveness check
java -XX:+UseParallelGC -cp /home/antigravity/refs/tools/tla2tools.jar \
  tlc2.TLC -workers 4 -cleanup \
  -config formal/tla/BobcLifecycle.cfg formal/tla/BobcLifecycle.tla

# 2. CBMC bounded model checking on C23 kernel code (including production glb_pack.c)
cbmc -Iinclude -Isrc formal/cbmc/verify_kernel.c src/kernel/glb_pack.c \
  --bounds-check --pointer-check --signed-overflow-check \
  --unsigned-overflow-check --div-by-zero-check

# 3. Dynamic ASan/UBSan and TSan (unit + stress suites)
cmake --preset sanitizer && cmake --build --preset sanitizer \
  && ./build/sanitizer/bobc_unit_tests && ./build/sanitizer/bobc_stress_tests
cmake --preset tsan && cmake --build --preset tsan \
  && ./build/tsan/bobc_unit_tests && ./build/tsan/bobc_stress_tests

# 4. AnTT / AnTT-Polyglot (when installed on developer machine)
antt check formal/antt/BobcKernel.antt
antt-polyglot check src/core/checked.h src/kernel/closed.c src/kernel/glb_pack.c
```
