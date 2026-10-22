/*
 * The C library the game links against.
 *
 * The game was built against the phone's own libc, and it reaches it
 * through ordinals rather than names.  The ordinals were identified
 * from the way the corpus calls them: an ordinal that is handed a
 * format string and a value is the formatter, one that is handed a
 * file handle is the file function, and so on.
 *
 * They are not the ROM's libc - the phone shipped its own - so the
 * reference export list does not apply.
 */
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

extern "C" {

/* ord 31: (dest, src, count, flag) - a block copy. */
void *libc_ord31(void *dest, const void *src, unsigned int count, int flag) {
    (void)flag;
    return memcpy(dest, src, count);
}

/* ord 182: (string, character) - finds a character in a string. */
char *libc_ord182(const char *text, int character) {
    return strchr(const_cast<char *>(text), character);
}

/* ord 187: (file, size, count) - reads from a file. */
unsigned int libc_ord187(FILE *file, unsigned int size, unsigned int count) {
    return (unsigned int)fread(0, size, count, file);
}

/* ord 193: (buffer, size, format, ...) - formats into a buffer. */
int libc_ord193(char *buffer, unsigned int size, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    const int n = vsnprintf(buffer, size, format, ap);
    va_end(ap);
    return n;
}

/* ord 216: (size) - allocates. */
void *libc_ord216(unsigned int size) {
    return malloc(size);
}

/* ord 221: a random byte. */
int libc_ord221(void) {
    return rand() & 0xff;
}

/* ord 232: a random byte, from the other generator. */
int libc_ord232(void) {
    return random() & 0xff;
}

/* ord 239: (microseconds) - waits. */
int libc_ord239(unsigned int microseconds) {
    return usleep(microseconds);
}

/* ord 248: (dest, src) - appends to a string. */
char *libc_ord248(char *dest, const char *src) {
    return strcat(dest, src);
}

/* ord 259: (dest, src) - copies a string. */
char *libc_ord259(char *dest, const char *src) {
    return strcpy(dest, src);
}

/* ord 270: (string) - walks a string, splitting it into tokens. */
char *libc_ord270(char *text) {
    return strtok(text, " \t\n");
}

/* ord 348: (file) - closes a file. */
int libc_ord348(FILE *file) {
    return fclose(file);
}

/* ord 349: (path, mode) - opens a file. */
FILE *libc_ord349(const char *path, const char *mode) {
    return fopen(path, mode);
}

/* ord 350: (file, format, ...) - writes to a file. */
int libc_ord350(FILE *file, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    const int n = vfprintf(file, format, ap);
    va_end(ap);
    return n;
}

/* ord 352: frees a buffer.
 *
 * The decompiler dropped the argument - the same lost-argument shape
 * as the game's own object constructors - so the corpus calls it with
 * none.  The port takes the pointer the caller meant to pass. */
void libc_ord352(void *pointer) {
    free(pointer);
}

/* ------------------------------------------------------------------ *
 * The imports the corpus reaches through the thunks.
 *
 * The decompiler could not resolve these - they are jumps through the
 * import address table - and emitted a body that calls address 0xdd.
 * The ordinal behind each one is known from the image's import table,
 * and the function behind that ordinal from the way the corpus uses it.
 * ------------------------------------------------------------------ */

char *thunk_EXT_FUN_000000b8(const char *text, int character) {
    return libc_ord182(text, character);
}

unsigned int thunk_EXT_FUN_000000be(FILE *file, unsigned int size,
                                    unsigned int count) {
    return libc_ord187(file, size, count);
}

int thunk_EXT_FUN_000000d8(char *buffer, unsigned int size, const char *format,
                            ...) {
    va_list ap;
    va_start(ap, format);
    const int n = vsnprintf(buffer, size, format, ap);
    va_end(ap);
    return n;
}

void *thunk_EXT_FUN_000000dc(unsigned int size) { return libc_ord216(size); }

int thunk_EXT_FUN_000000e8(void) { return libc_ord221(); }

int thunk_EXT_FUN_000000ee(void) { return libc_ord232(); }

int thunk_EXT_FUN_000000f8(unsigned int microseconds) {
    return libc_ord239(microseconds);
}

char *thunk_EXT_FUN_00000102(char *dest, const char *src) {
    return libc_ord248(dest, src);
}

char *thunk_EXT_FUN_0000010e(char *dest, const char *src) {
    return libc_ord259(dest, src);
}

void *thunk_EXT_FUN_00000154(void *dest, const void *src, unsigned int count,
                             int flag) {
    return libc_ord31(dest, src, count, flag);
}

int thunk_EXT_FUN_0000015c(FILE *file) { return libc_ord348(file); }

FILE *thunk_EXT_FUN_0000015e(const char *path, const char *mode) {
    return libc_ord349(path, mode);
}

int thunk_EXT_FUN_00000160(FILE *file, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    const int n = vfprintf(file, format, ap);
    va_end(ap);
    return n;
}

void thunk_EXT_FUN_00000168(void *pointer) { libc_ord352(pointer); }

} // extern "C"
