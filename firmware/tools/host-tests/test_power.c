#include "global_state.h"
#include "pll.h"
#include "frequency_limits.h"
#include "frequency_transition_bmXX.h"
#include <assert.h>
#include <float.h>
#include <stdio.h>
static unsigned calls, fail_at;
static float program(float f) { calls++; return calls==fail_at ? 0 : f; }
int main(void) {
    for(unsigned q=201;q<=8000;q++) { float n=-1,c=q/4.0f; assert(asic_recovery_frequency(c,100,&n)); assert(n<c && n>=50); }
    const float invalid[]={0,-1,25,50,NAN,INFINITY};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) { float n=42; assert(!asic_recovery_frequency(invalid[i],100,&n)); assert(n==42); }
    for(unsigned v=1000;v<=2000;v++) { uint16_t n=0; assert(asic_recovery_voltage(v,1000,&n)); assert(n>=1000 && n<=v); }
    uint16_t n=77; assert(!asic_recovery_voltage(900,1000,&n)); assert(n==77);
    assert(!asic_recovery_voltage(1000,NAN,&n)); assert(!asic_recovery_voltage(1000,1000.1f,&n));
    const float bad[]={0,-1,1,25,47,FLT_MAX,NAN,INFINITY};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++) { uint8_t f=1,r=2,p=3,z=4;float actual=525;
        assert(!pll_get_parameters(bad[i],160,239,&f,&r,&p,&z,&actual));assert(f==1&&r==2&&p==3&&z==4&&actual==525); }
    for(unsigned f=50;f<=1200;f++) {uint8_t fb,r,p,z;float a;assert(pll_get_parameters(f,160,239,&fb,&r,&p,&z,&a));assert(fabsf(a-f)<=2);assert(r&&z&&p>z);}
    GlobalState g={0};g.POWER_MANAGEMENT_MODULE.actual_frequency=100;g.POWER_MANAGEMENT_MODULE.frequency_value=125;
    calls=0;fail_at=2;assert(!do_frequency_transition(&g,program));assert(calls==2&&g.POWER_MANAGEMENT_MODULE.actual_frequency==106.25f);
    g.POWER_MANAGEMENT_MODULE.frequency_value=107;calls=0;fail_at=1;assert(!do_frequency_transition(&g,program));assert(calls==1&&g.POWER_MANAGEMENT_MODULE.actual_frequency==106.25f);
    g.POWER_MANAGEMENT_MODULE.frequency_value=NAN;calls=0;assert(!do_frequency_transition(&g,program));assert(calls==0);
    g.POWER_MANAGEMENT_MODULE.frequency_value=125;calls=0;fail_at=0;assert(do_frequency_transition(&g,program));assert(g.POWER_MANAGEMENT_MODULE.actual_frequency==125);
    puts("PASS: thermal frequency/voltage sweeps, PLL invalid/valid inputs, failed and successful ramps");
}
