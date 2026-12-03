#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <openssl/sha.h>
#include "mining.h"
#include "stratum_api.h"
#include "utils.h"
int crypto_call,crypto_fail,crypto_live;
static int midstate_calls;
void __real_midstate_sha256_bin(const uint8_t*,size_t,uint8_t*);
void __wrap_midstate_sha256_bin(const uint8_t*p,size_t n,uint8_t*d){midstate_calls++;__real_midstate_sha256_bin(p,n,d);}
void legacy_construct_bm_job(mining_notify*,const uint8_t*,uint32_t,double,bm_job*);
static void reference(const uint8_t*p,size_t n,uint8_t*d){uint8_t h[32];SHA256(p,n,h);SHA256(h,32,d);}
static void packet_fields(const bm_job*j,uint8_t*d){memcpy(d,&j->version,4);memcpy(d+4,j->prev_block_hash,32);memcpy(d+36,j->merkle_root,32);memcpy(d+68,&j->ntime,4);memcpy(d+72,&j->target,4);memcpy(d+76,&j->starting_nonce,4);}
int main(void){uint8_t data[2048],digest[32],expected[32];for(int i=0;i<2048;i++)data[i]=(i*37+11)&255;
 for(int n=0;n<2048;n++){reference(data,n,expected);assert(double_sha256_bin_checked(data,n,digest));assert(!memcmp(expected,digest,32));}
 for(int fail=1;fail<=2;fail++){crypto_call=0;crypto_fail=fail;memset(digest,0xa5,32);assert(!double_sha256_bin_checked(data,80,digest));for(int i=0;i<32;i++)assert(digest[i]==0xa5);}crypto_fail=0;
 uint8_t branches[32][32],root[32],pair[64];memcpy(branches,data,sizeof(branches));memcpy(expected,data,32);for(int n=0;n<=32;n++){assert(calculate_merkle_root_hash(data,branches,n,root));assert(!memcmp(root,expected,32));if(n<32){memcpy(pair,expected,32);memcpy(pair+32,branches[n],32);reference(pair,64,expected);}}
 for(int fail=1;fail<=64;fail++){crypto_call=0;crypto_fail=fail;memset(root,0xa5,32);assert(!calculate_merkle_root_hash(data,branches,32,root));for(int i=0;i<32;i++)assert(root[i]==0xa5);}crypto_fail=0;
 assert(!calculate_merkle_root_hash(data,branches,-1,root));assert(!calculate_merkle_root_hash(data,NULL,1,root));assert(!calculate_merkle_root_hash(data,branches,33,root));
 for(int off=0;off<8;off++){uint8_t scratch[48],other[48];memcpy(scratch+off,data,32);reverse_32bit_words(scratch+off,other+off);for(int i=0;i<8;i++)assert(!memcmp(other+off+4*i,data+4*(7-i),4));reverse_32bit_words(scratch+off,scratch+off);assert(!memcmp(scratch+off,other+off,32));reverse_endianness_per_word(scratch+off);reverse_endianness_per_word(scratch+off);assert(!memcmp(scratch+off,other+off,32));double independent=0;for(int i=31;i>=0;i--)independent=independent*256+scratch[off+i];assert(fabs(le256todouble(scratch+off)/independent-1)<1e-15);}
 mining_notify n={.prev_block_hash="000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",.target=0x1d00ffff};bm_job old,fast,full;uint8_t p1[80],p2[80];
 for(int i=0;i<10000;i++){n.version=0x20000000+i;n.ntime=i;uint32_t mask=i&1?0x1fffe000:0;legacy_construct_bm_job(&n,data,mask,256,&old);midstate_calls=0;construct_bm_job_header(&n,data,mask,256,&fast);assert(!midstate_calls);packet_fields(&old,p1);packet_fields(&fast,p2);assert(!memcmp(p1,p2,80));construct_bm_job(&n,data,mask,256,&full);assert(midstate_calls==(mask?4:1));assert(!memcmp(old.midstate,full.midstate,32));if(mask){assert(!memcmp(old.midstate1,full.midstate1,32));assert(!memcmp(old.midstate2,full.midstate2,32));assert(!memcmp(old.midstate3,full.midstate3,32));}}
 for(int fail=1;fail<=2;fail++){crypto_call=0;crypto_fail=fail;assert(test_nonce_value(&fast,1,0x20000000)==0);}crypto_fail=0;
 puts("PASS 2048 independent hash vectors, 0..32 merkle levels, 64 crypto failure positions, unaligned/in-place byte ordering, 10000 legacy packet/midstate comparisons; BM1370 fast header uses zero vs four software SHA compression calls");}
