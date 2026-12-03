# VEXxVENICE v2.15.3-vex-mod-r2 — audit and release notes

Target: Bitaxe Gamma 601, ESP32-S3, **BM1370**. Parent: saved master
`e12ee35bc74015a2142f571962577059c24788d7` (`v2.15.3-vex-mod`).
Separate branch: `release/vex-mod-r2`. The original source and rollback remain intact.

This revision follows the latest request to retain the full AxeOS UI, REST API,
WebSocket and OTA. It is not the earlier proposed headless/lean build. Manual
frequency and millivolt settings remain available at `/#/settings?oc`. Existing
settings are retained; there is no new default overclock, undervolt calibration,
automatic clock climb, or added 52–56 C frequency ceiling. Original emergency
protection at 75 C ASIC / 105 C regulator, electrical/sensor faults and hardware
command validation remain. These are emergency limits, not recommended targets.

## Delivered changes

- UI displays known stale-share aliases, including the reported `sstale sshares`,
  as **Stale shares**. Original pool text, counters and API values remain intact.
  The supplied screenshots show zero rejects; the spelling itself was not captured
  in this log or found as a literal in the baseline source. Rendering tests cover it.
- Routine nonce, Stratum TX/RX and successful-share trace formatting is excluded
  from the release logging path. Warnings, errors, connection events, live API,
  WebSocket and diagnostic builds remain available.
- The V1 share encoder removes printf conversions from `mining.submit`. It preserves
  JSON escaping, exact field content/order, eight-character hexadecimal values,
  bounds checks and failure semantics. The collector still uses the existing
  bounded asynchronous sender and reserved block-candidate queue.
- SV2 handles short writes until the complete encrypted frame is delivered, using
  one absolute deadline. A failed/partial stream is shut down. Fragmented receives
  also share an absolute deadline instead of renewing it after every fragment.
- SV2 standard/extended share messages use a 128-byte stack buffer for encryption
  output instead of allocating that output per submit. Larger setup messages retain
  heap fallback. This is not a claim that all cryptographic internals are allocation-free.
- SV2 checks certificate version and interval consistency. When an authority key is
  configured, it enforces the signed validity window and the existing Schnorr key
  verification. It starts SNTP (`pool.ntp.org`) only on that authenticated SV2 path,
  and fails closed until time synchronization succeeds. A monotonic snapshot prevents
  pool-supplied ntime from overwriting the certificate clock. NTP itself is unauthenticated;
  this adds expiry checking, not a guarantee against hostile time manipulation.
  V1/CKpool does not start this service. Existing optional unauthenticated SV2 remains
  optional; existing require-authentication-without-key rejection remains intact.

## Supplied capture

`bitaxe-logs(2).txt`: 3,980 lines spanning **2,214.126 seconds** (36.90 minutes).
257 submissions were acknowledged as accepted; no rejection, stale, duplicate,
reconnect or overheat event was recorded. Four HTTP recv-104 warnings occur near
the end; those are web-server connection resets, not Stratum rejection events.

| Logged metric | n | p50 | p99 (nearest rank) | Maximum |
|---|---:|---:|---:|---:|
| Pool response | 257 | 102.5 ms | 442.7 ms | 480.8 ms |
| Local processing | 257 | 2.4 ms | 3.4 ms | 4.1 ms |

The screenshot's 12% ASIC error indication and 0 rejected shares are different
measurements. This capture lacks the raw register samples and operating settings
needed to diagnose that error indication. This release does not claim to have
repaired silicon instability or established a lower hardware-error rate.
No pool-host identity should be inferred from this excerpt alone.

## Work-package decisions and evidence

| Package | Change or finding | Measured effect / decision |
|---|---|---|
| P0 topology | Hot create_jobs/result/sender stacks already use ordinary xTaskCreate; no evidence Core 1 is idle. | No topology change. Pinning/priorities/PSRAM instruction fetch need target profiling; no board A/B available. |
| P1 UART | Existing IDF UART driver receives via interrupts and buffers; blocking reads wait rather than busy-poll. | Baud/DMA/ISR replacement deferred; no measured UART bottleneck or hardware validation. |
| P2 logging | Compile routine per-result and successful protocol traces out of release log path. | Verified by source, production object/symbol checks; no board CPU/watt claim. |
| P3 submit | Specialized bounded V1 encoder; retain asynchronous sender and candidate priority. | 10,000 reference-equivalence vectors, truncation/escaping tests; host p50/p99 benchmark in evidence. No board latency claim. |
| P4 search space | Preserve negotiated mask and BM1370 overlap workaround. | Mask expansion/full-range changes deferred: silicon and pool compatibility not established. They cannot bias hash difficulty. |
| P5 pipeline | Preserve source-epoch checks, newest-pending-work selection and persistent extranonce cursor. | Existing dispatch, epoch, delayed-write, reconnect and generation harnesses rerun. No speculative merkle-only deduplication. |
| P6 voltage/clock | Keep manual control and ordered voltage/clock writes. | Actual control-function host tests cover 525/625/650/675 MHz and 1150/1200/1225/1250 mV. Hardware edges mocked. No auto 900 MHz setting or short-window stability claim. |
| P7 cooling | Keep existing manual/automatic fan options and emergency shutdown thresholds. | Existing fan fault/command and overheat-recovery tests rerun. No new throttler or unmeasured PID retune. |
| P8 SV2 | Complete writes/deadlines, small-frame stack output, certificate dates with independent clock. | Host injection tests cover fragments, short/failed/oversized I/O, deadlines, close, buffer bounds and date/clock edges. Live pool and complete Noise peer interoperability not tested. |
| P9 network | WIFI_PS_NONE and TCP_NODELAY already enabled; keepalive is 60/10/3, not the lwIP default. | Retained. A 5-second idle timer is not a lower RTT and may cause extra reconnects on this connection. |
| P10 build | 240 MHz, performance optimization, 1000 Hz tick, task monitor disabled already. BLE shuts down after provisioning. | Retained. LTO/tick/BAP/radio changes require measured benefit and compatibility tests. |
| P11 instrumentation | Keep existing bounded fresh-work timing and dashboard metrics. | No always-on profiler or extra history machinery. Host benchmark adds no runtime firmware task. |
| P12 acceptance | Source/build/host/UI/emulator checks and exported hashes. | Software checks documented below. Physical identical-ambient A/B, p50/p99 board latency, power, SRAM under load and per-core idle remain unmeasured. |

