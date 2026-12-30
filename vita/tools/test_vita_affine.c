#include <stdio.h>
#include <stdlib.h>
#include "recomp.h"
#include "fast_math.c"
int hle_plugin_object(){__builtin_trap();}
static uint8_t *pages[1<<20],ram[2<<20];
static void divmod32(Context *c){
 uint32_t n=c->r[0],d=c->r[1]; c->r[0]=n/d;c->r[1]=n%d;c->r[15]=c->r[14];
}
static Code lookup(Context *c,uint32_t pc){if(pc!=0x700004d0){printf("unknown %x\n",pc);abort();}return divmod32;}
static Host host={.lookup=lookup};
int main(){
 for(int i=0;i<512;i++)pages[i]=ram+4096*i;
 for(int n=0;n<30000;n++){
 Context a={0};a.read_pages=a.write_pages=pages;a.host=&host;
 for(int i=0;i<16;i++)a.r[i]=rand();
 a.r[0]=n%2?0x30000:0x40000;a.r[1]=0x20000;a.r[2]=0x30000;a.r[13]=0x60000;a.r[14]=0x8000+(n&1);a.r[15]=0x781ac;a.budget=1000;
 for(int i=0;i<15;i++){float t=(rand()%200001-100000)/123.f;memcpy(ram+(i<12?0x20000:0x30000)+4*(i%12),&t,4);}
 Context b=a;uint8_t *d=ram+a.r[0],*st=ram+0x60000-56,orig[12],out[12],stack[56];
 memset(st,77,56);memcpy(orig,d,12);__wrap_f_000781AC(&a);
 memcpy(out,d,12);memcpy(stack,st,56);memcpy(d,orig,12);memset(st,77,56);
 __real_f_000781AC(&b);
 if(memcmp(&a,&b,sizeof a)||memcmp(out,d,12)||memcmp(stack,st,56)){
 printf("case %d budget %d %d out %d\n",n,a.budget,b.budget,memcmp(out,d,12));
 for(int i=0;i<16;i++)if(a.r[i]!=b.r[i])printf("r%d %x %x\n",i,a.r[i],b.r[i]);
 for(int i=0;i<56;i+=4)if(load32(stack+i)!=load32(st+i))printf("sp%d %x %x\n",i,load32(stack+i),load32(st+i));return 1;}
 }puts("PASS 30000");}
