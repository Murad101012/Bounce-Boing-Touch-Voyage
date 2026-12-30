/* D30FC, tag-hit arm only. Same scratch-register contract as fast_math.c.
 * A return value of 256 leaves every byte untouched for normal dispatch.
 * Use the caller's page tables directly, no reload of all guest registers
 * is required on a hit. ARM reads the AND mask before the OR mask. */
static ALWAYS_INLINE unsigned bbv_reuse_vertex(uint8_t *const *read,
        uint8_t *const *write, uint32_t sp, uint32_t tag) {
    const uint8_t *args = mem_span_in(read, sp, 12);
    if (UNLIKELY(!args)) return 256;
    const uint8_t *v = mem_span_in(read, load32(args), 20);
    if (!v || load32(v+16) != tag) return 256;
    uint8_t *a = mem_span_in(write, load32(args+4), 1);
    uint8_t *b = mem_span_in(write, load32(args+8), 1);
    if (UNLIKELY(!a || !b)) return 256;
    uint8_t mask = v[11];
    *a &= mask;
    unsigned old = *b;
    *b = old | mask;
    return old;
}
