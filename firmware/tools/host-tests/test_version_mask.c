#include "mining.h"
#include <assert.h>
#include <stdio.h>
static uint32_t reference(uint32_t v,uint32_t m) {
 for(unsigned bit=0;bit<32;bit++) {uint32_t b=1u<<bit;if(!(m&b))continue;v^=b;if(v&b)break;}return v;
}
int main(void) {
 for(unsigned shift=0;shift<=24;shift+=12)for(unsigned m=0;m<256;m++)for(unsigned v=0;v<256;v++) {
  uint32_t mask=(uint32_t)m<<shift,value=((uint32_t)v<<shift)|(0xa55aa55au&~mask);
  assert(increment_bitmask(value,mask)==reference(value,mask));
 }
 assert(increment_bitmask(0x3fffe004,0x1fffe000)==0x20000004);
 assert(increment_bitmask(0x20002004,0x00012000)==0x20010004);
 assert(increment_bitmask(UINT32_MAX,UINT32_MAX)==0);
 puts("PASS: 196608 masked-counter reference cases plus full-word wrap and reported regressions");
}
