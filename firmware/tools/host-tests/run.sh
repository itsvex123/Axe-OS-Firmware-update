#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT
# LeakSanitizer cannot run in some traced/container environments. Address and
# undefined-behavior checks remain enabled.
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"
flags=("${HOST_TEST_OPT:--O0}" -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -pthread -Itools/host-tests/stubs)
gcc -Itools/host-tests/socket-stubs "${flags[@]}" -Icomponents/stratum/include components/stratum/stratum_socket.c tools/host-tests/test_pool_addresses.c -Wl,--wrap=getaddrinfo -Wl,--wrap=freeaddrinfo -o "$build_dir/pool_addresses"
gcc "${flags[@]}" -Icomponents/dns_server/include -Imain/http_server tools/host-tests/test_network_validation.c -o "$build_dir/network_validation"
python3 tools/host-tests/test_http_validation.py
python3 tools/host-tests/test_wifi_scan.py
"$build_dir/network_validation"
"$build_dir/pool_addresses"
gcc "${flags[@]}" -Itools/host-tests/uart-stubs -Icomponents/asic/include components/asic/bm1370_rx.c components/asic/crc.c tools/host-tests/test_uart_recovery.c -o "$build_dir/uart"
"$build_dir/uart"
gcc "${flags[@]}" -Icomponents/stratum/include components/stratum/stratum_write.c tools/host-tests/test_stratum_write.c -o "$build_dir/write"
"$build_dir/write"
gcc "${flags[@]}" -Imain main/work_queue.c tools/host-tests/test_work_queue.c -Wl,--wrap=clock_gettime -Wl,--wrap=pthread_cond_timedwait -o "$build_dir/queue"
"$build_dir/queue"
gcc "${flags[@]}" -Icomponents/stratum/include components/stratum/stratum_v1_transport.c tools/host-tests/test_stratum_v1_transport.c -o "$build_dir/v1_transport"
timeout 20 "$build_dir/v1_transport"
gcc "${flags[@]}" -Icomponents/stratum/include components/stratum/stratum_v1_transport.c tools/host-tests/test_job_latency.c -o "$build_dir/job_latency"
"$build_dir/job_latency"
gcc "${flags[@]}" -Imain/tasks main/tasks/mining_health.c tools/host-tests/test_health.c -lm -o "$build_dir/health"
gcc "${flags[@]}" -Icomponents/asic/include tools/host-tests/test_gamma_schedule.c -lm -o "$build_dir/gamma_schedule"
"$build_dir/gamma_schedule"
gcc "${flags[@]}" -Imain/tasks tools/host-tests/test_efficiency.c -lm -o "$build_dir/efficiency"
"$build_dir/efficiency"
"$build_dir/health"
for source in websocket log_ring; do
    if [ "$source" = websocket ]; then target=main/http_server/websocket.c; else target=main/log_buffer.c; fi
    gcc -Itools/host-tests/websocket-stubs "${flags[@]}" -fno-pie -no-pie -Imain/http_server -Imain "tools/host-tests/test_$source.c" "$target" -o "$build_dir/$source"
    "$build_dir/$source"
done
gcc -Itools/host-tests/power-stubs "${flags[@]}" -Icomponents/asic/include -Imain/power components/asic/pll.c components/asic/frequency_transition_bmXX.c tools/host-tests/test_power.c -lm -o "$build_dir/power"
"$build_dir/power"
gcc "${flags[@]}" -Icomponents/stratum/include components/stratum/version_mask.c tools/host-tests/test_version_mask.c -o "$build_dir/mask"
"$build_dir/mask"
gcc "${flags[@]}" -Icomponents/stratum/include components/stratum/stratum_reader.c tools/host-tests/test_reader.c -fno-builtin-memmove -Wl,--wrap=malloc -Wl,--wrap=realloc -Wl,--wrap=memmove -o "$build_dir/reader"
"$build_dir/reader"
gcc -Itools/host-tests/monitor-stubs "${flags[@]}" -Imain/tasks main/tasks/hashrate_monitor_task.c main/tasks/mining_health.c tools/host-tests/test_monitor.c -lm -o "$build_dir/monitor"
"$build_dir/monitor"
gcc "${flags[@]}" -Imain -Imain/tasks main/work_queue.c tools/host-tests/test_fresh_work.c -o "$build_dir/fresh"
"$build_dir/fresh"
gcc -Itools/host-tests/share-stubs "${flags[@]}" -Icomponents/stratum/include -Imain -Imain/tasks \
  components/stratum/stratum_format.c components/stratum/mining_target.c main/tasks/share_sender.c tools/host-tests/test_share_sender.c -o "$build_dir/share_sender"
"$build_dir/share_sender"
python3 tools/host-tests/test_r2.py
python3 tools/host-tests/test_pool_settings.py
python3 tools/host-tests/test_dispatch.py
python3 tools/host-tests/test_serial_init.py
python3 tools/host-tests/test_asic_baud.py
python3 tools/host-tests/test_asic_retry.py
python3 tools/host-tests/test_boot_overheat.py
python3 tools/host-tests/test_failback.py

python3 tools/host-tests/test_coordinator.py
python3 tools/host-tests/test_checkpoints.py
python3 tools/host-tests/test_board_energy.py
if [ -n "${VEX_CJSON_DIR:-}" ] || [ -f managed_components/espressif__cjson/cJSON/cJSON.c ]; then
    python3 tools/host-tests/test_v1_handoff.py
fi
python3 tools/host-tests/test_gamma_tx.py
python3 tools/host-tests/test_manual_controls.py
python3 tools/host-tests/test_voltage_commands.py
# Independent GitHub QA branch regression suites.
gcc "${flags[@]}" -fno-sanitize-recover=all -fno-pie -no-pie -Imain/tasks -Icomponents/asic/include -Icomponents/stratum/include tools/host-tests/test_gamma_stress.c -lm -o "$build_dir/gamma_stress"
"$build_dir/gamma_stress"
HOST_TEST_OPT="${HOST_TEST_OPT:--O0}" python3 tools/host-tests/test_sender_stress.py
