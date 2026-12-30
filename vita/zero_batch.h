/* 29F98: consume only an uninterrupted prefix of D2914 callbacks.
 * Every iteration reads live object/vtable pointers. No caching across
 * calls that can change the scene. Leave the last iteration (and every
 * input pump boundary) to the original dispatch and register spills. */
static inline unsigned bbv_zero_prefix(Context *ctx, uint32_t owner,
        uint32_t start, uint32_t end, int32_t budget, unsigned room) {
    if (ctx->thumb || ctx->exit || ctx->depth>=RECOMP_DEPTH_LIMIT ||
        end>INT32_MAX || start>=end || end-start<3 || budget<51 || !room) return 0;
    const uint8_t *slot=mem_read_span(ctx,owner+180u,4);
    if (!slot) return 0;
    uint32_t base=load32(slot)+4u*start;
    unsigned limit=end-start-1;
    if (limit>room) limit=room;
    if (limit>256) limit=256;
    if (budget<(int32_t)(17u*(limit+1))) return 0;
    const uint8_t *list=mem_read_span(ctx,base,limit*4u);
    if (!list) return 0;
    unsigned i=0;
    for (;i<limit;i++) {
        const uint8_t *obj=mem_read_span(ctx,load32(list+4*i),4);
        if (!obj) break;
        const uint8_t *fn=mem_read_span(ctx,load32(obj)+40u,4);
        if (!fn || load32(fn)!=0xd2914u) break;
    }
    return i;
}
