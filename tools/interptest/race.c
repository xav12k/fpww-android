/* Many threads write into a page that holds translated code while others make the translator protect it again (jit_arm64.c:
 * usf_jit_write_fault). Ends with "fine" or the crash. ARM64 only: USF_JIT_HOT=0 ./race */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>
#include "../../runtime/src/hle.h"
#include "../../runtime/src/interp.h"
#include "../../runtime/src/jit.h"
#undef getenv
int usf_is_native(uint32_t t){return t==0x7FF00000u;} void usf_native_call(CPU*c,uint32_t t){abort();} uint32_t usf_ms(void){return 0;} void(*usf_native_fn(uint32_t t))(CPU*){return 0;}
void usf_unknown(CPU*c,uint32_t a,const char*w){printf("stop %x %s\n",a,w);exit(1);} void usf_cpuid(CPU*c,uint32_t*a,uint32_t*b,uint32_t*d,uint32_t*e){*a=*b=*d=*e=0;}
void usf_crash_report(CPU*c,int s,void*a){printf("CRASH %d at %p\n",s,a);fflush(stdout);_exit(3);} char*usf_getenv(const char*n){return getenv(n);} int usf_setenv(const char*n,const char*v,int o){return setenv(n,v,o);}
uint32_t usf_exception(CPU*c,uint32_t code,uint32_t eip,uint32_t f,uint32_t n,const uint32_t*i){printf("exception %x at %x\n",code,eip);_exit(4);} void usf_icall(CPU*c,uint32_t t){usf_interp(c,t);}
void usf_interp_thread(CPU*);
#define P 0x20000000u
static volatile int stop; static long runs;
static void*writer(void*a){static __thread CPU c;usf_interp_thread(&c);uint32_t k=(uint32_t)(uintptr_t)a;while(!stop)for(int i=0;i<64;i++)*(volatile uint8_t*)HOST(P+0x800+(i*61+k*7)%0x700)=(uint8_t)i;return 0;}
static void*runner(void*a){static __thread CPU c;usf_interp_thread(&c);uint32_t st=0x30000000u+(uint32_t)(uintptr_t)a*0x10000;while(!stop){c.esp=st+0x8000;*(uint32_t*)HOST(c.esp)=0x7FF00000u;c.ecx=3;usf_interp(&c,P+0x10*((uint32_t)(uintptr_t)a%8));if(c.eax!=7){printf("wrong result %x\n",c.eax);_exit(5);}__atomic_fetch_add(&runs,1,5);}return 0;}
int main(){mmap(usf_mem,(1ull<<32)+65536,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE|MAP_FIXED,-1,0);mprotect(HOST(P),0x1000,3);mprotect(HOST(0x30000000u),0x100000,3);
 for(int i=0;i<8;i++){static const uint8_t code[]={0xB8,7,0,0,0,0x90,0xC3};memcpy(HOST(P+0x10*i),code,7);}
 pthread_t t[8];for(long i=0;i<4;i++)pthread_create(&t[i],0,writer,(void*)i);for(long i=4;i<6;i++)pthread_create(&t[i],0,runner,(void*)i);struct timespec q={12,0};nanosleep(&q,0);stop=1;for(int i=0;i<6;i++)pthread_join(t[i],0);printf("fine: %ld calls\n",runs);return 0;}
