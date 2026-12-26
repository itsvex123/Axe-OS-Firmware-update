# Gamma 601 Audit 11 · v2.15.4-vex-mod-dual-audit11.1

Audit 11.1 OTA published after build, browser and host regressions, trust-store verification and QEMU validation. See audit11/verification and ESP-MINER-SHA256.txt.

[Verified Audit 10 rollback](https://github.com/itsvex123/Axe-OS-Firmware-update/raw/7345d66a93399a6e5ba32ae2721d2205206e7671/esp-miner.bin).

The Mac comparison tool remains removed. The branch targets the Gamma 601 BM1370. No increased clock, voltage, thermal limits or automatic tuning are part of this release. Physical performance requires matched real-device measurements; host benchmarks and simulated ACKs do not prove device or pool latency. Keep the miner on a trusted LAN. Normal AxeOS firmware and custom frontend uploads and boot partition selection require no physical button. Local-network restrictions, firmware image validation, AP-mode restrictions and failure handling remain. The original Audit 11 firmware, if already installed, requires its existing unlock once to install this correction.

## Candidate objectives

- Fail-closed safety initialization, checked regulator protection programming and validated/configuration recovery.
- Bounded captive setup DNS and HTTP parsing, LAN peer validation, normal AxeOS update controls and safer credential staging.
- Reset-aware ASIC work and mask handling; preserve unique search space, fresh work and the qualified candidate lane.
- Reduce log-ring scan overhead and improve coherent, freshness-aware telemetry; do not report stale hashrate or estimated board power as independently measured wall efficiency.
- Trustworthy AxeOS polling, reconnects, device targeting, pool operations, TLS and update status. Preserve the holiday snow effect with reduced-motion and tab lifecycle support.
- Pinned validation toolchain, browser and host regressions, trust-store and embedded asset verification, QEMU and binary integrity.

## Reference and validation

- [Stratum V2 mining protocol](https://stratumprotocol.org/specification/05-mining-protocol/): ACK aggregation is a server behavior, and duplicate work is not increased valid hashrate.
- [ESP-IDF UART guide](https://docs.espressif.com/projects/esp-idf/en/release-v6.0/esp32s3/api-reference/peripherals/uart.html), [HTTP server](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32/api-reference/protocols/esp_http_server.html), [ESP32-S3 performance](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/performance/speed.html).
- [TI TPS546 regulator](https://www.ti.com/lit/ds/symlink/tps546d24.pdf), [ESP-IDF OTA recovery](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32s3/api-reference/system/ota.html).
- [Upstream release history](https://github.com/bitaxeorg/ESP-Miner/releases). Selective validated improvements, not a blind rebase or irreversible security-fuse change.

## Independent review and regression evidence

- Correctness: reserve true network-target candidates ahead of ordinary unstarted frames, bounded admission retry and explicit saturation/retired-generation diagnostics; never replay an invalidated header on a different epoch. A partially sent transport frame cannot be preempted safely. Finite queues and unavailable pools remain real boundaries.
- Performance: bounded non-disruptive Wi-Fi scan and reconnect timer handling; lower host log/queue overhead; existing valid-job and candidate timing semantics preserved. [Matched host comparison](audit11/benchmarks/README.md) includes raw samples, not claimed physical gains.
- Hardware safety: fail-closed clock-command errors and bounded UART drain before VCORE reduction; immediate emergency reset/off rather than a prolonged ramp; cold boot/retry guards. If interrupted overheat flag is persisted, ASIC remains off. Physically verify cooling, restore a known conservative profile, disable overheat mode through Settings and explicitly restart when safe. Thermal/voltage limits are not raised.
- Imported QA tests: `qa/audit10-timing-stress` at `81f5a02cacb8a05e59849944201b030438d0ec28` and `qa/gamma-sender-stress` at `6dac2194eb454e9b602eb074f7737ca7ee215ecc`. Legacy focused/final host harnesses restored against current production source; expanded CI gates include these tests.
- No automatic bootloader rollback implied: existing prior verified OTA remains available for deliberate manual rollback. Native on-board verification of power/thermal behavior, UART wire completion, RF/connection recovery, real pool acceptance and energy efficiency is outstanding. No physical firmware writes performed.
