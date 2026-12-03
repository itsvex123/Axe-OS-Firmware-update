# Bitaxe Gamma 601 — v3 audit and experimental candidate

Audit executed September 29–30, 2026 UTC. Firmware: **v2.15.3-vex3-exp**.

**Verdict: targeted software improvements validated; full-system acceptance NOT achieved.** A normal application image was built, but no physical Bitaxe was connected, flashed or measured. This is not a claim of the best firmware on GitHub, higher hashrate, better efficiency, guaranteed block delivery, or resolution of all known issues. Keep the working v2 image as the fallback. This candidate has not earned a production recommendation.

## What the audit actually covers

The working v2 source, its earlier transport/queue patches, the ten-item v3 roadmap, upstream releases and selected current pull requests were examined. Particular attention went to job ownership, V1 connection lifecycle and framing, result submission, version rolling, PLL transitions, thermal recovery, regulator limits, hashrate monitoring, and the existing application OTA path. The earlier roadmap retains the wider comparison of other firmware/tuning repositories.

This was a targeted source review plus executable regression work, not a line-by-line security audit of every dependency, an exhaustive GitHub survey, a whole-system concurrency proof, or hardware certification. Open upstream proposals were treated as evidence to investigate, not as proven fixes. The 76-test suite below belongs to this pinned source; larger test totals cited by upstream PR authors were not reproduced or claimed for this candidate.

## Implemented repairs

| Area | Change in v3 | Executed evidence / limit |
| --- | --- | --- |
| V1 pool liveness | A dedicated reader gives each complete line a 180-second deadline. Incomplete trickles do not reset it. Failure returns to the existing reconnect/fallback policy. | Production reader tested with a virtual clock, fragmented/coalesced input, short silence, permanent silence, trickle input and read failures. This is not a measured 180-second end-to-end failover guarantee. |
| V1 memory bounds | Receive accumulation capped at 65,536 bytes including the terminating newline; raw NUL rejected; allocation failure releases partial input and fails the connection. | Boundary, allocation-failure, reset and reconnect tests pass. Line-copy memory and JSON allocations are additional; this is not a whole-system 64 KiB memory ceiling. Oversized legitimate messages are rejected by design. |
| V1 job ownership | Connection generation is captured by the receiving connection and stamped into notifications before queue ownership transfers. Dequeue compares that original generation. Interrupt marks the transport unusable and invalidates jobs before retirement. | Guard concurrency/reconnect tests pass; target firmware compiles. This is partial session hardening, not a full V1/V2 job pipeline race proof. |
| Notification lifetime | Coinbase metadata is decoded before the queue can transfer the notification to a concurrent consumer. | Source review fixes the access-after-transfer window; target build passes. No end-to-end scheduling stress test of that decoder was added. |
| Version masks | Counter carry and wrap remain inside the negotiated mask; unmasked bits remain unchanged. | Two previously reproduced failures fixed; 196,608 independent reference cases plus wrap cases pass. The Gamma uses hardware version rolling, so this does not establish a measurable Gamma throughput increase. |
| PLL programming | Invalid/nonfinite or unrepresentable requests fail without modifying output parameters. All five ASIC drivers return before building invalid register writes. Ramps retain the last successfully applied clock on callback failure. | Host sweeps and ramp-failure tests; ESP32-S3 PLL tests; all driver code compiled. UART writes on a real ASIC were not exercised. |
| Thermal recovery | Frequency must decrease and cannot go below the existing 50 MHz shutdown clock. Invalid/floor settings latch a fault and keep the ASIC off. Recovery voltage cannot rise or fall below the configured regulator minimum. | Boundary sweeps pass. Regulator minimum is derived from the board configuration/NVS and voltage-domain count. It is not a measured silicon-stability floor. Existing thresholds and cooling logic remain in force. |
| Hashrate statistics | Every polling interval advances averages, including paused and zero-output periods; stopped error percentage clears. | Real monitor task driven by simulated time/registers: 30 active + 30 stopped seconds yields 500 GH/s from a 1,000 GH/s active rate; zero-output equivalent passes; one stopped hour clears all windows. |
| Telemetry allocation | Monitor checks all four allocations, uses internal-capable memory if PSRAM is unavailable, and exits cleanly on failure. Register processing checks initialization. | All four allocation-failure positions exercised in the real monitor task. Failure leaves telemetry unavailable and logs that condition; it does not invent valid readings. |

