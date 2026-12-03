#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "stratum_api.h"
#include "cJSON.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
static int fail_at,calls,live;
static void *fmalloc(size_t n){if(++calls==fail_at)return NULL;void*p=malloc(n);if(p)live++;return p;}
static void *fcalloc(size_t n,size_t z){void*p=fmalloc(n*z);if(p)memset(p,0,n*z);return p;}
static char *fstrdup(const char*s){size_t n=strlen(s)+1;char*p=fmalloc(n);if(p)memcpy(p,s,n);return p;}
static void ffree(void*p){if(p){live--;free(p);}}
#define malloc fmalloc
#define calloc fcalloc
#define strdup fstrdup
#define free ffree
static const uint8_t hex_val_table[256] = {
    ['0'] = 0, ['1'] = 1, ['2'] = 2, ['3'] = 3, ['4'] = 4,
    ['5'] = 5, ['6'] = 6, ['7'] = 7, ['8'] = 8, ['9'] = 9,
    ['a'] = 10, ['b'] = 11, ['c'] = 12, ['d'] = 13, ['e'] = 14, ['f'] = 15,
    ['A'] = 10, ['B'] = 11, ['C'] = 12, ['D'] = 13, ['E'] = 14, ['F'] = 15
};

size_t hex2bin(const char *hex, uint8_t *bin, size_t bin_len)
{
    size_t len = 0;

    while (len < bin_len && hex[0]) {
        if (!hex[1]) {
            bin[len++] = hex_val_table[(unsigned char)hex[0]] << 4;
            break;
        }
        bin[len++] = (hex_val_table[(unsigned char)hex[0]] << 4) | hex_val_table[(unsigned char)hex[1]];
        hex += 2;
    }

    return len;
}
void STRATUM_V1_free_mining_notify(mining_notify * mining_notify)
{
    if (!mining_notify) return;
    free(mining_notify->job_id);
    free(mining_notify->prev_block_hash);
    free(mining_notify->coinbase_1);
    free(mining_notify->coinbase_2);
    free(mining_notify->merkle_branches);
    free(mining_notify->extranonce_snapshot);
    free(mining_notify);
}
static bool valid_hex_field(const cJSON *item, size_t exact_length)
{
    if (!cJSON_IsString(item) || !item->valuestring) return false;
    const char *p = item->valuestring; size_t length = strlen(p);
    if ((length & 1) || (exact_length != SIZE_MAX && length != exact_length)) return false;
    for (size_t i = 0; i < length; i++) {
        char c = p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}
static bool parse_mining_notify(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params"); int count = cJSON_GetArraySize(params);
    if (!cJSON_IsArray(params) || count < 9) return false;
    cJSON *fields[8]; for (int i = 0; i < 8; i++) fields[i] = cJSON_GetArrayItem(params, i);
    cJSON *clean = cJSON_GetArrayItem(params, count - 1);
    if (!cJSON_IsString(fields[0]) || !fields[0]->valuestring ||
        !valid_hex_field(fields[1], 64) || !valid_hex_field(fields[2], SIZE_MAX) ||
        !valid_hex_field(fields[3], SIZE_MAX) || !cJSON_IsArray(fields[4]) ||
        !valid_hex_field(fields[5], 8) || !valid_hex_field(fields[6], 8) ||
        !valid_hex_field(fields[7], 8) || !cJSON_IsBool(clean)) return false;
    int branches = cJSON_GetArraySize(fields[4]); if (branches > MAX_MERKLE_BRANCHES) return false;
    for (int i = 0; i < branches; i++) if (!valid_hex_field(cJSON_GetArrayItem(fields[4], i), HASH_SIZE * 2)) return false;
    mining_notify *work = calloc(1, sizeof(*work)); if (!work) return false;
    work->job_id = strdup(fields[0]->valuestring); work->prev_block_hash = strdup(fields[1]->valuestring);
    work->coinbase_1 = strdup(fields[2]->valuestring); work->coinbase_2 = strdup(fields[3]->valuestring);
    if (!work->job_id || !work->prev_block_hash || !work->coinbase_1 || !work->coinbase_2) goto fail;
    work->n_merkle_branches = branches;
    if (branches) { work->merkle_branches = malloc(HASH_SIZE * branches); if (!work->merkle_branches) goto fail; }
    for (int i = 0; i < branches; i++) hex2bin(cJSON_GetArrayItem(fields[4], i)->valuestring, work->merkle_branches + HASH_SIZE * i, HASH_SIZE);
    work->version = strtoul(fields[5]->valuestring, NULL, 16); work->target = strtoul(fields[6]->valuestring, NULL, 16);
    work->ntime = strtoul(fields[7]->valuestring, NULL, 16); work->clean_jobs = cJSON_IsTrue(clean);
    message->mining_notification = work; return true;
fail:
    STRATUM_V1_free_mining_notify(work); return false;
}
static bool parse_extranonce_fields(cJSON *nonce, cJSON *size, StratumApiV1Message *message)
{
    if (!valid_hex_field(nonce, SIZE_MAX) || !cJSON_IsNumber(size) || !isfinite(size->valuedouble) ||
        size->valuedouble < 0 || size->valuedouble > MAX_EXTRANONCE_2_LEN || size->valuedouble != (double)size->valueint) return false;
    char *copy = strdup(nonce->valuestring); if (!copy) return false;
    free(message->extranonce_str); message->extranonce_str = copy; message->extranonce_2_len = size->valueint; return true;
}
static bool parse_set_difficulty(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) == 0) {
        ESP_LOGE(TAG, "Invalid params for set_difficulty");
        return false;
    }
    cJSON *difficulty = cJSON_GetArrayItem(params, 0);
    if (!cJSON_IsNumber(difficulty) || !isfinite(difficulty->valuedouble) || difficulty->valuedouble <= 0) {
        ESP_LOGE(TAG, "Invalid difficulty value in set_difficulty");
        return false;
    }
    message->new_difficulty = difficulty->valuedouble;
    ESP_LOGI(TAG, "Set pool difficulty: %.2f", message->new_difficulty);
    return true;
}
static bool parse_set_extranonce(cJSON *json, StratumApiV1Message *message)
{
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!params || !cJSON_IsArray(params) || cJSON_GetArraySize(params) < 2) {
        ESP_LOGE(TAG, "Invalid params for set_extranonce");
        return false;
    }
    cJSON *extranonce1 = cJSON_GetArrayItem(params, 0);
    cJSON *extranonce2_size = cJSON_GetArrayItem(params, 1);
    if (!parse_extranonce_fields(extranonce1, extranonce2_size, message)) return false;
    return true;
}
static bool parse_subscribe_result(cJSON *json, StratumApiV1Message *message)
{
    cJSON *result = cJSON_GetObjectItem(json, "result");
    cJSON *extranonce = cJSON_GetArrayItem(result, 1);
    cJSON *extranonce2_len = cJSON_GetArrayItem(result, 2);
    if (!cJSON_IsArray(result) || !parse_extranonce_fields(extranonce, extranonce2_len, message)) return false;
    message->response_success = true;
    ESP_LOGI(TAG, "Subscribe result: extranonce=%s, extranonce2_len=%d",
             message->extranonce_str, message->extranonce_2_len);
    return true;
}
#undef malloc
#undef calloc
#undef strdup
#undef free
static const char *valid="{\"params\":[\"job\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"00\",\"aa\",[\"1111111111111111111111111111111111111111111111111111111111111111\"],\"20000000\",\"170fffff\",\"12345678\",true]}";
static void cleanup(StratumApiV1Message*m){if(m->mining_notification)STRATUM_V1_free_mining_notify(m->mining_notification);ffree(m->extranonce_str);memset(m,0,sizeof(*m));assert(!live);}
int main(void){StratumApiV1Message m={0};cJSON*j=cJSON_Parse(valid);assert(j);
 for(fail_at=1;fail_at<=6;fail_at++){calls=0;assert(!parse_mining_notify(j,&m));assert(!m.mining_notification&&!live);}fail_at=0;
 assert(parse_mining_notify(j,&m));assert(m.mining_notification->clean_jobs&&m.mining_notification->target==0x170fffff);cleanup(&m);cJSON_Delete(j);
 const char*bad[]={"null","3","false","{}","[]","\"x\"","\"0\"","\"zz\""};unsigned rejected=0;
 for(int i=0;i<9;i++)for(int k=0;k<8;k++){j=cJSON_Parse(valid);cJSON*p=cJSON_GetObjectItem(j,"params");cJSON_ReplaceItemInArray(p,i,cJSON_Parse(bad[k]));bool ok=parse_mining_notify(j,&m);if(ok){assert((i==0&&k>=5)||(i==4&&k==4)||(i==8&&k==2));cleanup(&m);}else{assert(!m.mining_notification&&!live);rejected++;}cJSON_Delete(j);}
 j=cJSON_Parse(valid);cJSON*branches=cJSON_GetArrayItem(cJSON_GetObjectItem(j,"params"),4);cJSON_ReplaceItemInArray(branches,0,cJSON_CreateString("aa"));assert(!parse_mining_notify(j,&m));cJSON_Delete(j);
 const char*sizes[]={"-1","1.5","33","1e999","null","\"4\"","0","1","32"};
 for(int i=0;i<9;i++)for(int sub=0;sub<2;sub++){char text[200];snprintf(text,sizeof(text),sub?"{\"result\":[[],\"abcd\",%s]}":"{\"params\":[\"abcd\",%s]}",sizes[i]);j=cJSON_Parse(text);bool ok=sub?parse_subscribe_result(j,&m):parse_set_extranonce(j,&m);assert(ok==(i>=6));cleanup(&m);cJSON_Delete(j);}
 j=cJSON_Parse("{\"params\":[\"abcd\",4]}");fail_at=1;calls=0;assert(!parse_set_extranonce(j,&m));fail_at=0;assert(!live);cJSON_Delete(j);
 const char*diffs[]={"0","-1","1e999","null","\"1\"","0.5","1638"};for(int i=0;i<7;i++){char text[80];snprintf(text,sizeof(text),"{\"params\":[%s]}",diffs[i]);j=cJSON_Parse(text);assert(parse_set_difficulty(j,&m)==(i>=5));cJSON_Delete(j);}
 for(int i=0;i<10000;i++){j=cJSON_Parse(valid);assert(parse_mining_notify(j,&m));cleanup(&m);cJSON_Delete(j);}printf("PASS parser: %u invalid mutations, allocation failures, widths/difficulty, 10000 ownership cycles\n",rejected);}
