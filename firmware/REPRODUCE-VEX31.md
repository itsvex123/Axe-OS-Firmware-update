# Reproduce the v3.1 latency candidate

This is the experimental `v2.15.3-vex3.1-exp` application image for the existing ESP-Miner/AxeOS update path. Read `AUDIT-VEX31.md` and the inherited `AUDIT-VEX3.md` for limits. No command here flashes a device or submits shares to a public pool.

Use ESP-IDF **v6.0.2**, commit `7101770dc6db2667b3c477cc31365dd1acd6db4e`, and its Xtensa GCC **15.2.0**, release `esp-15.2.0_20251204`. Node 22+, npm, CMake/Ninja, and host GCC/pthreads are required. The archive includes the actual `sdkconfig`, locked managed-component and frontend versions, prebuilt frontend bundle, and the secp256k1 submodule source at `0cdc758a56360bf58a851fe91085a327ec97685a`. Install managed components through ESP-IDF and frontend dependencies with `npm ci` as needed. ESP-IDF itself and compiler binaries are separate prerequisites.

Run host regressions from the source root:

```sh
bash tools/host-tests/run.sh
HOST_TEST_OPT=-O2 bash tools/host-tests/run.sh
gcc -O2 -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=thread -pthread \
  -Itools/host-tests/stubs -Icomponents/stratum/include \
  components/stratum/stratum_v1_transport.c tools/host-tests/test_job_latency.c \
  -o /tmp/vex31-latency-tsan
/tmp/vex31-latency-tsan
```

The normal host runner enables ASan/UBSan and disables LeakSanitizer for this environment. The separate ThreadSanitizer executable tests only the transport/session guard, not the whole firmware.

For a fresh frontend build, remove only its generated `dist` directory, then run `npm ci` and `npm run build` in `main/http_server/axe-os`. If reusing a firmware build directory, regenerate `embedded_web_ui.c/.h` with `tools/embed_web_ui.py` after the UI changes: the inherited CI CMake branch does not track individual bundle files as dependencies. A fresh firmware build directory also avoids stale embedded assets. After sourcing the ESP-IDF environment, build the firmware and inspect the actual production instructions:

```sh
GITHUB_ACTIONS=true idf.py -B build-v31 -DPROJECT_VER=v2.15.3-vex3.1-exp build
python tools/check_job_session_codegen.py build-v31
python -m esptool image-info build-v31/esp-miner.bin
```

`GITHUB_ACTIONS=true` selects local embedding of the prebuilt UI; it does not publish anything. The code-generation gate rejects software atomic helper calls and any call instruction in the job check. Production enables the ESP-IDF PSRAM atomics workaround; its broad `atomic_is_lock_free()` query includes read/modify/write operations and cannot establish the property of the loads/stores used here. The gate examines the compiled code instead. Do not disable the PSRAM workaround to make a test pass.

Build the target component tests from `test-ci`:

```sh
idf.py -B build-v31 -DIDF_TARGET=esp32s3 build
idf.py -B build-v31-psram -DIDF_TARGET=esp32s3 -DSDKCONFIG=sdkconfig.psram \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.psram.defaults' build
```

For each test build directory, merge and run using Espressif QEMU 9.2.2 (`esp_develop_9.2.2_20250817`):

```sh
python -m esptool --chip esp32s3 merge-bin --pad-to-size 16MB \
  -o flash_image.bin @flash_args
qemu-system-xtensa -machine esp32s3 -monitor none -nographic -no-reboot \
  -watchdog-action shutdown -drive file=flash_image.bin,if=mtd,format=raw \
  -m 4 -serial stdio
```

Keep stdin open through a terminal or parent process. Check the Unity summary, not merely process exit status. The inherited harness calls `exit(0)` after its summary; ESP-IDF routes that through `_exit`/abort. Test images are not user firmware. The PSRAM profile uses QEMU's supported quad memory mode to check the same compiler atomics workaround; the production firmware keeps its original octal settings. This does not check a real board's external-memory electrical behavior.

Browser suite: set `CHROME_BIN` to a working Chrome executable and run `npm run test:ci`. It could not launch Chrome in this execution environment; compiling its bundle is not a browser-test pass.

Host build accommodations: the component manager's CMake-parent PID lookup catches `psutil.NoSuchProcess`/`AccessDenied` and uses its existing `os.getppid()` fallback. `IDF_COMPONENT_API_TIMEOUT=5` bounds registry delays. These are host-only changes. Tool downloads, restored dependency sources, and fresh build directories were needed after an environment snapshot reverted. Build paths and timestamps can change image hashes; cross-machine bit-for-bit reproducibility is not claimed.

Physical acceptance still requires a recoverable 601: normal OTA, preserved settings/all-time record, accepted pool shares, domain activity, Wi-Fi recovery, temperatures, power, memory behavior, and a controlled long-duration comparison with the working firmware. Preserve the working image and settings before that experiment.
