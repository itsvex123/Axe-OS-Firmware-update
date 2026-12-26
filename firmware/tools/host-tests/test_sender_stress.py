# Ported from qa/gamma-sender-stress commit 6dac2194eb454e9b602eb074f7737ca7ee215ecc.
# Extracts the production sender loop; transport, RTOS timing and queue behavior are simulated.
from pathlib import Path
import os,subprocess,tempfile
prefix="#include <stdio.h>\n#include <stdint.h>\n#include <stdbool.h>\n#include <stdlib.h>\n#include <assert.h>\n#include <stdatomic.h>\n#include <setjmp.h>\n#define STRATUM_WRITE_DEFERRED -2\n#define pdTRUE 1\n#define pdMS_TO_TICKS(x) (x)\n#define portMAX_DELAY UINT32_MAX\ntypedef int pending_share;\ntypedef int GlobalState;\ntypedef struct {int session;} v1_control;\ntypedef void* esp_transport_handle_t;\n#define stratum_v1_transport_guard_acquire_session(x,y) NULL\n#define stratum_v1_transport_guard_interrupt(x) ((void)0)\n#define stratum_v1_transport_guard_release(x) ((void)0)\n#define stratum_v1_transport_guard_interrupt_work(x,y) abort()\n#define note_result(x) ((void)0)\nstatic unsigned timeout_total; static _Atomic unsigned candidate_in_flight;\nstatic int candidate_queue=1,control_queue=2,queue=3,held,*held_ordinary=&held;\nstatic int candidate_failures;\nstatic int ms,ready,arrival,normal_sent,candidate_sent,got;\nstatic jmp_buf quit;\nstatic int64_t esp_timer_get_time(void){return 1000LL*ms;}\nstatic bool share_sender_candidate_busy(void){return ms>=arrival && candidate_sent<0;}\nstatic int xQueueReceive(int q,void *out,int wait){\n if(q==1 && share_sender_candidate_busy()){*(int*)out=1;return 1;}\n if(q==3&&!got++){*(int*)out=2;return 1;}return 0;\n}\nstatic int uxQueueMessagesWaiting(int q){return 0;}\nstatic void ulTaskNotifyTake(int clear,unsigned wait){\n if(wait==portMAX_DELAY)longjmp(quit,1);\n if(candidate_sent<0&&ms<arrival && ms+(int)wait>arrival)ms=arrival;else ms+=wait;\n}\nstatic void vTaskDelay(int n){ms+=n;}\nstatic int send_pending(int *s,int *p,bool priority){\n if(priority){assert(*p==1 && candidate_sent<0);candidate_sent=ms;return 0;}\n assert(*p==2 && normal_sent<0);\n if(ms<ready)return -2;normal_sent=ms;return 0;\n}\nstatic int send_control(int*s,v1_control*c){abort();}\n"
main="""
static void run_case(void){
 got=ms=0; normal_sent=candidate_sent=-1;
 if(!setjmp(quit))sender_task(NULL);
 assert(candidate_sent==arrival && normal_sent==ready && !candidate_in_flight);
}
int main(void){
 for(ready=0;ready<=400;ready++)
   for(arrival=0;arrival<=ready;arrival++)run_case();
 ready=4999; arrival=4998; run_case();
 puts("PASS 80602 readiness/candidate schedules");
}
"""
source=(Path(__file__).resolve().parents[2] / "main/tasks/share_sender.c").read_text()
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/"sender.c"
 p.write_text(prefix+source[source.index("static void sender_task("):source.index("bool share_sender_start(")]+main)
 for opt in ([os.environ["HOST_TEST_OPT"]] if os.environ.get("HOST_TEST_OPT") else ["-O0","-O2"]):
  subprocess.run(["gcc",opt,"-std=gnu11","-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",str(p),"-o",d+"/run"],check=True)
  subprocess.run([d+"/run"],check=True,timeout=90,env={**os.environ,"ASAN_OPTIONS":os.environ.get("ASAN_OPTIONS","detect_leaks=0")})
