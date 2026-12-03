#ifndef AUDIT_PSA_H
#define AUDIT_PSA_H
#include <stddef.h>
#include <stdint.h>
#include <openssl/evp.h>
typedef int psa_status_t;typedef struct{EVP_MD_CTX*ctx;}psa_hash_operation_t;
#define PSA_HASH_OPERATION_INIT {0}
#define PSA_ALG_SHA_256 1
#define PSA_SUCCESS 0
extern int crypto_call,crypto_fail,crypto_live;
static inline int inject(void){return ++crypto_call==crypto_fail;}
static inline int psa_hash_setup(psa_hash_operation_t*o,int a){(void)a;if(inject())return -1;o->ctx=EVP_MD_CTX_new();if(!o->ctx)return -1;crypto_live++;return EVP_DigestInit_ex(o->ctx,EVP_sha256(),NULL)==1?0:-1;}
static inline int psa_hash_update(psa_hash_operation_t*o,const uint8_t*p,size_t n){if(inject())return -1;return EVP_DigestUpdate(o->ctx,p,n)==1?0:-1;}
static inline int psa_hash_finish(psa_hash_operation_t*o,uint8_t*p,size_t cap,size_t*len){if(inject()||cap<32)return -1;unsigned n=0;int r=EVP_DigestFinal_ex(o->ctx,p,&n);*len=n;return r==1?0:-1;}
static inline int psa_hash_compute(int a,const uint8_t*p,size_t n,uint8_t*out,size_t cap,size_t*len){(void)a;if(inject()||cap<32)return -1;unsigned got=0;int r=EVP_Digest(p,n,out,&got,EVP_sha256(),NULL);*len=got;return r==1?0:-1;}
static inline int psa_hash_abort(psa_hash_operation_t*o){if(o->ctx){EVP_MD_CTX_free(o->ctx);o->ctx=NULL;crypto_live--;}return 0;}
#endif
