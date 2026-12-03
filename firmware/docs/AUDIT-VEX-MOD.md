# v2.15.3-vex-mod master firmware

Hardware: Gamma 601, BM1370, ESP32-S3. Parent 7ba3390 (v3.6-safe-exp).
Working rollback baseline: 3361c54 (v3.5-fresh-exp).

The v3.6 adaptive guard could keep a reduced clock ceiling through manual
settings changes and pause/resume. Its recovery required temperatures below
52 C, so ordinary operation at 53–55 C could leave the clock capped.
This release removes the added adaptive guard and fan-target clamp, restoring
manual frequency/voltage control. It retains the baseline overheating,
regulator, sensor and fan fault protections and hardware range validation.

Repairs:
- Voltage rises before a clock increase; clock decreases before a voltage
  reduction when both settings decrease.
- Refresh sensor readings after ASIC restart, and track its restored frequency.
- Preserve exhausted eight-byte V1 extranonce cursor state across reissued work.
- Reject nonfinite TPS546 voltage commands before conversion or I2C writes.

Fresh-work timing, bounded asynchronous submission, candidate queue capacity,
result metadata snapshots and V1 transport lifetime protection are retained.
No new autotuner or automatic clock escalation is added. UI and partition
layout remain compatible. The UI is embedded; a separate www.bin is not needed.
The existing custom fields are available at /#/settings?oc. Voltage entries
are millivolts: 1200 means 1.2 V. Settings/history are not intentionally erased.

Tests compile actual source functions with hardware/network stubs. Run:

```
HOST_TEST_OPT=-O0 bash tools/host-tests/run.sh
HOST_TEST_OPT=-O2 bash tools/host-tests/run.sh
python tools/host-tests/test_dispatch.py
python tools/host-tests/test_manual_controls.py
python tools/host-tests/test_voltage_commands.py
python tools/audit-tests/run.py
python tools/audit-tests/run_final.py
idf.py build
python tools/check_job_session_codegen.py build
```

Frontend: npm ci, npm run build, npm run test:ci in main/http_server/axe-os.
Use ESP-IDF v6.0.2. Release evidence contains build configuration, logs and hashes.
Host tests use ASan/UBSan at O0/O2; LeakSanitizer is disabled in this environment.
QEMU uses a separate test image with quad PSRAM; the production image retains
the board's octal PSRAM configuration.

These checks do not measure actual hashrate, power, temperatures or pool latency.
No physical 601, identical-ambient A/B or endurance test was available.
No zero-bug, zero-stall or zero-share-loss guarantee is made. Queues are finite;
a candidate cannot preempt a socket write already in progress. Existing logging,
mutexes, allocation during work construction and asynchronous NVS writes remain.
V2 does not have every V1 concurrency property. Hardware overclock stability
must be measured on the board. The firmware checks the real job target; it
cannot predict nonces, force blocks, or benefit from discarding valid shares.
