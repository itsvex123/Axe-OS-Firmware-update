"""Exercise the actual scoreboard and idle checkpoint against mock NVS."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
system = (root / "main/system.c").read_text()
f = system[system.index("void SYSTEM_checkpoint_mining_stats("):system.index("void SYSTEM_noinit_update(")]
headers = {
    "freertos/FreeRTOS.h": '''#pragma once
#include <stdbool.h>
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define taskENTER_CRITICAL(p) (*(p) += 1)
#define taskEXIT_CRITICAL(p) (*(p) -= 1)
''',
    "esp_err.h": "typedef int esp_err_t;\n#define ESP_OK 0\n",
    "esp_attr.h": "#define __NOINIT_ATTR\n",
    "esp_system.h": '''typedef int esp_reset_reason_t;
enum {ESP_RST_POWERON,ESP_RST_SW,ESP_RST_PANIC,ESP_RST_WDT,ESP_RST_TASK_WDT,ESP_RST_INT_WDT};
esp_reset_reason_t esp_reset_reason(void);
''',
    "esp_rom_crc.h": "#include <stdint.h>\nuint32_t esp_rom_crc32_le(uint32_t,const uint8_t*,uint32_t);\n",
    "nvs_config.h": '''#include <stdbool.h>
#include <stddef.h>
#define NVS_CONFIG_SCOREBOARD 1
char *nvs_config_get_string_indexed(int, int);
bool nvs_config_read_idle_blob(const char*,void*,size_t);
bool nvs_config_write_idle_blob(const char*,const void*,size_t);
''',
}
prefix = r'''
#include "nvs_config.h"
#include "scoreboard.h"
#include "mining_checkpoint.h"
#include "esp_system.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINING_CHECKPOINT_KEY "vex_minstats1"
typedef struct {bool ASIC_initalized; struct {Scoreboard scoreboard;} SYSTEM_MODULE;} GlobalState;

static int reason,writes,legacy;
static bool fail,priority;
static uint8_t storage[4096];
static size_t used;
static mining_checkpoint_t current,last_checkpoint,saved_totals;
static bool share_sender_candidate_busy(void){return priority;}
static mining_checkpoint_t mining_stats_snapshot(void){return current;}
int esp_reset_reason(void){return reason;}
uint32_t esp_rom_crc32_le(uint32_t hash,const uint8_t*bytes,uint32_t n)
{for(uint32_t i=0;i<n;i++)hash=(hash^bytes[i])*16777619u;return hash;}
char *nvs_config_get_string_indexed(int key,int i)
{
    assert(key==1);
    if (legacy && i==2) return strdup("1188.0;695;;1795026156;2788004408;9273344");
    if (legacy && i==3) return strdup("999.0;bad;;1;2;3junk");
    return legacy && i==0 ? strdup("1234.0;legacy;aabb;1;2;3") : NULL;
}
bool nvs_config_read_idle_blob(const char *key,void*data,size_t n)
{
    assert(strcmp(key,"vex_topshares1")==0);
    if(used!=n)return false;
    memcpy(data,storage,n);return true;
}
bool nvs_config_write_idle_blob(const char *key,const void*data,size_t n)
{
    ++writes;
    if(fail)return false;
    if(strcmp(key,MINING_CHECKPOINT_KEY)==0){assert(n==sizeof(saved_totals));memcpy(&saved_totals,data,n);}
    else {assert(strcmp(key,"vex_topshares1")==0&&n<=sizeof(storage));memcpy(storage,data,n);used=n;}
    return true;
}
'''
test = r'''
int main(void)
{
    retained_best_t best[2]={0};
    mining_best_note(best,50);mining_best_note(best,150);mining_best_note(best,120);
    assert(mining_best_read(best)==150);
    best[0].value=600; // a reset interrupted the replacement of the older slot
    assert(mining_best_read(best)==150);
    mining_best_note(best,620);assert(mining_best_read(best)==620);
    const mining_checkpoint_t before={.hashes_hi=1,.hashes_lo=UINT64_MAX}, after={.hashes_hi=2};
    assert(mining_hashes_after(&after,&before)&&!mining_hashes_after(&before,&after));

    GlobalState g={.ASIC_initalized=true};
    Scoreboard *sb=&g.SYSTEM_MODULE.scoreboard;
    ScoreboardEntry rows[MAX_SCOREBOARD];
    legacy=1;assert(scoreboard_init(sb)==0&&scoreboard_snapshot(sb,rows)==2&&!strcmp(rows[0].job_id,"legacy"));
    assert(!rows[1].extranonce2[0] && rows[1].nonce==2788004408u && rows[1].version_bits==9273344);

    // Top shares accumulate in RAM. Neither the writer nor an attempted
    // checkpoint may hit flash while the ASIC is working.
    current=(mining_checkpoint_t){.uptime=37,.best=2345,.hashes_hi=5,.hashes_lo=620};
    for(int i=1;i<=25;i++) scoreboard_add(sb,2000+i,"active","",1,i,0x4000);
    SYSTEM_checkpoint_mining_stats(&g);
    assert(!writes&&scoreboard_snapshot(sb,rows)==20&&rows[0].nonce==25&&rows[19].nonce==6);
    assert(!rows[0].extranonce2[0]);

    // Same application warm restart keeps the pending board. A pending
    // candidate also postpones the idle write.
    reason=ESP_RST_SW;
    assert(scoreboard_init(sb)==0&&scoreboard_snapshot(sb,rows)==20&&rows[0].nonce==25);
    g.ASIC_initalized=false;priority=true;
    SYSTEM_checkpoint_mining_stats(&g);assert(!writes);
    priority=false;fail=true;
    SYSTEM_checkpoint_mining_stats(&g);assert(writes==2&&!used&&!last_checkpoint.best);
    fail=false;SYSTEM_checkpoint_mining_stats(&g);
    assert(writes==4&&used&&saved_totals.best==2345&&saved_totals.hashes_hi==5);
    SYSTEM_checkpoint_mining_stats(&g);assert(writes==4);

    // A cold boot consumes the now-committed image. A damaged image
    // recovers from the original key set rather than bogus records.
    reason=ESP_RST_POWERON;
    assert(scoreboard_init(sb)==0&&scoreboard_snapshot(sb,rows)==20&&rows[0].nonce==25);
    storage[12]^=1;
    assert(scoreboard_init(sb)==0&&scoreboard_snapshot(sb,rows)==2&&!strcmp(rows[0].job_id,"legacy"));
    puts("PASS stats: warm/torn best record, legacy upgrade, no active or candidate flash writes, retry and coalescing, cold recovery");
}
'''
with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    for name, header in headers.items():
        target = tmp / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(header)
    source = tmp / "checkpoint.c"
    source.write_text(prefix + f + test)
    for opt in ("-O0", "-O2"):
        exe = tmp / "checkpoint"
        subprocess.run(["gcc", opt, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-I"+d, "-Imain/tasks",
                        str(source), "main/tasks/scoreboard.c", "-lm", "-o", str(exe)],
                       cwd=root, check=True)
        subprocess.run([str(exe)], check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
