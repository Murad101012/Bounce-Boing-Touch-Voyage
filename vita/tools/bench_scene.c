#include "recomp.h"
#include "zero_batch.h"
#include <assert.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
extern void f_00029D5C(Context *), old_f_00029D5C(Context *);
int hle_plugin_object(void){abort();}
static uint8_t mem[8192],*pages[]={mem,mem+4096};
static unsigned pump;
int bbv_try_zero_dispatch(void){pump++; return 1;}
unsigned bbv_batch_zeros(Context *ctx,uint32_t o,uint32_t a,uint32_t b,int32_t budget) {
    unsigned n=bbv_zero_prefix(ctx,o,a,b,budget,65535-(pump&65535));
    pump+=n;
    return n;
}
static Context setup(unsigned start,unsigned count,int budget){
 Context a={0};a.read_pages=a.write_pages=pages;
 a.r[15]=0x29f98;a.r[4]=256;a.r[5]=start;a.r[6]=count;a.budget=budget;
 return a;
}
int main(){
 store32(mem+256+180,512);
 for (int i=0;i<160;i++) {store32(mem+512+4*i,1200+4*i);store32(mem+1200+4*i,2000+32*i);store32(mem+2040+32*i,0xd2914);}
 for(int i=0;i<20000;i++){
   unsigned count=1+rand()%159, start=rand()%count;
   Context a=setup(start,count,17*(count-start)),b=a;
   unsigned init=65535-rand()%300;
   pump=init;old_f_00029D5C(&a);unsigned expected=pump;
   pump=init;f_00029D5C(&b);
   assert(a.exit==EXIT_BUDGET && a.r[15]==0x29fd4 && a.budget==0);
   assert(!memcmp(&a,&b,sizeof a) && pump==expected);
 }
 puts("20000 equivalent 29F98 runs");
 Context a=setup(0,114,17*114);
 for(int rep=0;rep<8;rep++){
    int fast=((rep+1)/2)%2;
    Code fn=fast?f_00029D5C:old_f_00029D5C;
    clock_t start=clock();
    for(int i=0;i<150000;i++){
       Context b=a;fn(&b);
    }
    printf("%s %.3f ms\n",fast?"batch":"scalar",1000.*(clock()-start)/CLOCKS_PER_SEC);
 }
}
