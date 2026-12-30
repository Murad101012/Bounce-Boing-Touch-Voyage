/* Replace only the argument setup before A3790. All three original
 * projection calls still run, including clipping and their guest spills.
 * The outer BLOCK_TO has already charged the original 35 instructions. */
static inline int bbv_triangle_args(Context *ctx, uint32_t base, uint32_t sp,
        uint32_t *first, uint32_t *tag, uint32_t *v0, uint32_t *v1, uint32_t *v2,
        uint32_t *a, uint32_t *b, uint32_t *c) {
    const uint8_t *mesh=mem_read_span(ctx,base,280);
    uint8_t *stack=mem_write_span(ctx,sp,36);
    if (!mesh || !stack || stack!=mem_read_span(ctx,sp,36) ||
        sp-base<280 || base-sp<36) return 0;
    uint32_t addr=load32(mesh+24)+mesh[143];
    unsigned step=mesh[142], bytes=2*step+2;
    const uint8_t *indices=mem_read_span(ctx,addr,bytes);
    if (!indices || sp-addr<bytes || addr-sp<36) return 0;
    uint16_t ids[3];
    for (unsigned i=0;i<3;i++) memcpy(ids+i,indices+step*i,2);
    uint32_t pool=load32(mesh+276);
    *a=addr; *b=addr+step; *c=addr+2*step;
    *v0=pool+32u*ids[0]; *v1=pool+32u*ids[1]; *v2=pool+32u*ids[2];
    *first=ids[0]; *tag=ids[0] | ((uint32_t)mesh[130]<<16);
    store32(stack,*v0); store32(stack+4,sp+32); store32(stack+8,sp+28);
    memcpy(stack+20,ids,6);
    store32(stack+28,0); store32(stack+32,255);
    return 1;
}
