# Gamma 601 Audit 6 — SV2 recovery and diagnostics

Only install the root OTA when published with matching checksum and audit6/verification. Audit 5 remains pinned at 48786d27b75887744cb0c436bc221765a8a47212. Build using .github/workflows/gamma-audit6.yml (Audit 5 bundles plus three source overlays, checked against firmware/).

Remove Noise handshake byte dumps including temporary key material. Retry immediately on established SV2 receive failure at most once per minute per task; normal retry budget, transport cleanup and certificate checks remain. Log 64-ACK windows separately for single and batch responses using last sequence, after unlocking. Not network RTT. No new task or tuning changes. Hardware comparison pending.
