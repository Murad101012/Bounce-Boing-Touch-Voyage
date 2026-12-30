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
 store32(ram+0xcc660,0x700004d0);store32(ram+0xd3514,0xffff8000);store32(ram+0xd32a0,65535);store32(ram+0xd3618,0xffff8000);
 uint8_t *m=ram+0x40000,*v=ram+0x50000,*s=ram+0x60000,*sp=ram+0x70a00;
 store32(sp,0x50000);store32(sp+4,0x70100);store32(sp+8,0x70101);
 store32(m+12,0x60000);m[124]=64;m[131]=12;
 int hits=0;
 for(int n=0;n<50000;n++){
  Context c={0};c.read_pages=c.write_pages=pages;c.host=&host;
  c.r[1]=0x40000;c.r[3]=123;c.r[13]=0x70a00;c.r[14]=0x9010;c.r[15]=0xd30fc;c.budget=12345;
  for(int i=4;i<13;i++)c.r[i]=rand();
  for(int i=0;i<12;i++)store32(m+72+4*i,(rand()%131072)-65536);
  store32(m+116,(n&4)? -(rand()%4000000):1+rand()%4000000);
  store32(m+156,rand());
  for(int i=0;i<3;i++)store32(s+4*i,rand()%65536-32768);
  m[136]=n%2;m[130]=rand();
  m[124]=(n&2)?64:0;
  store32(m+48,480);store32(m+52,272);store32(m+56,1+rand()%40000000);
  store32(m+40,544);store32(m+44,960);store32(m+148,1000);store32(m+152,3000000);store32(m+160,rand());
  memset(v,0x5b,32);memset(sp-64,0x6c,64);ram[0x70100]=n;ram[0x70101]=n>>8;
  Context a=c,b=c;
  if(!bbv_vertex_miss(&a,sp))continue;
  hits++;
  uint8_t out[32],stack[64],masks[2];memcpy(out,v,32);memcpy(stack,sp-64,64);memcpy(masks,ram+0x70100,2);
  memset(v,0x5b,32);memset(sp-64,0x6c,64);ram[0x70100]=n;ram[0x70101]=n>>8;
  __real_f_000D30FC(&b);
  if(memcmp(&a,&b,sizeof a)||memcmp(out,v,32)||memcmp(stack,sp-64,64)||memcmp(masks,ram+0x70100,2)){
   printf("fail n=%d budget %d %d flags %d%d%d%d %d%d%d%d masks %d\n",n,a.budget,b.budget,a.n,a.z,a.c,a.v,b.n,b.z,b.c,b.v,memcmp(masks,ram+0x70100,2));
   for(int i=0;i<16;i++)if(a.r[i]!=b.r[i])printf("r%d %x %x\n",i,a.r[i],b.r[i]);
   for(int i=0;i<32;i+=4)if(load32(out+i)!=load32(v+i))printf("v%d %x %x\n",i,load32(out+i),load32(v+i));
   for(int i=0;i<64;i+=4)if(load32(stack+i)!=load32(sp-64+i))printf("stack%d %x %x\n",i,load32(stack+i),load32(sp-64+i));
   return 1;
  }
 }
 printf("matched=%d\n",hits);return hits!=50000;
}