The previous v1/v2 frame-write serialization, positive short-write handling, fixed queue deadline, job snapshot allocation checks and V1 transport retirement patches are retained. No default overclock, automatic undervolt, pool/payout change or donation routing was added.

## The new addition: “Satoshi Sentinel”

The ambitious goal is a miner that notices lost useful work before its owner has to discover it on the dashboard. The **implemented first stage is deterministic diagnostics plus bounded V1 connection liveness**, integrated into the same application image. It is intentionally not represented as a trained AI model.

The new `mining_health` policy is called by the actual hashrate monitor. It watches single-chip BM1370 configurations with four domains. It requires normal mining, no self-test/pause/known hardware fault/pool outage/overheat state, and an applied frequency within 1 MHz of the requested clock. It waits 60 seconds after eligibility begins.

Every domain reading must have a timestamp no more than five seconds old and a finite, nonnegative value. Missing/stale data produces a telemetry diagnostic rather than a claim that silicon failed. With current total rate below 85% of expected, the same zero-output domain mask must persist for a further 60 seconds. The policy distinguishes a partial-domain condition from all four domains reporting no output. State transitions appear as `HEALTH:` messages in the existing log stream; there is no new dashboard tile or API schema.

The policy has **no access to power, clocks, NVS, fan control or pool mutation**. It cannot automatically restart or undervolt the ASIC. That permits an integrated, tested observer now while physical recovery remains a separate release gate. The V1 reader independently bounds a connected-but-silent session and uses the established reconnect code.

Executed tests cover healthy warmup, transient versus persistent loss, domain recovery, changing zero masks, all-domain inactivity, stale/invalid timestamps and values, pauses, invalid expected rate and clock rollback. The real monitor-task harness exercises the integration during active and stopped intervals. False-positive rates, log behavior during actual pool transitions and useful warning lead time still need board testing.

**Next stage, not implemented:** combine immutable job identity, an independent share-send queue, exact targets and these diagnostics into one useful-work ledger; allow a small number of ASIC recovery attempts only after fault-injection and board-soak evidence. This is the optimistic addition to the roadmap, not an assertion that its future stages already exist.

## Validation results

| Gate | Result |
| --- | --- |
| Eight host regression executables | PASS at `-O0` and `-O2`, with AddressSanitizer and UndefinedBehaviorSanitizer, warnings treated as errors. LeakSanitizer disabled for this execution environment; this is not a leak-free certification. |
| ESP32-S3 QEMU component suite | **76 tests, 0 failures, 0 ignored**. Includes hashing/merkle/job vectors, parsing, encoding, PLL and timeout tests. It does not emulate BM1370 silicon, Wi-Fi performance or a power regulator. |
| QEMU shutdown trace | Tests finish with `OK`; the test application's existing `exit(0)` enters ESP-IDF `_exit`/abort. Address-to-line mapping confirmed this test-harness exit, rather than a test failure. |
| AxeOS production bundle | PASS; generated and embedded in application image. |
| AxeOS browser suite | BLOCKED. Bundle compilation completes, but Chrome cannot launch in this environment; an independently downloaded Chrome also segfaults on `--version`. No browser cases are counted as passing. |
| Full ESP-IDF firmware build | PASS, followed by incremental builds after final production edits. Existing SDK unused-function warnings remain; there were no build errors. |
| Image integrity and capacity | PASS: ESP32-S3 image, valid checksum and embedded SHA-256, 16 MB flash header, DIO/80 MHz, 2,715,744 bytes, fits the 4 MiB application slot with about 35% free. |
| Partition compatibility | Byte-identical partition table to the exported v2 build. The deliverable is an application image, not a factory/merged flash image. |
| Actual OTA / retained settings / all-time record | NOT RUN on hardware. Reviewed OTA path writes the next app partition; NVS layout/defaults were not changed. This is source evidence, not an observed migration. |
| Live CKPool or Atlaspool share acceptance | NOT RUN. No pool account/session or board was operated. |
| Sustained hashrate, power, temperatures, recovery | NOT RUN. No measured performance or block-odds gain is claimed. |

