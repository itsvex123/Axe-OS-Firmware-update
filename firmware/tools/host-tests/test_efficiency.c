#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "efficiency_window.h"

int main(void)
{
    efficiency_window w = {0};
    double ghs, jth;
    for (uint64_t t = 0; t <= 120000; t += 1000)
        efficiency_sample(&w, t, true, 1200, 1, 18, 625, 1150);
    assert(efficiency_result(&w, 120000, &ghs, &jth));
    assert(fabs(ghs - 1188) < .0001);
    assert(fabs(jth - 18000.0/1188) < .0001);
    // Invalid or missing measurements must not bridge unobserved intervals.
    w=(efficiency_window){0};
    for (uint64_t t=0;t<=120000;t+=1000)
        efficiency_sample(&w,t,t<20000 || t>40000,1200,1,18,625,1150);
    assert(!efficiency_result(&w,120000,&ghs,&jth));
    // Profiles cannot be mixed, even if every sample was valid.
    w=(efficiency_window){0};
    for (uint64_t t=0;t<=120000;t+=1000)
        efficiency_sample(&w,t,true,1200,1,18,t<90000?625:650,1150);
    assert(!efficiency_result(&w,120000,&ghs,&jth));
    efficiency_sample(&w,121000,true,1200,NAN,18,650,1150);
    assert(!w.has_previous);
    efficiency_sample(&w,122000,true,1200,1,0,650,1150);
    assert(!w.has_previous);
    // Unequal sample intervals weight both energy and valid work.
    w=(efficiency_window){0};
    efficiency_sample(&w,0,true,1000,0,10,625,1150);
    efficiency_sample(&w,1000,true,1000,0,10,625,1150);
    efficiency_sample(&w,3000,true,2000,0,30,625,1150);
    assert(efficiency_result(&w,3000,&ghs,&jth));
    assert(fabs(ghs-5000.0/3.0)<.001 && fabs(jth-14)<.001);
    puts("Efficiency coverage, profile isolation, invalid data and time weighting: PASS");
}
