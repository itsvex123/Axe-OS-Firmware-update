# Gamma 601 · VEX dual Audit 5

Experimental ESP-Miner v2.15.4 for the Bitaxe Gamma 601 (BM1370), with Stratum V1 and SV2 Standard/Extended support. The known-good [Audit 4 binary and checksum](https://github.com/itsvex123/Axe-OS-Firmware-update/tree/1d4c16bd16f68ea4314b091bd6257868e69896b4) remain available.

[Changes and bench checklist](audit5/AUDIT.md) · [reviewable patch series](audit5/patches) · [source commit](audit5/source.lock) · [build and emulator runs](https://github.com/itsvex123/Axe-OS-Firmware-update/actions/workflows/gamma-audit5.yml).

The build publishes the new app OTA as `esp-miner.bin` alongside `ESP-MINER-SHA256.txt`, full browsable source under `firmware/`, and evidence under `audit5/verification/` after its software gates pass. Use AxeOS's **firmware** upload; this is not a USB factory image. In the source-only checkpoint, there is deliberately no root binary. Use the previous release until the new image has been published.

Restore this revision independently from the two bundles:

```sh
git clone --no-checkout VEX-Gamma601-Audit4.bundle src
git -C src fetch ../audit5/source.bundle refs/heads/vex/dual-audit5
git -C src checkout --detach FETCH_HEAD
test "$(git -C src rev-parse HEAD)" = "$(cat audit5/source.lock)"
```
