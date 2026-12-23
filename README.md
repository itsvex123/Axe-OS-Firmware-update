# Gamma 601 Audit 9 · v2.15.4-vex-mod-dual-audit9
Use only the publication commit with audit9/verification and a matching ESP-MINER-SHA256.txt. Prior to publication the root image is still Audit 8.
[Audit 8 rollback](https://github.com/itsvex123/Axe-OS-Firmware-update/raw/f15d6d5287997e7a25fe68b9aaf72ed324fba901/esp-miner.bin).

SV1 and SV2 extended: discard superseded work before allocating metadata, preserving the final generation check. Distinguish a retired generation from unavailable hardware. Delay extended job allocation until input validation and merkle computation succeed. Use existing readings for two-minute BM1370 telemetry even when chart history is disabled. No change to cooling, clocks, or pool ACK semantics. No physical performance claims.

[Local Mac log comparison and instructions](audit9/mac/README.md). Firmware publication: 1f35529b06e7420dae18dc523abe393dcd58ecdc. The comparison script only reads exported logs.
