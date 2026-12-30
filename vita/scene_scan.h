/* Fast paths for the checked ARM sites in scene_scan.py. Speculative
 * reads use page spans only, so a miss never enters a memory handler. */
#pragma once
#include <string.h>

static inline int bbv_scene_word(Context *c, uint32_t addr, uint32_t *value) {
    const uint8_t *p=mem_read_span(c,addr,4);
    if (!p) return 0;
    *value=load32(p);
    return 1;
}

/* 6DA88 calls 65144 for every byte up to LF. Keep the last call for
 * register/stack effects. Its only writes are the four saved words below
 * SP. Leave unmapped pages, uninitialized strings and aliases alone. */
static inline unsigned bbv_comment_prefix(Context *c, uint32_t sp,
        uint32_t index, uint32_t end, int32_t budget) {
    if (end>INT32_MAX || index>=end || end-index<2 || budget<44 ||
        c->thumb || c->exit || c->depth>=RECOMP_DEPTH_LIMIT ||
        sp<16 || sp>UINT32_MAX-64u || !mem_write_span(c,sp-16,16) ||
        mem_write_span(c,sp-16,16)!=mem_read_span(c,sp-16,16)) return 0;
    uint32_t root, mgr, node, sid, table, bytes;
    if (!bbv_scene_word(c,0x65580u,&root) || root!=0x400230u ||
        !bbv_scene_word(c,root+4,&mgr) || !mgr ||
        !bbv_scene_word(c,sp+60u,&node) ||
        !bbv_scene_word(c,node,&sid) ||
        !bbv_scene_word(c,mgr+420u,&table) ||
        !bbv_scene_word(c,table+4u*sid,&bytes) || bytes>UINT32_MAX-end)
        return 0;
    /* The scalar push must not change a later read. */
    uint32_t refs[]={0x65580u,root+4,node,mgr+420u,table+4u*sid};
    for (unsigned i=0;i<sizeof(refs)/sizeof(refs[0]);i++)
        if (refs[i]-(sp-19u)<19u) return 0;
    uint32_t start=bytes+index;
    unsigned n=end-index, page=4096u-(start&4095u);
    if (n>page) n=page;
    if (n>512) n=512;
    if (n<2 || (int32_t)(22*n)>budget || (start<sp && start+n>sp-16)) return 0;
    const uint8_t *p=mem_read_span(c,start,n);
    if (!p) return 0;
    const uint8_t *lf=memchr(p,10,n);
    return lf ? (unsigned)(lf-p) : n-1;
}

int bbv_reserve_material(void);
/* Two virtual accessors in the material search. Validate both vtables
 * each time. No pointer survives a draw or a guest callback. */
static inline int bbv_material_pair(Context *c, uint32_t owner, uint32_t index,
        uint32_t *object, uint32_t *material, uint32_t *value) {
    uint32_t list,vt,fn,info;
    return bbv_scene_word(c,owner+120,&list) &&
        bbv_scene_word(c,list+4*index,object) &&
        bbv_scene_word(c,*object,&vt) &&
        bbv_scene_word(c,vt+160,&fn) && fn==0x7ce10u &&
        bbv_scene_word(c,*object+128,material) &&
        bbv_scene_word(c,*material,&vt) &&
        bbv_scene_word(c,vt+104,&fn) && fn==0x7dabcu &&
        bbv_scene_word(c,*material+16,&info) &&
        bbv_scene_word(c,info+16,value) && bbv_reserve_material();
}
