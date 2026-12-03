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
