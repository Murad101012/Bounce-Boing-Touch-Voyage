#include <stdio.h>
#include <stdlib.h>
#include "recomp.h"
#include "functions.h"
#include "menu_span.h"
#include "fade.h"
static int check_width(void);
int hle_plugin_object(){__builtin_trap();}
static uint8_t *pages[1<<20],ram[65536],ref[65536],before[65536];
#include "menu_test.inc"
int main(void){
 for(int i=0;i<16;i++) pages[i]=ram+i*4096;
 for(int n=0;n<16000;n++){
 Context a={0};a.read_pages=a.write_pages=pages;
 for(int i=0;i<15;i++)a.r[i]=rand();
 int width=3+rand()%512;
 a.r[13]=0xe800;a.r[15]=0x3d22c;a.budget=n%5?200000:rand()%70000;
 a.r[0]=0x1000+(rand()%2048)*2;a.r[1]=0x6000+(rand()%2048)*2;a.r[2]=a.r[3]=540;
 uint32_t args[]={1,1+width,0,3,3,0,n%17,n%3?0:rand()%19,rand()%65536};
 memcpy(ram+a.r[13],args,sizeof args);
 for(int i=0;i<1620;i++){
 uint16_t px=rand(),q=rand();
 if(n%7==0)px|=0xf000;
 if(n%7==1)px&=4095;
 memcpy(ram+a.r[1]+i*2,&px,2);memcpy(ram+a.r[0]+i*2,&q,2);
 }
 Context b=a;memcpy(before,ram,sizeof ram); f_0003D22C(&a);
 memcpy(ref,ram,sizeof ram);memcpy(ram,before,sizeof ram); fast(&b);
 if(memcmp(&a,&b,sizeof a)||memcmp(ref,ram,sizeof ram)){
 printf("diff %d budget %d/%d mem %d\n",n,a.budget,b.budget,memcmp(ref,ram,sizeof ram));return 1;}
 }puts("PASS 16000");return check_width();
}

#include "glyph_test.inc"
static int check_width(void) {
 for (unsigned n=0;n<3000;n++) {
    Context a={0};
    a.read_pages=a.write_pages=pages;
    a.r[0]=0x1000;a.r[1]=0x2000;a.r[2]=0;a.r[3]=16;
    a.r[13]=0xe800;a.r[14]=0x9010;a.r[15]=0x26300;
    a.budget=(n&1)?1000000:rand()%32000;
    unsigned table=0x3000+4*(rand()%1024),count=rand()%400;
    store32(ram+0x1020,3);
    store32(ram+0x1028,table);
    store32(ram+0x102c,count);
    for(unsigned i=0;i<count;i++) {
        store32(ram+table+i*32+16,rand()%30);
        store32(ram+table+i*32+28,(i*333u)&65535);
    }
    for(unsigned i=0;i<16;i++){
        uint16_t key=(rand()%500)*333u;
        memcpy(ram+0x2000+2*i,&key,2);
    }
    Context b=a;
    memcpy(before,ram,sizeof ram);
    f_00026300(&a);
    memcpy(ref,ram,sizeof ram); memcpy(ram,before,sizeof ram);
    fast_width(&b);
    if(memcmp(&a,&b,sizeof a)||memcmp(ref,ram,sizeof ram)) {
        printf("width failed %u\n",n); return 1;
    }
 }
 puts("PASS 3000 glyph width comparisons");return 0;
}
