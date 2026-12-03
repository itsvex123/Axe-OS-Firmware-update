> Historical v3.6 report. For this master release see AUDIT-VEX-MOD.md; the adaptive guard below is removed.

# VEX3.6 safe experiment: audit and validation

Base: `3361c54` (`v2.15.3-vex3.5-fresh-exp`). Target: Gamma 601,
ESP32-S3, one BM1370, TPS546. Firmware is a separate experimental branch;
the v3.5 image remains the rollback choice.

## Implemented

- The existing dedicated share sender now has a reserved four-entry candidate
  queue. It drains candidates ahead of the sixteen-entry ordinary queue.
  Neither queue makes the ASIC result task perform a socket write when full.
  Saturation is reported explicitly. A write already in progress cannot be
  preempted.
- V1 sender leases keep the transport alive through a write. The lifetime
  mutex is released before network I/O; connection retirement invalidates the
  work epoch, shuts down the socket, waits for active leases, then destroys it.
  Stratum V1 still uses **one** session/socket.
- The ASIC result task copies job metadata into bounded stack storage under
  the slot mutex rather than allocating and freeing two strings per result.
  The 8-byte V1 extranonce2 cursor is preserved across notify reissues in
  the same extranonce1 session, avoiding a repeated cursor start. New session
  prefixes reset it. The ASIC, not the ESP32, computes mining hashes.
- Gamma 601 only: automatic fan target is capped at 55 C. An independent
  clock-only guard reduces its ceiling by 25 MHz when ASIC reaches 55.5 C,
  predicts a near-term crossing, or VR reaches 85 C. Sustained reported
  hardware error over 4% can also reduce it after settling. Recovery is
  limited to 6.25 MHz per ten clean minutes below 52 C, never above the
  operator's requested clock. The existing hard overheat protection remains.
  This control target cannot guarantee the chip stays below 56 C if cooling
  contact fails. Voltage is never changed automatically.
- TPS546 command and operation writes now check the corresponding readable
  command register and report failure. This verifies the *command*, not the
  physical delivered voltage or BM1370 PLL frequency.

## What this cannot improve

- It cannot predict a winning nonce, route a high-difficulty nonce before it
  is computed, change Bitcoin difficulty, or increase the chance per hash.
  Better sustained valid hashing and prompt delivery are the only plausible
  software gains.
- No automatic voltage-floor search or clock climb was shipped. The user's
  cooling contact has previously shifted; without hardware soak data, a
  voltage search might increase errors or heat. The guard only backs off.
- A finite queue cannot guarantee delivery across arbitrary pool outages or
  indefinitely blocked writes. A full four-entry candidate queue still drops
  a candidate and logs an error. There is no second Stratum V1 session for
  an independent TX socket.
- Existing best-share and scoreboard persistence still writes NVS when a new
  record occurs. Removing those writes would risk losing the user's history;
  therefore the brief's absolute no-flash-while-mining condition is not met.
  Existing job generation also allocates while building a job. There is no
  sub-300-us handoff guarantee or zero-stall claim.
- The dashboard's reported `error_percentage` is a hardware counter rate,
  not a pool rejection rate. Do not subtract it twice from an already valid
  hashrate estimate. No A/B efficiency or stale-share improvement has been
  measured on the user's physical unit.

## Reproduction and result

Build with ESP-IDF v6.0.2 and the repository's npm dependencies:

```sh
cd main/http_server/axe-os && npm ci && npm run build
cd ../../.. && idf.py build
HOST_TEST_OPT=-O0 bash tools/host-tests/run.sh
HOST_TEST_OPT=-O2 bash tools/host-tests/run.sh
bash tools/host-tests/run_guard.sh
python tools/host-tests/test_dispatch.py
python tools/check_job_session_codegen.py build
```

The production app built for ESP32-S3. Image checksum and SHA-256 validation
hash passed `esptool image-info`; size 2,731,952 bytes fits the 4 MiB app
partition with about 35% free. The host harnesses passed at both optimization
levels under ASan/UBSan: sender queue saturation/priority, V1 transport
retirement and reconnect races, job reissue cursor, error/thermal guard, and
existing parser, power, work queue and monitor tests. The production object
for the result task has no direct malloc/free/strdup reference; job generation
still does allocate. QEMU status is recorded in the release manifest.

This is a **software-verified experimental image**, not a physically validated
performance improvement. A 24-hour temperature/power/hashrate run and a
longer pool acceptance comparison at matched ambient on this Gamma 601 are
needed before calling it better than v3.5. Keep the v3.5 OTA image available.