Evidence logs are in the source/evidence archive. The host suites compile production modules, using mocks for ESP transport, registers, allocation and clock boundaries. Passing mock tests does not certify electrical timing or all cross-task interleavings.

## Original ten requirements: honest completion map

| Baseline requirement | v3 status |
| --- | --- |
| 1. Separate ASIC result reading from network writes | **Open.** Result handling still performs synchronous submission; a slow network can hold up nonce collection. |
| 2. Original pool/session context for every job | **Partial.** V1 ingress generation repaired. Protocol/pool identity, target and extranonce context are not yet immutable throughout every path. |
| 3. Protect V1 and V2 connection lifetime | **Partial.** V1 guard tested; V2 lifetime/switch ownership remains open. |
| 4. Integrate justified upstream fixes | **Partial.** Selected PLL/thermal changes adapted from #1989; mask/statistics ideas verified locally. Broad master refactoring was not imported wholesale. |
| 5. Audit the complete mining calculation | **Partial.** Existing vectors and mask boundaries pass. Exact 256-bit target comparison, block-candidate priority and serialized extranonce exhaustion remain open. |
| 6. Detect stalled connections | **Partial.** V1 complete-line deadline implemented; actual failover/recovery timing and V2 liveness need validation. |
| 7. Bound memory and handle failures | **Partial.** Reader and monitor improved; parser depth, large coinbase stack use, broader allocation/ownership and repeated-switch leaks remain open. |
| 8. Measure delays and lost work | **Open/partial.** Downtime averages and fault observations improved. No complete share backlog/acknowledgement ledger or latency percentiles were added. |
| 9. Validate thermal/power recovery | **Partial.** Arithmetic and PLL boundaries tested. Sensor faults, fan failure, regulator rejection, cooling dynamics and restart sequencing need further work and physical tests. |
| 10. Verify OTA package | **Partial.** Static image/partition/embedded-UI checks pass; physical OTA, rollback and preserved settings still need board tests. |

## Highest-priority unresolved findings

1. **Share pipeline and V2 switching:** synchronous network submission, mutable current protocol/pool context and untyped queued work mean full share/session correctness is not established. A protocol change during dequeue can still take a path that frees only the outer allocation. A V1 generation guard is not a V2 fix.
2. **Exact targets and unique work:** pool/network comparisons still use floating-point difficulty. The bounded serialized extranonce-counter change from #1987 was not adopted. These deserve dedicated endianness/boundary and real job-task tests before another optimization layer.
3. **Coinbase memory and parser limits:** a 64 KiB receive cap does not make every valid message safe for every downstream stack allocation. The existing ASCII coinbase routine uses a variable-length stack buffer; the binary routine can return on allocation failure without a usable result. These need a checked streaming-hash interface and caller failure propagation.
4. **Power/sensor error propagation:** not every voltage-setting or initialization failure becomes a latched fault; thermal recovery has not been fault-injected end to end. A PLL-valid value is not proof of a safe overclock. NaN/missing sensor behavior and real regulator/fan failures need explicit validation.
5. **Timing metrics and cleanup:** request timing slots and other shared fields need fuller synchronization/correlation review. Host ASan/UBSan is not a data-race detector and does not prove absence of leaks.

These remaining issues are why this candidate is not presented as production-approved or as solving all Bitaxe 601 problems.

## Required board acceptance before calling this a finished update

