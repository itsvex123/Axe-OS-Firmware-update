"""Run in a full git checkout with gcc. Not a radio or pool benchmark."""
from pathlib import Path
import os, subprocess, tempfile,re
root=Path(__file__).resolve().parents[1]
old="9de5be56ebfe269f8aa92e7e57055e83218dc0f4"
new="3428fc03a15312250529f5b1ce4215b59f53812b"
def source(commit,path):
    return subprocess.check_output(['git','show',commit+':firmware/'+path],cwd=root,text=True)
prefix="#include <stdio.h>\n#include <stdint.h>\n#include <stdbool.h>\n#include <stdlib.h>\n#include <assert.h>\n#include <stdatomic.h>\n#include <setjmp.h>\n#define STRATUM_WRITE_DEFERRED -2\n#define pdTRUE 1\n#define pdMS_TO_TICKS(x) (x)\n#define portMAX_DELAY UINT32_MAX\ntypedef int pending_share;\ntypedef int GlobalState;\ntypedef struct {int session;} v1_control;\ntypedef void* esp_transport_handle_t;\n#define stratum_v1_transport_guard_acquire_session(x,y) NULL\n#define stratum_v1_transport_guard_interrupt(x) ((void)0)\n#define stratum_v1_transport_guard_release(x) ((void)0)\n#define stratum_v1_transport_guard_interrupt_work(x,y) abort()\n#define note_result(x) ((void)0)\nstatic unsigned timeout_total,candidate_in_flight;\nstatic int candidate_queue=1,control_queue=2,queue=3,held,*held_ordinary=&held;\nstatic int candidate_failures;\nstatic int ms,ready,arrival,normal_sent,candidate_sent,got;\nstatic jmp_buf quit;\nstatic int64_t esp_timer_get_time(void){return 1000LL*ms;}\nstatic bool share_sender_candidate_busy(void){return ms>=arrival && candidate_sent<0;}\nstatic int xQueueReceive(int q,void *out,int wait){\n if(q==1 && share_sender_candidate_busy()){*(int*)out=1;return 1;}\n if(q==3&&!got++){*(int*)out=2;return 1;}return 0;\n}\nstatic int uxQueueMessagesWaiting(int q){return 0;}\nstatic void ulTaskNotifyTake(int clear,unsigned wait){\n if(wait==portMAX_DELAY)longjmp(quit,1);\n if(candidate_sent<0&&ms<arrival && ms+(int)wait>arrival)ms=arrival;else ms+=wait;\n}\nstatic void vTaskDelay(int n){ms+=n;}\nstatic int send_pending(int *s,int *p,bool priority){\n if(priority){assert(*p==1 && candidate_sent<0);candidate_sent=ms;return 0;}\n assert(*p==2 && normal_sent<0);\n if(ms<ready)return -2;normal_sent=ms;return 0;\n}\nstatic int send_control(int*s,v1_control*c){abort();}\n"
main="int main(void){\n for(int i=1;i<=40;i++){\n  ready=i;arrival=100;got=ms=0;normal_sent=candidate_sent=-1;\n  if(!setjmp(quit))sender_task(NULL);\n  printf(\"%d:%d \",ready,normal_sent);\n }\n ready=31;arrival=3;got=ms=0;normal_sent=candidate_sent=-1;\n if(!setjmp(quit))sender_task(NULL);\n assert(candidate_sent==3&&normal_sent>=31);\n printf(\"candidate=%d ordinary=%d\\n\",candidate_sent,normal_sent);\n}"
benchmark="#include \"work_queue.h\"\n#include <time.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <assert.h>\n#include <stdint.h>\n#define N 200000\nvoid *old_queue_dequeue_newest_timeout(work_queue*,int,unsigned*);\nstatic void discard(void *p){(void)p;}\nstatic uint64_t ns(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC_RAW,&t);return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}\nstatic int cmp(const void*a,const void*b){uint64_t x=*(uint64_t*)a,y=*(uint64_t*)b;return(x>y)-(x<y);}\nstatic uint64_t times[2][N];\nint main(void){\n work_queue q;queue_init(&q);q.free_fn=discard;\n int data[QUEUE_SIZE];\n for(int size=1;size<=QUEUE_SIZE;size+=QUEUE_SIZE-1){\n for(int i=-10000;i<N;i++)for(int j=0;j<2;j++){\n int k=(i+j)&1;unsigned skip=0;\n for(int m=0;m<size;m++) queue_enqueue_latest(&q,&data[m]);\n uint64_t a=ns();\n void *p=k?queue_dequeue_newest_timeout(&q,10,&skip):old_queue_dequeue_newest_timeout(&q,10,&skip);\n uint64_t d=ns()-a;\n assert(p==&data[size-1]&&skip==(unsigned)(size-1)&&!q.count);\n if(i>=0)times[k][i]=d;\n }\n for(int k=0;k<2;k++){\n qsort(times[k],N,sizeof(uint64_t),cmp);\n printf(\"n=%d depth=%d audit=%d median=%llu p99=%llu ns\\n\",N,size,k+7,(unsigned long long)times[k][N/2-1],(unsigned long long)times[k][N*99/100-1]);\n }\n }\n return 0;\n}"
with tempfile.TemporaryDirectory() as d:
    tmp=Path(d)
    for commit in (old,new):
        data=source(commit,'main/tasks/share_sender.c')
        p=tmp/'sender.c'
        p.write_text(prefix+data[data.index('static void sender_task('):data.index('bool share_sender_start(')]+main)
        subprocess.run(['gcc','-O2','-fsanitize=address,undefined','-no-pie',str(p),'-o',str(tmp/'retry')],check=True)
        result=subprocess.check_output([str(tmp/'retry')],text=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
        delays=[int(b)-int(a) for a,b in re.findall(r'(\d+):(\d+)',result)]
        assert len(delays)==40 and min(delays)>=0 and max(delays)==(19 if commit==old else 0)
        print(commit,result)
    (tmp/'old.c').write_text(re.sub(r'\b(queue_\w+|work_item_create|work_item_free)\(',r'old_\1(',source(old,'main/work_queue.c')))
    (tmp/'new.c').write_text(source(new,'main/work_queue.c'))
    (tmp/'bench.c').write_text(benchmark)
    if hasattr(os,'sched_getaffinity'): os.sched_setaffinity(0,[min(os.sched_getaffinity(0))])
    subprocess.run(['gcc','-O2','-pthread','-I'+str(root/'firmware/tools/host-tests/stubs'),'-I'+str(root/'firmware/main'),'old.c','new.c','bench.c','-o','ab'],cwd=d,check=True)
    subprocess.run(['./ab'],cwd=d,check=True)
