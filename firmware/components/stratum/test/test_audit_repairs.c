#include "unity.h"
#include "mining.h"
#include "stratum_api.h"
#include "stratum_format.h"
#include "cJSON.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
TEST_CASE("Streaming 32 KiB coinbase matches independent reference", "[audit]")
{
 char *hex=malloc(65537); TEST_ASSERT_NOT_NULL(hex); const char digits[]="0123456789abcdef";
 for(size_t i=0;i<32768;i++){uint8_t b=(i*37+11)&255;hex[2*i]=digits[b>>4];hex[2*i+1]=digits[b&15];}hex[65536]=0;
 uint8_t actual[32];const uint8_t expected[32]={0x87,0xea,0xe1,0x90,0xd5,0x5c,0x72,0xd2,0x73,0x48,0xcb,0xab,0xe3,0xb4,0x31,0x12,0xd6,0xbd,0xeb,0x87,0x18,0x73,0x80,0xa2,0xca,0xb9,0xeb,0xee,0x68,0x6d,0xc9,0xf8};
 bool ok=calculate_coinbase_tx_hash(hex,"","","",actual);free(hex);TEST_ASSERT_TRUE(ok);TEST_ASSERT_EQUAL_HEX8_ARRAY(expected,actual,32);
 memset(actual,0xa5,32);TEST_ASSERT_FALSE(calculate_coinbase_tx_hash("0","","","",actual));TEST_ASSERT_FALSE(calculate_coinbase_tx_hash("gg","","","",actual));TEST_ASSERT_FALSE(calculate_coinbase_tx_hash(NULL,"","","",actual));
 for(int i=0;i<32;i++)TEST_ASSERT_EQUAL_HEX8(0xa5,actual[i]);
}
TEST_CASE("Binary coinbase with empty segments and invalid sizes", "[audit]")
{
 uint8_t a[]={0xab,0xcd},b[]={0xef},actual[32],expected[32];
 TEST_ASSERT_TRUE(calculate_coinbase_tx_hash("abcd","ef","","",expected));
 TEST_ASSERT_TRUE(calculate_coinbase_tx_hash_bin(a,2,NULL,0,NULL,0,b,1,actual));TEST_ASSERT_EQUAL_HEX8_ARRAY(expected,actual,32);
 TEST_ASSERT_FALSE(calculate_coinbase_tx_hash_bin(NULL,1,NULL,0,NULL,0,b,1,actual));TEST_ASSERT_FALSE(calculate_coinbase_tx_hash_bin(a,SIZE_MAX,b,1,NULL,0,NULL,0,actual));
}
TEST_CASE("Extranonce widths zero through 32", "[audit]")
{
 for(unsigned n=0;n<=32;n++){char text[65];extranonce_2_generate(0x0201,n,text);TEST_ASSERT_EQUAL_UINT(n*2,strlen(text));if(n)TEST_ASSERT_EQUAL_MEMORY("01",text,2);if(n>1)TEST_ASSERT_EQUAL_MEMORY("02",text+2,2);for(unsigned i=4;i<n*2;i++)TEST_ASSERT_EQUAL_CHAR('0',text[i]);}
}
TEST_CASE("Reject invalid extranonce width and difficulty", "[audit]")
{
 const char *sizes[]={"-1","1.5","33","1e999","null","\"4\""};
 for(int i=0;i<6;i++){char text[180];StratumApiV1Message m={0};snprintf(text,sizeof(text),"{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"abcd\",%s]}",sizes[i]);TEST_ASSERT_FALSE(STRATUM_V1_parse(&m,text));STRATUM_V1_reset_message(&m);}
 StratumApiV1Message m={0};TEST_ASSERT_FALSE(STRATUM_V1_parse(&m,"{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[-1]}"));STRATUM_V1_reset_message(&m);
}
TEST_CASE("JSON formatting round trip with escaping and every short capacity", "[audit]")
{
 char out[1024];const char *params[]={"user\"\\\n","job\t\r", "0123"};
 TEST_ASSERT_TRUE(stratum_format_request(out,sizeof(out),7,"mining.submit",params,3));
 cJSON *j=cJSON_Parse(out);TEST_ASSERT_NOT_NULL(j);TEST_ASSERT_EQUAL_STRING(params[0],cJSON_GetArrayItem(cJSON_GetObjectItem(j,"params"),0)->valuestring);cJSON_Delete(j);
 size_t length=strlen(out);for(size_t cap=1;cap<=length;cap++){memset(out,0xa5,sizeof(out));TEST_ASSERT_FALSE(stratum_format_request(out,cap,7,"mining.submit",params,3));TEST_ASSERT_EQUAL_CHAR(0,out[0]);TEST_ASSERT_EQUAL_HEX8(0xa5,(uint8_t)out[cap]);}
 TEST_ASSERT_TRUE(stratum_format_request(out,length+1,7,"mining.submit",params,3));
}
