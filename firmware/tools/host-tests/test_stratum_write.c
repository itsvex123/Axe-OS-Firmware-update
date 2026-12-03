#include "stratum_write.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char output[1024];
static int used, calls, shuts, mode;
static int64_t tick;
static pthread_mutex_t pause_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pause_cv=PTHREAD_COND_INITIALIZER;
static bool writing, resume;
static int prepare_calls;
static int prepare_ok(void *arg,const char **line) {prepare_calls++;*line=arg;return 0;}
static int prepare_later(void *arg,const char **line) {(void)arg;(void)line;return STRATUM_WRITE_DEFERRED;}
int64_t esp_timer_get_time(void) { return tick; }
int esp_transport_get_socket(esp_transport_handle_t t) { (void)t; return 42; }
int shutdown(int fd, int how) { (void)how; assert(fd==42); shuts++; return 0; }
int esp_transport_write(esp_transport_handle_t t, const char *s, int len, int timeout) {
    (void)t; assert(timeout>0 && timeout<=5000); calls++;
    if (mode==2 && calls==2) return 0;
    if (mode==3) return -1;
    if (mode==6 && calls==1) {
        pthread_mutex_lock(&pause_lock);
        writing=true; pthread_cond_signal(&pause_cv);
        while(!resume) pthread_cond_wait(&pause_cv,&pause_lock);
        pthread_mutex_unlock(&pause_lock);
    }
    if (mode==4 && calls==1) tick+=5000000;
    int n=len;
    if (mode && n>3) n=3;
    assert(used+n<(int)sizeof(output));
    memcpy(output+used,s,n); used+=n;
    if (mode==5) usleep(100);
    return n;
}
static void reset(int m) { memset(output,0,sizeof(output)); used=calls=shuts=0; mode=m; tick=0; }
static void *writer(void *s) { assert(stratum_write_line((void*)1,s,5000)==(int)strlen(s)); return NULL; }
int main(void) {
    const char *frame="{\"id\":1}\n";
    reset(0); assert(stratum_write_line((void*)1,frame,5000)==(int)strlen(frame)); assert(calls==1 && !shuts);
    reset(1); assert(stratum_write_line((void*)1,frame,5000)==(int)strlen(frame)); assert(!strcmp(output,frame) && calls==3 && !shuts);
    reset(2); assert(stratum_write_line((void*)1,frame,5000)==-1); assert(shuts==1 && errno==ETIMEDOUT && calls==2);
    reset(3); assert(stratum_write_line((void*)1,frame,5000)==-1); assert(shuts==1 && errno==EIO);
    reset(4); assert(stratum_write_line((void*)1,frame,5000)==-1); assert(shuts==1 && errno==ETIMEDOUT && calls==1);
    reset(0); assert(stratum_write_line((void*)1,"truncated",5000)==-1); assert(errno==EMSGSIZE && calls==0 && !shuts);
    assert(stratum_write_line(NULL,frame,5000)==-1 && errno==EINVAL);
    assert(stratum_write_line((void*)1,NULL,5000)==-1 && errno==EINVAL);
    assert(stratum_write_line((void*)1,frame,0)==-1 && errno==EINVAL);
    reset(5); pthread_t a,b; const char *one="AAAAAAAAAAAA\n", *two="BBBBBBBBBBBB\n";
    pthread_create(&a,NULL,writer,(void*)one); pthread_create(&b,NULL,writer,(void*)two);
    pthread_join(a,NULL); pthread_join(b,NULL);
    assert(!strcmp(output,"AAAAAAAAAAAA\nBBBBBBBBBBBB\n") || !strcmp(output,"BBBBBBBBBBBB\nAAAAAAAAAAAA\n"));
    reset(6);
    assert(pthread_create(&a,NULL,writer,(void*)one)==0);
    pthread_mutex_lock(&pause_lock);
    while(!writing)pthread_cond_wait(&pause_cv,&pause_lock);
    assert(stratum_write_line_prepared((void*)1,5000,true,prepare_ok,(void*)two)==STRATUM_WRITE_DEFERRED);
    assert(!prepare_calls&&!shuts);
    resume=true;pthread_cond_signal(&pause_cv);pthread_mutex_unlock(&pause_lock);pthread_join(a,NULL);
    assert(stratum_write_line_prepared((void*)1,5000,true,prepare_later,NULL)==STRATUM_WRITE_DEFERRED);
    assert(stratum_write_line_prepared((void*)1,5000,true,prepare_ok,(void*)two)==(int)strlen(two));
    assert(prepare_calls==1&&!shuts&&!strcmp(output,"AAAAAAAAAAAA\nBBBBBBBBBBBB\n"));
    puts("PASS: complete/short writes, timeout, write error, deadline, truncation, invalid arguments, concurrent frame serialization");
}
