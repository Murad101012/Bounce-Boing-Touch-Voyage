/*
 * The N-Gage 2.0 platform functions the game links against.
 *
 * The game imports exactly nine of them, from three platform DLLs, and
 * every one is either a float operation or a timer.  The names below
 * are the ones the decompiled corpus uses for the import stubs, so this
 * file replaces the scaffold's empty stubs.
 *
 * See docs/formats/n-gage2-platform.md for how each was identified.
 *
 * The calling convention is soft float: the game contains no floating
 * point instructions of its own, so a float argument arrives as its
 * IEEE-754 bit pattern in a general purpose register and the result
 * travels back the same way.  The corpus models every import as
 * returning a pointer, so the bit pattern is returned as a pointer
 * value.
 */
#include "../nga/nga.h"

#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>

namespace {

/* The float result as the bit pattern the game expects. */
void *bits(float value) {
    uint32_t u;
    std::memcpy(&u, &value, sizeof(u));
    return (void *)(uintptr_t)u;
}

void *bits(double value) {
    uint64_t u;
    std::memcpy(&u, &value, sizeof(u));
    return (void *)(uintptr_t)u;
}

} // namespace

/* The corpus is C, so the organs it calls have to have C linkage.
   Without this the linker resolves the C++ mangled name and the
   corpus' call goes to an unresolved stub. */
extern "C" {

/* runtime#9: a double precision clamp helper.  Every call site throws
 * the result away, so the exact operation is not observable; it is used
 * next to the max and multiply helpers while formatting a number. */
void *runtime_ord9(double a, double b) {
    return bits(a < b ? a : b);
}

/* runtime#10: float to a 32 bit integer.  The corpus declares the
 * import without a parameter and keeps the float result of the previous
 * platform call in eax, so the conversion reads eax directly. */
__attribute__((naked)) void *runtime_ord10() {
    __asm__ volatile("movd %eax, %xmm0\n\t"
                     "cvttss2si %xmm0, %eax\n\t"
                     "ret");
}

/* runtime#11: float to a 16 bit integer. */
void *runtime_ord11(float value) {
    return (void *)(uintptr_t)(uintptr_t)(int64_t)(int16_t)value;
}

/* runtime#12: float add. */
void *runtime_ord12(float a, float b) {
    return bits(a + b);
}

/* ngiutil#13: float divide.  Camera code computes the reciprocal of a
 * vector length with this call before scaling the components. */
void *ngiutil_ord13(float a, float b) {
    return bits(a / b);
}

/* ngiutil#14: float multiply.  The game builds every dot product and
 * every matrix product out of this one call. */
void *ngiutil_ord14(float a, float b) {
    return bits(a * b);
}

/* ngiutil#17: float divide. */
void *ngiutil_ord17(float a, float b) {
    return bits(a / b);
}

/* ArenaEnv#1: the platform bootstrap. */
void *ArenaEnv_ord1() {
    return nullptr;
}

/* ArenaEnv#2: float multiply, the component wise scale of a vector. */
void *ArenaEnv_ord2(float a, float b) {
    return bits(a * b);
}

/* ------------------------------------------------------------------ *
 * The N-Gage SDK's allocator.
 *
 * The SDK routes its allocations through the Open C library, but the
 * game reaches them through libpthread ordinals: ordinal 21 allocates
 * and ordinal 1 frees.  The scaffold's stubs return zero, so nothing
 * that allocates can work until these are real.
 * ------------------------------------------------------------------ */

void *libpthread_ord21(int size) {
    if (size <= 0) {
        return nullptr;
    }
    /* The SDK's allocator returns zeroed memory. */
    return std::calloc(1, (size_t)size);
}

void libpthread_ord1(void *pointer) {
    std::free(pointer);
}

/* The SDK's other allocator: a plain allocation, with the size already
 * scaled by the caller. */
void *libpthread_ord12(int size) {
    if (size <= 0) {
        return nullptr;
    }
    return std::malloc((size_t)size);
}

/* euser#613: create a thread.  The game uses this for the resource
 * loading worker, which calls each queued scene's load slot. */
int euser_ord613(void *thread, void *attr, void *(*start)(void *), void *arg) {
    (void)attr;
    return pthread_create((pthread_t *)thread, nullptr, start, arg);
}

/* libc#98 and libc#92: pthread attribute setup/teardown.  The loader
 * passes no attributes to the thread, so these are bookkeeping only. */
void *libc_ord98(void *attr, int stack_size) {
    (void)attr;
    (void)stack_size;
    return nullptr;
}

void *libc_ord92(void *attr) {
    (void)attr;
    return nullptr;
}

/* The C++ runtime's soft-float conversions. */
void *libstdcpp_ord453(int value) {
    return bits((float)value);
}

void *libstdcpp_ord450(int value) {
    return bits((double)value);
}

void *libstdcpp_ord986(unsigned int value) {
    return bits((double)value);
}

void *libstdcpp_ord988(unsigned int value) {
    return bits((float)value);
}

void *libstdcpp_ord990(unsigned long long value) {
    return bits((float)value);
}

/* BBVdl is the game's own helper library, and it carries the double
 * precision versions of the same operations. */
void *BBVdl_ord1(double a, double b) {
    return bits(a > b ? a : b);
}

void *BBVdl_ord3(double a, double b) {
    return bits(a * b);
}

/* BBVdl#4: float to double.  The corpus calls this with a float bit
 * pattern and formats the returned 64-bit double. */
void *BBVdl_ord4(float value) {
    return bits((double)value);
}

/* libc#371: pow(base, exponent), used by the number parser for the
 * decimal scale factor. */
void *libc_ord371(double base, double exponent) {
    return bits(std::pow(base, exponent));
}

/* libstdcpp#992: float less-than predicate used by the geometry bounds
 * code.  Callers branch directly on the comparison flags (CF=1 when
 * a < b), so the helper must leave those flags intact as well as return
 * 0/1 in eax. */
__asm__(
".text\n"
".globl libstdcpp_ord992\n"
".type libstdcpp_ord992,@function\n"
"libstdcpp_ord992:\n"
"  movd 4(%esp), %xmm0\n"
"  movd 8(%esp), %xmm1\n"
"  ucomiss %xmm1, %xmm0\n"
"  cmc\n"
"  setb %al\n"
"  movzbl %al, %eax\n"
"  ret\n"
".size libstdcpp_ord992, .-libstdcpp_ord992\n"
);

} // extern "C"
