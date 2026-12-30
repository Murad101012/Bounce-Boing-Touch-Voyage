/* Profile-only. The calling game thread owns the trial for one capture.
 * Change only its mask. The two pixel workers keep CPU1 and CPU2. */
#include <psp2/kernel/cpu.h>
static int trial_original, trial_pinned, trial_failed;

static int trial_restore(void) {
    if (!trial_pinned) return 1;
    int id=sceKernelGetThreadId();
    if (sceKernelChangeThreadCpuAffinityMask(id,trial_original)<0 ||
        sceKernelGetThreadCpuAffinityMask(id)!=trial_original) {
        trial_failed=1;
        return 0;
    }
    trial_pinned=0;
    return 1;
}

static void trial_begin(void) {
    if (!trial_restore()) return;
    trial_original=sceKernelGetThreadCpuAffinityMask(sceKernelGetThreadId());
    trial_failed=(trial_original!=SCE_KERNEL_CPU_MASK_USER_ALL);
}

static void trial_next(unsigned frames) {
    /* Alternating AB / BA pairs balance linear drift in a fixed view. */
    static const char order[]="ABBABAABABBA";
    if (trial_failed || frames>=600 || frames%50) return;
    int pin=order[frames/50]=='B';
    if (pin==trial_pinned) return;
    if (!pin) { trial_restore(); return; }
    int id=sceKernelGetThreadId();
    if (sceKernelChangeThreadCpuAffinityMask(id,SCE_KERNEL_CPU_MASK_USER_0)<0) {
        trial_failed=1;
        return;
    }
    trial_pinned=1;
    if (sceKernelGetThreadCpuAffinityMask(id)!=SCE_KERNEL_CPU_MASK_USER_0) {
        trial_failed=1;
        trial_restore();
    }
}
