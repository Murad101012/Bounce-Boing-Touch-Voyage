#include <stdio.h>
#include <stdlib.h>

extern int FUN_0005a240(void);
extern void port_patch_text_data(void);

int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);
    setvbuf(stderr, 0, _IONBF, 0);
    port_patch_text_data();
    fprintf(stderr, "[port] boot harness: calling GameMain\n");
    const int result = FUN_0005a240();
    fprintf(stderr, "[port] boot harness: GameMain returned %d\n", result);
    return result;
}
