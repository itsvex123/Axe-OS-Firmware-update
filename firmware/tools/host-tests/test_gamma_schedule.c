#include "gamma_schedule.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    // 625 actual MHz: 670820 HCN, ~53.65 ms; 95% safe cadence.
    assert(gamma601_hcn(625.0f)==670820);
    assert(gamma601_job_timeout_ms(625, 0, 500)==50);
    assert(gamma601_job_timeout_ms(625, 0x0001e000, 500)==50);
    assert(gamma601_job_timeout_ms(625, 0x0003e000, 500)==101);
    assert(gamma601_job_timeout_ms(625, 0x1fffe000, 500)==500);
    assert(gamma601_job_timeout_ms(625, 0x80000000, 500)==50);
    assert(gamma601_job_timeout_ms(666.6667f, 0, 500)<50);
    assert(gamma601_job_timeout_ms(NAN, 0, 500)==500);
    assert(gamma601_job_timeout_ms(0, 0, 500)==500);
    assert(gamma601_job_timeout_ms(625, 0, 20)==20);
    puts("PASS: Gamma HCN, actual PLL, mask-dependent cadence, bounded fallback");
}
