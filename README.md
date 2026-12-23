# Gamma 601 Audit 10 · v2.15.4-vex-mod-dual-audit10

Audit 10 source candidate. Until the validation workflow has published Audit 10 evidence and a matching checksum, the root OTA remains Audit 9. Do not install that file as Audit 10.

[Verified Audit 9 rollback](https://github.com/itsvex123/Axe-OS-Firmware-update/raw/1f35529b06e7420dae18dc523abe393dcd58ecdc/esp-miner.bin).

The Mac comparison tool is removed. BM1370 on-device diagnostic estimates are logged without changing settings. These estimates are not pool-credited hashrate or wall-power efficiency. No new physical-performance claim is made.

## Changed in Audit 10

- Gamma 601 HCN/actual-PLL-aware work refresh with current hardware version mask, bounded by the prior timeout. No new overclock or thermal limit.
- Persistent weak-domain diagnostics, with stale/inconsistent samples rejected. No autonomous reboot on an apparent weak domain.
- Qualified pool outage recovery, Stratum-V2 socket-completion timing and credited-difficulty accounting. Full 256-bit network-target classification and existing reserved block-candidate delivery path retained. A higher-difficulty share does not make a block more likely.
- Thermal cooldown requires consecutive valid safe readings; missing sensor data fails closed. Existing dual-chip protection retained.
- Asynchronous HTTP-server WebSocket work queue, bounded pending work, descriptor generation checks, bounded inbound memory, and log coalescing.
- On-device paired-sample valid-rate and board-energy estimates; no automatic tuning or host companion. Independent wall measurements and pool credit are needed to quantify physical improvements.

## Research references

- [ESP-Miner unified ASIC job scheduling](https://github.com/bitaxeorg/ESP-Miner/pull/2093), [HCN calculation](https://github.com/bitaxeorg/ESP-Miner/pull/2113), [sparse mask issue](https://github.com/bitaxeorg/ESP-Miner/issues/2176), and [weak domain report](https://github.com/bitaxeorg/ESP-Miner/issues/2004). These motivate bounded changes; they do not establish a fault on this physical board.
- [Stratum V2 mining protocol](https://stratumprotocol.org/specification/05-mining-protocol/): credit differs from the difficulty of individual hashes; ACK timing is not local transport latency.
- [ESP-IDF performance guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/performance/speed.html), [HTTP server documentation](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32/api-reference/protocols/esp_http_server.html).
- [Bitcoin block header and target](https://developer.bitcoin.org/reference/block_chain.html).
- [TPS546 power controller](https://www.ti.com/lit/ds/symlink/tps546d24.pdf), [EMC2101 sensor](https://www.microchip.com/content/dam/mchp/documents/OTH/ProductDocuments/DataSheets/2101.pdf).
- [Upstream release history](https://github.com/bitaxeorg/ESP-Miner/releases) and [2.16 release candidate API compatibility report](https://github.com/bitaxeorg/ESP-Miner/issues/2187). Do not blindly rebase the verified dual-protocol fork.
