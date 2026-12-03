"""Exercise firmware pool-settings ownership with stubbed parsing and NVS."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
code = (root / "main/system.c").read_text()
state = (root / "main/global_state.h").read_text()

def function(name):
    start = re.search(r"^[^\n]*\b" + name + r"\([^;]*?\)\s*\{", code, re.M)
    assert start, name
    depth, end = 1, start.end()
    while depth:
        depth += (code[end] == "{") - (code[end] == "}")
        end += 1
    return code[start.start():end]

pool_type = re.search(r"typedef struct PoolConfig\b[^}]*} PoolConfig;", state).group(0)
program = r'''
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef enum { STRATUM_PROTOCOL_V1, STRATUM_PROTOCOL_V2 } stratum_protocol_t;
''' + pool_type + r'''
#define MAX_POOLS 8
#define NVS_CONFIG_POOL 4
typedef struct {
    PoolConfig pools[MAX_POOLS], *staged_pools[MAX_POOLS];
    pthread_mutex_t pool_settings_lock;
} SystemModule;
typedef struct { SystemModule SYSTEM_MODULE; } GlobalState;
static bool nvs_ok = true;
static int writes;
static bool parse_pool_config_json(const char *s, PoolConfig *cfg, int slot) {
    (void)slot;
    cfg->url = strdup(s);
    cfg->user = strdup("sample");
    cfg->pass = strdup("test");
    cfg->cert = strdup("");
    cfg->sv2_authority_pubkey = strdup("");
    return strcmp(s, "unparseable") != 0;
}
static bool nvs_config_set_string_indexed(int key, int slot, const char *value) {
    assert(key == NVS_CONFIG_POOL && slot == 1 && value);
    writes++;
    return nvs_ok;
}
''' + "\n".join(function(n) for n in
    ("free_staged_pool", "SYSTEM_save_pool_settings", "SYSTEM_saved_pool_locked")) + r'''
static GlobalState g;
static const char boot_url[] = "boot-pool";
static void *inspect_saved(void *arg) {
    (void)arg;
    for (int i = 0; i < 5000; ++i) {
        pthread_mutex_lock(&g.SYSTEM_MODULE.pool_settings_lock);
        const PoolConfig *p = SYSTEM_saved_pool_locked(&g.SYSTEM_MODULE, 1);
        assert(p->url && (p->url == boot_url || !strcmp(p->url, "new-pool-a") || !strcmp(p->url, "new-pool-b")));
        pthread_mutex_unlock(&g.SYSTEM_MODULE.pool_settings_lock);
    }
    return NULL;
}
int main(void) {
    pthread_mutex_init(&g.SYSTEM_MODULE.pool_settings_lock, NULL);
    g.SYSTEM_MODULE.pools[1].url = (char *)boot_url;
    assert(SYSTEM_saved_pool_locked(&g.SYSTEM_MODULE, 1)->url == boot_url);
    assert(!SYSTEM_save_pool_settings(&g, -1, "invalid slot") && writes == 0);
    assert(!SYSTEM_save_pool_settings(&g, 1, "unparseable") && writes == 0);
    pthread_t reader;
    assert(!pthread_create(&reader, NULL, inspect_saved, NULL));
    for (int i = 0; i < 1000; ++i) {
        assert(SYSTEM_save_pool_settings(&g, 1, i % 2 ? "new-pool-a" : "new-pool-b"));
        assert(g.SYSTEM_MODULE.pools[1].url == boot_url);
    }
    assert(!pthread_join(reader, NULL));
    nvs_ok = false;
    assert(!SYSTEM_save_pool_settings(&g, 1, "failed-write"));
    assert(!strcmp(SYSTEM_saved_pool_locked(&g.SYSTEM_MODULE, 1)->url, "new-pool-a"));
    nvs_ok = true;
    assert(SYSTEM_save_pool_settings(&g, 1, ""));
    assert(!strcmp(SYSTEM_saved_pool_locked(&g.SYSTEM_MODULE, 1)->url, ""));
    assert(g.SYSTEM_MODULE.pools[1].url == boot_url);
    free_staged_pool(g.SYSTEM_MODULE.staged_pools[1]);
    pthread_mutex_destroy(&g.SYSTEM_MODULE.pool_settings_lock);
    puts("PASS pool edits never replace live pointers: repeated edits, concurrent read, queue failure and deletion");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "pool.c"
    source.write_text(program)
    binary = str(Path(tmp) / "pool")
    for opt in ("-O0", "-O2"):
        subprocess.run(["gcc", opt, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread",
                        "-fsanitize=address,undefined", "-g", str(source), "-o", binary], check=True)
        print(opt, "pool settings", flush=True)
        subprocess.run([binary], env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"}, check=True)
