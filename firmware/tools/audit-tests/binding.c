#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "stratum_api.h"
static int alloc_fail;
static char *copy_string(const char*s){if(alloc_fail)return NULL;size_t n=strlen(s)+1;char*p=malloc(n);memcpy(p,s,n);return p;}
#define strdup copy_string
bool STRATUM_V1_bind_notification(mining_notify *notify, const char *extranonce,
                                  int width, double difficulty, uint32_t version_mask)
{
    if (!notify || !extranonce || width < 0 || width > MAX_EXTRANONCE_2_LEN ||
        !isfinite(difficulty) || difficulty <= 0) return false;
    char *snapshot = strdup(extranonce);
    if (!snapshot) return false;
    free(notify->extranonce_snapshot);
    notify->extranonce_snapshot = snapshot;
    notify->extranonce_2_len = width;
    notify->pool_difficulty = difficulty;
    notify->work_version_mask = version_mask;
    return true;
}int main(void){mining_notify n={0};char*x=strdup("abcd");assert(STRATUM_V1_bind_notification(&n,x,4,256,0x1fffe000));memset(x,0,4);free(x);assert(!strcmp(n.extranonce_snapshot,"abcd")&&n.pool_difficulty==256&&n.work_version_mask==0x1fffe000);alloc_fail=1;assert(!STRATUM_V1_bind_notification(&n,"ee",8,512,0));assert(!strcmp(n.extranonce_snapshot,"abcd")&&n.extranonce_2_len==4);alloc_fail=0;assert(!STRATUM_V1_bind_notification(&n,NULL,4,1,0));assert(!STRATUM_V1_bind_notification(&n,"",-1,1,0));assert(!STRATUM_V1_bind_notification(&n,"",33,1,0));assert(!STRATUM_V1_bind_notification(&n,"",4,NAN,0));assert(!STRATUM_V1_bind_notification(&n,"",4,0,0));for(int i=0;i<100000;i++)assert(STRATUM_V1_bind_notification(&n,"01",i%33,i+1,i));free(n.extranonce_snapshot);puts("PASS immutable extranonce/difficulty/mask ownership, transactional allocation failure, invalid widths/difficulties, 100000 replacement cycles");}