Use a recoverable test 601 with the existing working image and settings recorded. Perform ordinary application OTA; confirm board identity, Wi-Fi, pool credentials, configured voltage/frequency and the existing 1.95G all-time record. Confirm accepted shares on the intended pool and all four domains reporting fresh activity. Observe steady memory use, watchdog/restart counts, fan speed, ASIC/VR temperatures and actual applied clock/voltage.

Exercise planned pause/resume, Wi-Fi interruption, a pool that stays connected but stops sending complete messages, pool restoration, and explicit pool switching. Record time to accepted work, not just time to TCP connection. Test oversized/malformed jobs against a controlled local test pool, without submitting fabricated shares to a public pool. Test a simulated stale-domain register feed first; physical ASIC recovery must be a separate controlled test before enabling any recovery actuator. Electrical/fan fault tests require suitable instrumentation and existing shutdown safeguards.

Compare sustained accepted difficulty per elapsed time, rejection reasons, observed rate including downtime and joules per useful work at the same settings and similar conditions. Run repeated long-duration baselines/candidate soaks; 24–48 hours is a starting observation window, not statistical proof. Neither the best share nor absence of a found block is a suitable short-run pass/fail metric.

## Build identity, reproducibility and attribution

- Upstream base: `bitaxeorg/ESP-Miner` v2.15.3, commit `fb31c4fb7d975c839c827f4052ffa0415ef56793`, plus retained v1/v2 patches and this candidate's changes.
- ESP-IDF v6.0.2, commit `7101770dc6db2667b3c477cc31365dd1acd6db4e`; Xtensa GCC 15.2.0 tool release `esp-15.2.0_20251204`.
- App version: `v2.15.3-vex3-exp`. The image's cached IDF description includes `-dirty` because an unused RIOT-port symlink was absent during initial configuration; that symlink was subsequently restored. No RIOT code is part of this ESP32-S3 build.
- Local build helper accommodation: catch `psutil.NoSuchProcess`/`AccessDenied` in the component manager's CMake-parent lookup and fall back to its existing parent-PID fallback. This changes the host build helper, not firmware behavior. Registry API timeout set to five seconds for this environment.
- Thermal/PLL production changes and PLL tests were selected/adapted from [PR #1989](https://github.com/bitaxeorg/ESP-Miner/pull/1989), head `333b1bd694a4e5483220b2f71b9339ec1ec0a22c`, by `nokiexow`. Voltage-floor handling was added locally. Mask/statistics findings are also documented in [#1987](https://github.com/bitaxeorg/ESP-Miner/pull/1987) and [#1988](https://github.com/bitaxeorg/ESP-Miner/pull/1988).
- Liveness reference: [#1965](https://github.com/bitaxeorg/ESP-Miner/pull/1965), head `8cdade8b7b3f48fdc3f828e87b080b69806a3e56`, by `johnny9`. This candidate uses its own bounded reader and local host tests; the author's hardware results are not attributed to this binary.
- Domain-recovery research: [#2006](https://github.com/bitaxeorg/ESP-Miner/pull/2006), head `e6e52569dd8ad0241cdd82d9151ab0258b0e7a5f`, by `adamdecaf`. Its actual silent-domain recovery was not reproduced by its author; this candidate does not enable that restart policy.
- Exact-target research, still open here: [#2002](https://github.com/bitaxeorg/ESP-Miner/pull/2002), head `d00a60ba38359817c72df362bccf1d88b9b66fd3`, by `mutatrum`.
- Original GPL-3.0 license retained with the corresponding source. See `REPRODUCE-VEX3.md`, image information, source manifest and evidence logs in the archive.

**Firmware SHA-256:** `286e5c323a3ca2487ff2b571b262f8f0d1f5a4e6656262558e4f3e3a4533596f`.

This is the normal application-image format for the existing AxeOS firmware updater. Do not use it as a merged factory image or write it at address zero. No automatic rollback guarantee has been established by this audit.
