# Gamma 601 Audit 8 · v2.15.4-vex-mod-dual-audit8

[Audit 7 rollback](https://github.com/itsvex123/Axe-OS-Firmware-update/raw/9de5be56ebfe269f8aa92e7e57055e83218dc0f4/esp-miner.bin). Use the root OTA only with matching SHA-256 and audit8/verification after the Actions workflow passes.

* A01–03: retain exact 128-ACK ranks. Split pre-crypto, encryption and local socket maxima. Track batch oldest when the successful range can be identified (including known errors over short spans). Last-sequence and oldest timings start at local write completion, not pool receipt. Missing or ambiguous replies are not fabricated. Dashboard timer unchanged.
* A04–05: exercise tip change between lease acquisition and sequence reservation. Count failed queue admission and candidate failures in addition to sender outcomes; candidate failures overlap other counters. Firmware cannot confirm delivery during outages.
* B01/C07: classify ECONNRESET at HTTP receive; retain first and every 16th with HTTP vs WS counters. External resets still possible. B02: station configuration already precedes startup; no unproven change to roaming or the SDK.
* B03–04: one transport lease per SV2 send, one-tick notification retries under backpressure, one lock to take newest work, retire prior BM1370 allocation outside the slot lock after UART submission. B05: preserve legacy import. B06: sample existing statistics every 120 s when enabled; usable refers only to active paired hash/error measurements. Board power is not wall power.
* C01–06: retain Audit 7 units, reduced coinbase logging, regulator checks, alert diagnostics and window sizes.

Test using same ambient, MHz/mV, cooling, pool and dashboard load. Compare accepted difficulty per wall joule, local timing and replies separately. No guaranteed pool delay, block odds or thermal improvement. Source is firmware/ over the locked Audit 5 bundles; build via .github/workflows/gamma-audit8.yml.
