#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/sha.h>
#include "mining.h"
int crypto_call,crypto_fail,crypto_live;
static void reference(const unsigned char*p,size_t n,unsigned char out[32]){unsigned char first[32];SHA256(p,n,first);SHA256(first,32,out);}
static void hex(const unsigned char*p,size_t n,char*s){const char*h="0123456789abcdef";for(size_t i=0;i<n;i++){s[2*i]=h[p[i]>>4];s[2*i+1]=h[p[i]&15];}s[2*n]=0;}
int main(void){unsigned char data[32768],expected[32],actual[32],sentinel[32];char a[65537],b[65537],c[65537],d[65537];memset(sentinel,0xa5,32);for(size_t i=0;i<sizeof(data);i++)data[i]=(i*37+11)&255;
 for(size_t n=0;n<4096;n++){size_t x=n/7,y=n/3,z=n/5,w=n-x-y-z;reference(data,n,expected);hex(data,x,a);hex(data+x,y,b);hex(data+x+y,z,c);hex(data+x+y+z,w,d);assert(calculate_coinbase_tx_hash(a,d,b,c,actual));assert(!memcmp(actual,expected,32));assert(calculate_coinbase_tx_hash_bin(data,x,data+x,y,data+x+y,z,data+x+y+z,w,actual));assert(!memcmp(actual,expected,32)&&!crypto_live);}
 reference(data,sizeof(data),expected);hex(data,sizeof(data),a);assert(calculate_coinbase_tx_hash(a,"","","",actual));assert(!memcmp(actual,expected,32));
 assert(calculate_coinbase_tx_hash("AAff","","","",actual));reference((unsigned char[]){0xaa,0xff},2,expected);assert(!memcmp(actual,expected,32));
 const char*bad[]={"0","gg","abx0","001",NULL};for(unsigned i=0;i<5;i++){memcpy(actual,sentinel,32);assert(!calculate_coinbase_tx_hash(bad[i],"","","",actual));assert(!memcmp(actual,sentinel,32)&&!crypto_live);}
 memcpy(actual,sentinel,32);assert(!calculate_coinbase_tx_hash_bin(NULL,1,NULL,0,NULL,0,NULL,0,actual));assert(!memcmp(actual,sentinel,32));assert(!calculate_coinbase_tx_hash_bin(data,SIZE_MAX,data,1,NULL,0,NULL,0,actual));
 for(int mode=0;mode<2;mode++){for(int fail=1;fail<=7;fail++){crypto_call=0;crypto_fail=fail;memcpy(actual,sentinel,32);bool ok=mode?calculate_coinbase_tx_hash_bin(data,1,data,1,data,1,data,1,actual):calculate_coinbase_tx_hash("ab","cd","ef","01",actual);assert(!ok&&!memcmp(actual,sentinel,32)&&!crypto_live);}}
 crypto_fail=0;
 for(unsigned n=0;n<=32;n++){char en[65];extranonce_2_generate(UINT64_C(0x0807060504030201),n,en);assert(strlen(en)==n*2);for(unsigned i=0;i<n;i++){char pair[3];unsigned char v=i<8?i+1:0;hex(&v,1,pair);assert(!memcmp(en+2*i,pair,2));}}
 puts("PASS coinbase: 4096 vectors per path, 32 KiB, invalid inputs, 7 crypto failure positions per path, extranonce widths 0..32");}
