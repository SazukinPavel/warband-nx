/* the queue: two threads add, one takes the read ones, one empties both now and then as unload_current_module does */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "wn_decls.h"
wn_ret_rdx __wrap_f_e39c10(uint64_t,uint64_t); wn_ret_rdx __real_f_e39c10(uint64_t a,uint64_t b){abort();}
static uint8_t rm[0x800]; uint32_t th=1,lim=1; static pthread_mutex_t mq,mr; static volatile int stop; static long added,taken,dropped,bad;
uint64_t S(uint64_t a){ return a==0x448fb50?(uint64_t)&th:a==0x448fa5c?(uint64_t)&lim:a==0x141b0be?(uint64_t)"rb":a; }
void f_eb9c70(uint64_t c,uint64_t a,uint64_t b,uint64_t d){ pthread_mutex_lock(c==0x20fd560?&mq:&mr);} void f_eb9cb0(uint64_t c,uint64_t a,uint64_t b,uint64_t d){ pthread_mutex_unlock(c==0x20fd560?&mq:&mr);}
wn_ret_rax_rdx f_ebc740(uint64_t p,uint64_t m,uint64_t s){ return (wn_ret_rax_rdx){(uint64_t)fopen((char*)p,(char*)m),0};}
wn_ret_rax_rdx f_debb00(uint64_t s,uint64_t r){ return (wn_ret_rax_rdx){s,0};}
void f_e68100(uint64_t a,uint64_t b,uint64_t c,uint64_t d,uint64_t e,uint64_t f,uint64_t g,uint64_t h,v4f i,v4f j,v4f k,v4f l,v4f m,v4f n,v4f o,v4f p){}
void *_Znam(size_t n){return malloc(n);} void *_Znwm(size_t n){return malloc(n);} void _ZdaPv(void*p){free(p);} void _ZdlPv(void*p){free(p);}
#define Q ((uint64_t)rm+0x778)
#define R ((uint64_t)rm+0x790)
static void push(uint64_t v,uint64_t t){ uint64_t b=LD64(v),e=LD64(v+8); if(e==LD64(v+16)){uint64_t n=(e-b)/8,c=n?2*n:1,*q=malloc(c*8); if(n)memcpy(q,(void*)b,n*8); free((void*)b); ST64(v,(uint64_t)q);ST64(v+16,(uint64_t)(q+c)); e=(uint64_t)(q+n);} ST64(e,t); ST64(v+8,e+8);}
static void *adder(void*u){ unsigned s=(unsigned)(uintptr_t)u; while(!stop){ uint8_t*t=calloc(1,0xb8); int i=rand_r(&s)%60; snprintf((char*)t+8,120,"f/%d.dds",i); ST64((uint64_t)t+0xb0,(uint64_t)i); pthread_mutex_lock(&mq); push(Q,(uint64_t)t); added++; pthread_mutex_unlock(&mq); usleep(rand_r(&s)%60);} return 0;}
static void *loader(void*u){ while(!stop){ pthread_mutex_lock(&mq); if(LD64(Q)!=LD64(Q+8)) __wrap_f_e39c10((uint64_t)rm,0); pthread_mutex_unlock(&mq); usleep(20);} return 0;}
static void *taker(void*u){ while(!stop){ pthread_mutex_lock(&mr); for(uint64_t p=LD64(R);p<LD64(R+8);p+=8){ uint64_t t=LD64(p),b=LD64(t+0xa0); uint32_t n=LD32(t+0xa8); int i=(int)LD64(t+0xb0); int want=i<55?1000*(i+1):0; if((int)n!=want||(n&&(((uint8_t*)b)[0]!=i||((uint8_t*)b)[n-1]!=i))) bad++; free((void*)b); free((void*)t); taken++; } ST64(R+8,LD64(R)); pthread_mutex_unlock(&mr); usleep(100);} return 0;}
static void clear(uint64_t v){ for(uint64_t p=LD64(v);p<LD64(v+8);p+=8){ uint64_t t=LD64(p); if(LD64(t+0xa0)){ free((void*)LD64(t+0xa0)); ST64(t+0xa0,0);} dropped++; } ST64(v+8,LD64(v)); }
static void *clearer(void*u){ while(!stop){ usleep(3000); pthread_mutex_lock(&mq); clear(Q); pthread_mutex_unlock(&mq); pthread_mutex_lock(&mr); clear(R); pthread_mutex_unlock(&mr);} return 0;}
int main(){ mkdir("f",0755); for(int i=0;i<55;i++){ char p[40]; snprintf(p,40,"f/%d.dds",i); FILE*f=fopen(p,"wb"); for(int k=0;k<1000*(i+1);k++) fputc(i,f); fclose(f);} pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a,PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&mq,&a); pthread_mutex_init(&mr,&a);
 pthread_t t[5]; pthread_create(t,0,adder,(void*)1); pthread_create(t+1,0,adder,(void*)2); pthread_create(t+2,0,loader,0); pthread_create(t+3,0,taker,0); pthread_create(t+4,0,clearer,0); sleep(12); stop=1; for(int i=0;i<5;i++) pthread_join(t[i],0);
 long left=(LD64(Q+8)-LD64(Q)+LD64(R+8)-LD64(R))/8; printf("added %ld taken %ld emptied %ld left %ld, wrong %ld, sum %s\n",added,taken,dropped,left,bad,added==taken+dropped+left?"right":"WRONG"); }
