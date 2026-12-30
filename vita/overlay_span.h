/* Worker-owned RGB565 slice. Bit 0 = visible, bit 8 = changed.
 * Results from up to three workers are added, not ORed. */
static inline unsigned bbv_overlay_span(const uint16_t *src, uint16_t *prev,
                                       uint32_t *dst, uint32_t count, int valid) {
    unsigned first = gles_skip_empty(src,count);
    if (valid && !memcmp(prev,src,count*sizeof(*src))) return first<count;
    if (first) memset(dst,0,first*sizeof(*dst));
    unsigned i=first;
#if defined(__vita__) && defined(__ARM_NEON)
    /* Interleave eight RGBA pixels. Transparent sentinel must be zero in
     * all four channels, including when sampled with linear filtering. */
    for (;i+8<=count;i+=8) {
        uint16x8_t px=vld1q_u16(src+i);
        uint8x8_t mask=vmovn_u16(vceqq_u16(px,vdupq_n_u16(GLES_SENTINEL)));
        uint8x8_t r=vmovn_u16(vshrq_n_u16(px,11));
        uint8x8_t g=vand_u8(vmovn_u16(vshrq_n_u16(px,5)),vdup_n_u8(63));
        uint8x8_t b=vand_u8(vmovn_u16(px),vdup_n_u8(31));
        uint8x8x4_t rgba;
        rgba.val[0]=vbic_u8(vorr_u8(vshl_n_u8(r,3),vshr_n_u8(r,2)),mask);
        rgba.val[1]=vbic_u8(vorr_u8(vshl_n_u8(g,2),vshr_n_u8(g,4)),mask);
        rgba.val[2]=vbic_u8(vorr_u8(vshl_n_u8(b,3),vshr_n_u8(b,2)),mask);
        rgba.val[3]=vmvn_u8(mask);
        vst4_u8((uint8_t *)(dst+i),rgba);
    }
#endif
    for (;i<count;++i) {
        uint16_t px=src[i];
        dst[i]=px==GLES_SENTINEL ? 0 : gles_rgb565_to_rgba8888(px,255);
    }
    memcpy(prev,src,count*sizeof(*src));
    return 256u | (first<count);
}

/* A solid clear after an empty background needs no colour conversion.
 * Scan before writing so mixed pages still use the normal path. */
static inline int bbv_clear_span(uint16_t *pixels, unsigned count, uint16_t clear) {
    if (count<32 || pixels[0]!=clear || clear==GLES_SENTINEL) return 0;
    uint64_t word=clear*UINT64_C(0x0001000100010001);
    unsigned i=0;
    for (;i+4<=count;i+=4) {
        uint64_t group;
        memcpy(&group,pixels+i,8);
        if (group!=word) return 0;
    }
    for (;i<count;i++) if (pixels[i]!=clear) return 0;
    for (i=0;i<count;i++) pixels[i]=GLES_SENTINEL;
    return 1;
}
