"""Exercise the real heartbeat transitions without a board or internet pool."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / "main/tasks/protocol_coordinator.c").read_text()
qualify = src[src.index("static bool qualify_pool("):src.index("// Switch from primary to fallback pool.")]
heartbeat = src[src.index("static void switch_to_primary("):src.index("// Number of consecutive pool failures")]
intervals = "\n".join(line for line in src.splitlines() if line.startswith(("#define HEARTBEAT_INTERVAL_MS", "#define INITIAL_HEARTBEAT_DELAY_MS", "#define RECOVERY_PROBE_INTERVAL_MS", "#define INITIAL_RECOVERY_PROBE_MS")))
probe_delay = src[src.index("unsigned ms = paused ?"):src.index("            next_probe_us = now +")]
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef void *TaskHandle_t;
enum {STRATUM_PROTOCOL_V1,STRATUM_PROTOCOL_V2,COORD_STATE_RUNNING_FALLBACK,COORD_STATE_RUNNING_PRIMARY};
typedef int stratum_protocol_t;
typedef struct {stratum_protocol_t protocol;} PoolConfig;
typedef struct GlobalState {
    int stratum_queue;
    stratum_protocol_t stratum_protocol;
    struct {
        bool is_using_fallback,use_fallback_stratum,hardware_fault;
        char hardware_fault_msg[128];
        unsigned primary_pool_index,secondary_pool_index;
        PoolConfig pools[2];
    } SYSTEM_MODULE;
} GlobalState;
typedef struct {GlobalState *state;TaskHandle_t coordinator;bool use_fallback;} stratum_v2_probe_args_t;
#define MALLOC_CAP_SPIRAM 1
#define pdPASS 1
#define pdTRUE 1
#define eSetValueWithOverwrite 0
#define portMAX_DELAY 65535
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
static int s_state,s_primary_protocol,s_running_protocol;
static bool s_heartbeat_enabled,s_v2_should_shutdown,s_v1_should_shutdown;
static bool receiver_ready,create_ok,stop_ok,wifi,candidate;
static unsigned starts,stop_calls,resets,clears,adopts,cancels,tries;
static GlobalState *state;
static void stratum_v2_probe_task(void *p) {(void)p;assert(0);}
static void stratum_v1_probe_task(void *p) {(void)p;assert(0);}
static bool share_sender_try_handoff(GlobalState*g,bool v2) {assert(g==state&&v2==(s_running_protocol==STRATUM_PROTOCOL_V2));return !candidate;}
static int xTaskCreateWithCaps(void (*fn)(void *),const char *name,int stack,void *p,int prio,TaskHandle_t *out,int caps)
{
    stratum_v2_probe_args_t *args=p;
    bool v2 = s_primary_protocol == STRATUM_PROTOCOL_V2;
    assert(fn==(v2?stratum_v2_probe_task:stratum_v1_probe_task)&&name&&stack==(v2?12288:8192)&&prio==5&&caps==1);
    assert(args->state==state&&args->coordinator==(void*)1&&!args->use_fallback);
    assert(state->SYSTEM_MODULE.is_using_fallback&&!stop_calls);
    tries++;
    if (!create_ok) return 0;
    *out=(void*)2;return pdPASS;
}
static TaskHandle_t xTaskGetCurrentTaskHandle(void) {return (void*)1;}
static int xTaskNotifyWait(int a,int b,uint32_t *val,int timeout)
{assert(!a&&!b&&timeout==portMAX_DELAY);*val=receiver_ready;return pdTRUE;}
static void xTaskNotify(TaskHandle_t task,uint32_t value,int mode)
{
    assert(task==(void*)2&&mode==0);
    if (value) {
        assert((s_primary_protocol==STRATUM_PROTOCOL_V2?!s_v2_should_shutdown:!s_v1_should_shutdown)&&state->stratum_protocol==s_primary_protocol);
        assert(!state->SYSTEM_MODULE.is_using_fallback&&clears==1&&resets==1);
        adopts++;
    } else cancels++;
}
static bool stop_running_task(GlobalState *gs)
{assert(gs==state&&gs->SYSTEM_MODULE.is_using_fallback);stop_calls++;return stop_ok;}
static void queue_clear(int *q) {assert(q==&state->stratum_queue);clears++;}
static void reset_share_stats(GlobalState *gs) {assert(gs==state);resets++;}
static bool wifi_is_connected(void) {return wifi;}
'''
schedule = intervals + "\nstatic unsigned probe_ms(bool paused, bool recovery_initial_delay, bool heartbeat_initial_delay) { " + probe_delay + " return ms; }\n"
main = r'''
int main(void)
{
    assert(probe_ms(true,true,false)==3000);
    assert(probe_ms(true,false,false)==30000);
    assert(probe_ms(false,false,true)==10000);
    assert(probe_ms(false,false,false)==60000);
    for(unsigned mode=0;mode<9;mode++) {
        GlobalState g={0};
        state=&g;
        g.SYSTEM_MODULE.secondary_pool_index=1;
        g.SYSTEM_MODULE.is_using_fallback=true;
        g.SYSTEM_MODULE.use_fallback_stratum=mode==2;
        s_primary_protocol=mode<6?STRATUM_PROTOCOL_V2:STRATUM_PROTOCOL_V1;
        g.SYSTEM_MODULE.pools[0].protocol=s_primary_protocol;
        s_state=COORD_STATE_RUNNING_FALLBACK;s_running_protocol=STRATUM_PROTOCOL_V1;
        s_heartbeat_enabled=s_v2_should_shutdown=s_v1_should_shutdown=true;
        candidate=mode==8;
        receiver_ready=mode!=0&&mode!=6;create_ok=mode!=1;stop_ok=mode!=4;wifi=mode!=3;
        tries=starts=stop_calls=resets=clears=adopts=cancels=0;
        do_heartbeat_probe(&g);
        if (mode==5||mode==7) {
            assert(stop_calls==1&&clears==1&&resets==1&&!cancels&&!g.SYSTEM_MODULE.is_using_fallback);
            assert(!s_heartbeat_enabled&&s_state==COORD_STATE_RUNNING_PRIMARY);
            assert(adopts==1&&!starts);
        } else {
            assert(g.SYSTEM_MODULE.is_using_fallback&&!clears&&!resets&&!adopts&&!starts);
            assert(stop_calls==(mode==4)&&cancels==(mode==4||mode==8));
            if(mode==2||mode==3)assert(!tries);
        }
    }
    puts("PASS coordinator: no failback on a failed qualification, manual fallback, offline Wi-Fi, receiver creation failure, shutdown timeout, or candidate in flight");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "coordinator.c"
    path.write_text(prefix + qualify + heartbeat + schedule + main)
    for opt in ["-O0", "-O2"]:
        out = Path(tmp) / "coordinator"
        subprocess.run(["gcc", opt, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-o", str(out), str(path)], check=True)
        subprocess.run([str(out)], check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