## Corrections to the proposed implementation

- This fork requires **ESP-IDF 6.0.2**, not 5.3.1; the UI package is Angular 21.2.25,
  not Angular 18. Read the checked-in AGENTS.md and package lock.
- In IDF, xTaskCreate delegates to xTaskCreatePinnedToCore with tskNO_AFFINITY.
  Floating-point use can subsequently pin tasks; that does not establish all tasks
  were created on Core 0, or that the other core is idle.
- ESP32 code does hash coinbases, merkle branches and candidate headers. BM1370
  performs the bulk nonce search. Saying ESP32 does zero SHA-256 is inaccurate.
- The BM1370 mask encoder shifts by 13, and the returned version field is 16 bits.
  BIP323 is a draft proposing extra version bits; changing the mask constant alone
  does not implement hardware support or produce 256 times the block probability.
- The Gamma nonce percentage is already 1.0. The driver's subtraction of 2*134
  has an explicit overlap/duplicate-work rationale; it is not a safe speed knob.
- Direct socket writes from asic_result would undo the existing nonblocking submit
  design. A queued candidate can outrank queued ordinary shares but cannot preempt
  bytes already in flight on a TCP stream.
- Comparing only merkle root and prevhash is insufficient for job deduplication:
  ntime, version/mask, target, job identity and connection epoch also matter.
- A short window with zero errors does not certify minimum stable voltage over
  changing ambient, workload, supply or cooling conditions.
- No firmware can predict winning SHA-256 nonces, aim hashes above 140 T, or make
  discarding valid low-difficulty shares improve the chance per hash.

## Test scope and reproducibility

Run the existing host suite at O0 and O2, test_dispatch.py,
test_manual_controls.py, test_voltage_commands.py, audit-tests/run.py,
audit-tests/run_final.py and the new host-tests/test_r2.py. They total 30 host
harnesses at each optimization level with ASan/UBSan; leak detection is disabled
because of the container environment. Hardware, clock and network boundaries
are mocked where described. No TSan or real-device soak test is claimed.

Run npm ci and npm run test:ci in main/http_server/axe-os. The production UI is
built and embedded during idf.py build. No separate www.bin is required.
QEMU uses the separate test-ci image with quad PSRAM, not the production octal
PSRAM firmware. Component emulation is not evidence of ASIC/PMBus/Wi-Fi hardware
behavior. A production build plus esptool integrity checks verifies image structure,
not electrical safety, physical execution or a guaranteed successful OTA.

The build host needed a component-manager-only fallback to os.getppid when psutil
could not enumerate its virtual PID. SDK/firmware semantics were not changed for
that workaround. SDK tag v6.0.2; toolchain esp-15.2.0_20251204.

No claim of zero remaining bugs, zero stalls, zero share loss, lower temperature,
higher physical hashrate, best-in-existence performance or physical A/B validation
is made. Finite queues, existing locks, work-construction allocation, background
NVS persistence and V2 transport serialization remain. Prior score history is not
erased. The original master binary is supplied for rollback.

## Primary references

- https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/freertos_idf.html
- https://github.com/bitcoin/bips/blob/master/bip-0323.mediawiki
- https://github.com/stratum-mining/sv2-spec/blob/main/04-Protocol-Security.md
- https://github.com/bitaxeorg/ESP-Miner/issues/1786 (require-auth toggle was merged; date validation was still absent in this recovered source)

Exact source references and final artifact hashes are appended to the release report.

## Source locations

- `main/main.c:234` — `xTaskCreate(create_jobs_task`
- `main/tasks/share_sender.c:91` — `stratum_format_submit(`
- `components/asic/serial.c:41` — `uart_driver_install(`
- `components/asic/bm1370.c:164` — `version_mask >> 13`
- `components/asic/bm1370.c:190` — `int hcn_error`
- `components/asic/asic.c:149` — `nonce_percent = 1.0`
- `components/stratum/stratum_socket.c:172` — `int keepidle`
- `components/connect/connect.c:749` — `WIFI_PS_NONE`
- `main/tasks/create_jobs_task.c:40` — `static bool work_matches`
- `main/tasks/power_management_task.c:21` — `#define THROTTLE_TEMP`
- `components/stratum_v2/sv2_noise.c:506` — `sv2_certificate_valid(`
- `components/stratum_v2/sv2_clock.c:18` — `esp_err_t sv2_clock_start`
- `main/http_server/axe-os/src/app/services/share-rejection-explanation.service.ts:21` — `getLabel(reason:`
