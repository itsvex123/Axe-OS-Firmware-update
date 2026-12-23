# Gamma 601 local comparison
Use Python 3.9+ on macOS. No packages, credentials or devices required. From the downloaded folder run:
```
python3 gamma_compare.py
```
Choose exported AxeOS text logs in the file picker. If Python has no Tk, run `python3 gamma_compare.py "A.txt" "B.txt"`. Test with `python3 test_compare.py`.

Use separate runs with the same firmware, cooling, ambient temperature, dashboard activity and pool. Compare SV1 and SV2 first at the same settings. Then change only one setting at a time. Keep protections on. After thermal stabilization use equal intervals (ideally at least 24 h per protocol); trim startup and unrelated runs from copies of logs. Check for BM1370 sample lines every ~120 s. Repeat A/B in reverse order before deciding. Log export buffers can roll over; save in time.

These are sampled estimates: effective GH/s = reported GH/s × (1 − HW_pct/100); board J/TH = 1000 × sum(board watts) / sum(effective GH/s). Compare against accepted difficulty per time at the pool, uptime and independently measured wall energy. Missing or unpaired readings, variable clock, large voltage swings, gaps and sender faults prevent automatic ranking. Equal counts do not guarantee matched conditions. RPM, room temperature, pool identity and PSU conditions must be checked separately. A zero failure counter is not proof that a winning block was delivered. The tool never changes settings.

AxeOS logs can contain network and wallet identifiers; keep them local.
