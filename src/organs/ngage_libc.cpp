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
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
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

/* ord 185: (string, separators) - the next token. */
char *libc_ord185(char *text, const char *separators) {
    return strtok(text, separators);
}

/* ord 187: (file, size, count) - reads from a file. */
unsigned int libc_ord187(FILE *file, unsigned int size, unsigned int count) {
    return (unsigned int)fread(0, size, count, file);
}

/* ord 193: (buffer, size, format, ...) - formats a UTF-16 buffer.
 *
 * The game's paths are Symbian UTF-16 strings.  The format is a UTF-16
 * "%s" and the argument is the game's narrow string; glibc's
 * vswprintf cannot be used directly because Linux wchar_t is 32-bit
 * while the N-Gage's units are 16-bit. */
static int utf16_format(uint16_t *buffer, unsigned int size,
                        const uint16_t *format, va_list ap) {
    unsigned int n = 0;
    while (*format) {
        uint16_t c = *format++;
        if (c == '%' && *format == 's') {
            const char *text = va_arg(ap, const char *);
            ++format;
            while (text && *text) {
                if (n + 1 < size) buffer[n] = (unsigned char)*text;
                ++n;
                ++text;
            }
        } else if (c == '%' && *format == '%') {
            ++format;
            if (n + 1 < size) buffer[n] = '%';
            ++n;
        } else if (c == '%' && (*format == 'd' || *format == 'u' ||
                                *format == 'x')) {
            const int width = *format++;
            char tmp[32];
            int value;
            if (width == 'd') value = va_arg(ap, int);
            else value = (int)va_arg(ap, unsigned int);
            const int len = (width == 'x')
                ? snprintf(tmp, sizeof(tmp), "%x", (unsigned)value)
                : snprintf(tmp, sizeof(tmp), (width == 'd') ? "%d" : "%u",
                           value);
            for (int i = 0; i < len; ++i) {
                if (n + 1 < size) buffer[n] = (unsigned char)tmp[i];
                ++n;
            }
        } else {
            if (n + 1 < size) buffer[n] = c;
            ++n;
        }
    }
    if (size) buffer[n < size ? n : size - 1] = 0;
    return (int)n;
}

int libc_ord193(uint16_t *buffer, unsigned int size,
                const uint16_t *format, ...) {
    va_list ap;
    va_start(ap, format);
    const int n = utf16_format(buffer, size, format, ap);
    va_end(ap);
    return n;
}

/* ord 216: (time_t *) - the current time.  The corpus loses the return
 * type, but every call site either ignores it or passes the struct tm
 * from ord 216's companion to strftime. */
time_t libc_ord216(time_t *out) {
    return time(out);
}

/* ord 221: (character) - lower-case conversion. */
int libc_ord221(int character) {
    return std::tolower((unsigned char)character);
}

/* ord 232: (character) - upper-case conversion. */
int libc_ord232(int character) {
    return std::toupper((unsigned char)character);
}

/* ord 239: (microseconds) - waits. */
int libc_ord239(unsigned int microseconds) {
    return usleep(microseconds);
}

/* ord 248: (dest, src) - appends a UTF-16 string. */
uint16_t *libc_ord248(uint16_t *dest, const uint16_t *src) {
    uint16_t *out = dest;
    while (*dest) ++dest;
    while ((*dest++ = *src++) != 0) {}
    return out;
}

/* ord 259: (dest, src) - copies a UTF-16 string. */
uint16_t *libc_ord259(uint16_t *dest, const uint16_t *src) {
    uint16_t *out = dest;
    while ((*dest++ = *src++) != 0) {}
    return out;
}

/* ord 390: (squared length) - the float square root.  The game passes
 * and receives the IEEE-754 bit pattern because the whole corpus uses the
 * soft-float ABI. */
uint32_t libc_ord390(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    value = std::sqrt(value);
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* ord 397: (angle) - tangent.  The camera builders pass half the
 * field of view and then divide by the result. */
uint32_t libc_ord397(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    value = std::tan(value);
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* ord 440: (tangent) - arc tangent.  The camera constructor converts
 * the far-plane ratio back into an angle and doubles it. */
uint32_t libc_ord440(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    value = std::atan(value);
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* ord 270: (string) - length of a UTF-16 string. */
unsigned int libc_ord270(const uint16_t *text) {
    unsigned int length = 0;
    if (text) {
        while (text[length]) ++length;
    }
    return length;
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

/* Import thunk 0xb8 is a one-argument ctype predicate, not strchr. */
int thunk_EXT_FUN_000000b6(int character) {
    return std::isalpha((unsigned char)character) != 0;
}

int thunk_EXT_FUN_000000b8(int character) {
    return std::isdigit((unsigned char)character) != 0;
}

int thunk_EXT_FUN_000000be(int character) {
    return std::isspace((unsigned char)character) != 0;
}

struct tm *thunk_EXT_FUN_000000d8(const time_t *time_value) {
    return localtime(time_value);
}

void *thunk_EXT_FUN_000000dc(unsigned int size) { return malloc(size); }

int thunk_EXT_FUN_000000e8(const void *left, const void *right,
                            unsigned int count) {
    return memcmp(left, right, count);
}

int thunk_EXT_FUN_000000ee(void *value) {
    (void)value;
    return 0;
}

int thunk_EXT_FUN_000000f8(unsigned int microseconds) {
    return libc_ord239(microseconds);
}

uint16_t *thunk_EXT_FUN_00000102(uint16_t *dest, const uint16_t *src) {
    return libc_ord248(dest, src);
}

uint16_t *thunk_EXT_FUN_0000010e(uint16_t *dest, const uint16_t *src) {
    return libc_ord259(dest, src);
}

void *thunk_EXT_FUN_00000154(void *dest, const void *src, unsigned int count,
                             int flag) {
    return libc_ord31(dest, src, count, flag);
}

char *thunk_EXT_FUN_0000015c(char *text, unsigned long argument) {
    if (argument < 0x10000) {
        return strchr(text, (int)argument);
    }
    return strcat(text, (const char *)argument);
}

/* The game uses this import wherever it compares two C strings,
 * including the resource extension checks.  It is strcmp, not fopen. */
int thunk_EXT_FUN_0000015e(const char *left, const char *right) {
    if (!left || !right) {
        return left ? 1 : (right ? -1 : 0);
    }
    return std::strcmp(left, right);
}

char *thunk_EXT_FUN_00000160(char *dest, const char *src) {
    return strcpy(dest, src);
}

/* This thunk is not ord 352.  The corpus uses it wherever it needs the
 * length of a C string: the result is compared with a buffer size, added
 * to a pointer, or passed as a copy length.  The import table's naming
 * puts it next to ord 352, but the function is strlen. */
unsigned int thunk_EXT_FUN_00000168(const char *text) {
    return text ? (unsigned int)std::strlen(text) : 0;
}

} // extern "C"
