# Reproduce v3 candidate validation

This is a GPL-3.0 experimental fork of ESP-Miner v2.15.3, not a certified hardware release. Read AUDIT-VEX3.md first. The source archive includes exact application sdkconfig, dependency lock, frontend lock and the saved production frontend bundle.

Prerequisites: ESP-IDF 6.0.2, its ESP32-S3 compiler, Node 22+, npm, CMake/Ninja, GCC/pthreads for host tests. The executed toolchain was Xtensa GCC 15.2.0 (`esp-15.2.0_20251204`), esptool 5.4.0 and Espressif QEMU 9.2.2 (`esp_develop_9.2.2_20250817`). Timestamps and filesystem paths can affect binary identity; bit-for-bit reproducibility across machines is not asserted.

From the source root:

```sh
bash tools/host-tests/run.sh
HOST_TEST_OPT=-O2 bash tools/host-tests/run.sh
```

These compile the real reader/writer, transport guard, queue, PLL/ramp, health policy, mask helper and monitor task, with simulated boundaries. No board is accessed. ASan/UBSan are enabled; leak detection is disabled for the execution environment.

Build the UI with `npm ci` and `npm run build` in `main/http_server/axe-os`. The archived `dist/axe-os` is the bundle used for this candidate. Source the installed ESP-IDF environment, then run:

```sh
GITHUB_ACTIONS=true idf.py -B build-vex3 -DPROJECT_VER=v2.15.3-vex3-exp build
python -m esptool image-info build-vex3/esp-miner.bin
```

`GITHUB_ACTIONS=true` selects the repository's prebuilt-frontend embedding path; it does not publish anything. The output is the application image, not a factory image. No flashing command is part of validation here.

For target component tests, enter `test-ci`, run `idf.py -B build-vex3 build`, then from that build directory:

```sh
esptool --chip esp32s3 merge-bin --pad-to-size 16MB -o flash_image.bin @flash_args
qemu-system-xtensa -machine esp32s3 -monitor none -nographic -no-reboot -watchdog-action shutdown -drive file=flash_image.bin,if=mtd,format=raw -m 4 -serial stdio
```

Keep stdin open (a terminal or a parent process holding a pipe); immediate EOF can make QEMU exit before tests execute. Check the Unity summary, not merely QEMU's exit code. The current harness calls `exit(0)` after its summary, which routes through ESP-IDF `_exit`/abort. The archived run reports 76 tests, 0 failures, 0 ignored.

The test project uses a 2 MB image-header flash setting padded to 16 MB for QEMU; this is separate from the actual 16 MB production application configuration. It is not an image to flash onto the user's board.

Browser tests: run `npm run test:ci` with a working Chrome executable in `CHROME_BIN`. That runner did not execute browser cases in this environment because Chrome could not launch. Production bundle generation passed.

Build-environment details and the small host-only component-manager workaround are documented in the audit. Physical validation must use an instrumented, recoverable 601; no included test certifies ASIC, fan, regulator, Wi-Fi or OTA behavior.
