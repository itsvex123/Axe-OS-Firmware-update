#include "bm1370_rx.h"
#include "crc.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint8_t wire[128]; static int used,pos,chunk,calls; static int64_t clock_us;
int64_t esp_timer_get_time(void) {return clock_us;}
int16_t SERIAL_rx(uint8_t *out,uint16_t n,uint16_t timeout) {
    assert(timeout>0 && n<=BM1370_RX_SIZE); ++calls; clock_us+=200;
    int avail=used-pos;
    if(chunk && calls==1 && n>chunk)n=chunk;
    if(n>avail)n=avail;
    memcpy(out,wire+pos,n);pos+=n;return n;
}
static void make(uint8_t *b,unsigned id) {
    for(int i=0;i<11;i++)b[i]=i+id;
    b[0]=0xaa;b[1]=0x55;
    for(int v=0;v<32;v++){b[10]=v|0x80;if(!crc5(b+2,9))return;}assert(0);
}
int main(void) {
    uint8_t a[11],b[11],out[11];make(a,0x10);make(b,0x30);uint64_t stamp=0;
    for(int mode=0;mode<3;mode++)for(int n=0;n<=11;n++) {
        used=pos=calls=chunk=0;clock_us=1;
        if(mode==0){memset(wire,0x77,n);used=n;}
        if(mode==1){chunk=n;}
        if(mode==2){memcpy(wire,a,11);wire[10]^=1;used=11;memset(wire+used,0x44,n);used+=n;}
        memcpy(wire+used,a,11);memcpy(wire+used+11,b,11);used+=22;
        int got=0;
        for(int k=0;k<6 && pos<used;k++)if(bm1370_read_result(out,&stamp)){
            assert(!memcmp(out,got?b:a,11));got++;
            if(!mode&&!n)assert(calls==got);
        }
        assert(got==2 && stamp>0);
    }
    puts("PASS BM1370 UART: both valid frames survive CRC errors, all byte offsets and split first reads; aligned frames use one read each");
}
