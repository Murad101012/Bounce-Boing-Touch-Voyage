#ifndef NGA_VITA_GPU_MEMORY_H
#define NGA_VITA_GPU_MEMORY_H

/* Sample on the render thread, after context creation. The kernel may have
 * no unassigned CDRAM even when the FluxGL allocator has plenty available. */
typedef struct {
    unsigned total, free, peak;
    int valid;
} VitaVram;

static VitaVram vita_vram;
static char vita_vram_line[80] = "VRAM  -";

static void vita_sample_vram(unsigned total, unsigned available) {
    VitaVram *v = &vita_vram;
    if (v->total != total) v->peak = 0;
    v->total = total;
    v->free = available;
    v->valid = total > 0 && available <= total;
    if (!v->valid) {
        snprintf(vita_vram_line, sizeof(vita_vram_line), "VRAM  -");
        return;
    }
    unsigned used = total - available;
    if (used > v->peak) v->peak = used;
    snprintf(vita_vram_line, sizeof(vita_vram_line),
             "VRAM  %.1f/%.1f МИБ    СВОБОДНО %.1f МИБ",
             used / 1048576.0, total / 1048576.0, available / 1048576.0);
}
#endif
