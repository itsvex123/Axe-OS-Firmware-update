# Bitaxe Gamma 601 — v3.1 latency candidate

Firmware: **v2.15.3-vex3.1-exp**. Validation: September 30, 2026 UTC.

**The new application image builds and passes the executed software checks. It remains experimental.** No physical 601 was connected, flashed, measured, or used for live CKPool/Atlaspool share acceptance. This is not full-system certification, a verified reduction in stale shares, or proof of higher block odds. The inherited v3 audit remains applicable to the wider system.

## Foreground improvement: fresh jobs do not wait for the share-send mutex

The v3 work-generation task checked its V1 connection generation at three points by acquiring the transport mutex. The ASIC result task holds that mutex while performing synchronous network submission. A slow socket write could therefore delay fresh work at those checks.

v3.1 publishes a 32-bit atomic active-session token. Job checks read it without acquiring the transport mutex. Zero means inactive; publishing skips zero at counter rollover. Interrupt/retirement clear the token under the existing mutex before closing the transport. The receiving connection still supplies each notification's original generation.

Actual submission retains the mutex and revalidates the job generation before using the transport. The new snapshot grants no access to a socket and cannot keep a retired connection alive. A session can retire immediately after a check, just as it could after the former check unlocked; this is not a whole-pipeline session-race proof. The finite 32-bit counter retains a theoretical reuse horizon after billions of generation changes.

This removes a specific firmware-side wait in the V1 path. It is relevant to either pool when configured for V1. It does not lower internet RTT, predict pool block propagation, eliminate stale shares, or make the result collector asynchronous. TCP_NODELAY and disabled Wi-Fi power saving were already present and are not counted as new improvements.

## Executed validation

| Check | Result and actual scope |
| --- | --- |
| Nine host executables, `-O0` and `-O2` | PASS under AddressSanitizer and UndefinedBehaviorSanitizer. Includes writer/queue failures, transport lifetime, new job latency, health policy, thermal/PLL boundaries, version masks, bounded reader, and the actual monitor task with mocked hardware/time. LeakSanitizer disabled. |
| New contention regression | PASS: three million job-token checks complete while the transport mutex remains held. In the optimized run they take 5.636 ms total; the former mutex-based check waits 250.113 ms during an imposed 250 ms hold. These are controlled host measurements, not ESP32 or pool latency measurements and not a speedup ratio. |
| Session stress | PASS per run: 100,000 publish/retire cycles, 50,000 interrupts, four concurrent readers, inactive/wrong/retired tokens and zero reservation at rollover. The optimized ASan/UBSan run records 36,675,063 additional reader checks. Existing in-flight-share versus teardown tests also pass. |
| ThreadSanitizer | PASS on the production transport/session guard with the same stress scenario; 28,188,723 concurrent reader checks in that run. This does not cover all firmware tasks or third-party libraries. |
| ESP32-S3 component tests | PASS: **78 tests, 0 failures, 0 ignored**, with the PSRAM compiler atomics workaround enabled. QEMU uses its supported quad PSRAM model; the production 601 image keeps its original octal configuration. No real ASIC, fan, regulator, Wi-Fi radio, or OTA path is exercised. |
| Production instruction check | PASS on the compiled firmware object: the job check is an inline aligned load with memory barriers, no function calls, and no software atomic helper references in the guard object. |
| Locked frontend production build | PASS after fresh `npm ci` and removal of generated stale assets. Twelve files are embedded; compressed files decompress, and index script/style references resolve. |
| Browser tests | BLOCKED: the test bundle compiles, but Chrome cannot launch in this environment. No browser test cases are counted as passing. |
| Firmware compilation and image verification | PASS: ESP-IDF 6.0.2, ESP32-S3 application image, valid checksum/embedded hash, 16 MB DIO/80 MHz header; 2,715,728 bytes fits the 4 MiB application slot with 1,478,576 bytes free. |
| Compatibility checks | Production sdkconfig is byte-identical to saved v3; generated partition table is byte-identical to the local v2 baseline. No board defaults, pool credentials, payout addresses, NVS schema, clock/voltage defaults, or thermal limits were changed in this delta. Actual settings preservation across OTA is untested. |

