/* Host-side checks for the FluxGL pool readout. No device data required. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gpu_memory.h"

int main(void) {
    const unsigned mib = 1u << 20;
    vita_sample_vram(0, 0);
    assert(!vita_vram.valid);
    vita_sample_vram(64*mib, 40*mib);
    assert(vita_vram.valid && vita_vram.peak == 24*mib);
    assert(strstr(vita_vram_line, "24.0/64.0") && strstr(vita_vram_line, "40.0"));
    vita_sample_vram(64*mib, 48*mib);
    assert(vita_vram.peak == 24*mib);
    vita_sample_vram(64*mib, 0);
    assert(vita_vram.valid && vita_vram.peak == 64*mib);
    vita_sample_vram(64*mib, 65*mib);
    assert(!vita_vram.valid && strcmp(vita_vram_line, "VRAM  -") == 0);
    vita_sample_vram(32*mib, 31*mib);
    assert(vita_vram.peak == mib);
    puts("Passed VRAM display, sample peak, zero and invalid pool checks");
    return 0;
}
