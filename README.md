# Gamma 601 Audit 7 · v2.15.4-vex-mod-dual-audit7

Use the root esp-miner.bin only after Actions publishes its checksum and audit7/verification. Audit 6 rollback: [original OTA](https://github.com/itsvex123/Axe-OS-Firmware-update/raw/f361de9e1a6f539ae2f832783fca51e79fb1680b/esp-miner.bin).

Build from firmware/ using .github/workflows/gamma-audit7.yml. Audit 5 bundles are the base, not the current source. No settings reset required.

SV2 post-write ACK windows are 128 single or batch-last replies, with exact nearest-rank p50/p99, max, and oldest maximum only for contiguous identifiable batches. Post-write starts at local socket return, not arrival at pool. Dashboard retains end-to-end response time. Local work/nonce windows are 128 events with 125 us upper bounds through 7875 us and max above. Use identical pool, clock, voltage, ambient, fan and dashboard load to compare branches. No 40 ms promise or measured energy improvement. Legacy scoreboard import accepts empty extranonce on fallback; it never overwrites an existing valid snapshot.