The host stress compiles the real guard with transport callbacks mocked at the boundary. It does not execute the entire job task, network stack and ASIC together. QEMU runs the component suite, not a full miner hardware-in-the-loop soak. Four reported stales over 3.3 days cannot establish a stale rate without total submissions, and does not predict this candidate's benefit.

## Problems caught during the retry

The execution folder had reverted, so the saved v3 archive was restored and its SHA-256 verified. The build toolchain and the missing secp256k1 dependency source were restored. The new archive includes that dependency's pinned source to make recovery easier.

The initial broad `atomic_is_lock_free` assertion rejected the production configuration. ESP-IDF's PSRAM workaround disables hardware read/modify/write atomics; this also affects the broad query, although aligned atomic loads/stores still compile inline. No workaround was disabled. The assertion was narrowed to storage size/alignment, then actual production instructions were checked and the target suite was run with the workaround enabled. The checker is included in `tools/check_job_session_codegen.py`.

QEMU cannot initialize the production octal memory mode, so its test-only profile uses quad mode with the same compiler workaround. The source's default test setup also left an inconsistent cached target; explicit ESP32-S3 configuration is documented for fresh test builds. The reported final target result is the successful PSRAM-workaround run, not the failed configurations. The inherited Unity harness calls `exit(0)` after the successful summary, leading to ESP-IDF `_exit`/abort; that post-summary exit is distinct from a failing test.

Reusing restored frontend assets initially embedded obsolete bundles alongside newly built ones. A clean build with the exact lockfile removed those copies. The CI embedding rule does not track individual frontend files, so the embedded C source was explicitly regenerated before the final link. Only the final clean image identified below is exported.

## Remaining work and physical acceptance

The most important remaining latency task is separating ASIC result collection from network writes with a bounded, session-owned submission queue. The collector still blocks during a slow submission. V2 connection lifetime, immutable pool/protocol/target context, exact 256-bit target checks, extranonce exhaustion, large coinbase/parser memory handling, request timing synchronization, and complete sensor/regulator failure propagation also remain open as described in `AUDIT-VEX3.md`. No autonomous undervolting, ML thermal control, seamless pool-state migration, or automatic ASIC recovery was added.

Before calling this validated on your miner, use a recoverable 601 and preserve the working image/settings. Check normal application OTA, board identity, retained configuration and all-time record, accepted V1 shares, fresh domain readings, memory/restart behavior, temperatures and power. Compare at the same settings and pool conditions; include accepted difficulty per elapsed time and stale counts divided by total submissions. A controlled connection-loss/recovery test and repeated long soaks are still needed. A best-share record is not a short-run performance benchmark.

## Exact deliverable

- File: `esp-miner.bin`, **2,715,728 bytes**.
- SHA-256: `797ccc574c5b52315a9d2dbfc9fd92d93ccef7c5af679013b6ad8dd2027771be`.
- Version shown in the image: `v2.15.3-vex3.1-exp`.
- Standard application image with embedded AxeOS, intended for the existing firmware updater; not a merged factory image or an address-zero flash image. No automatic rollback guarantee was established.
- Base: ESP-Miner v2.15.3, `fb31c4fb7d975c839c827f4052ffa0415ef56793`, with the saved experimental v1/v2/v3 changes and this narrow delta.
- Toolchain: ESP-IDF `7101770dc6db2667b3c477cc31365dd1acd6db4e` (v6.0.2), Xtensa GCC 15.2.0, esptool 5.4.0. Build recipes, corresponding GPL source, dependency locks, source hashes, the v3-to-v3.1 patch, and evidence are supplied in the companion ZIP.

Upstream attribution and the prior v3 findings are retained in `AUDIT-VEX3.md`. The new improvement and software evidence are real; an improvement in your measured stale rate or useful hashrate remains to be demonstrated.
