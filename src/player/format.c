/* The C library of the Vita does not know the "z" and "t" of "%zu" and "%td":
 * it prints them as text and leaves the number for the next conversion. When
 * libmpv reported a full packet queue, a "%s" got a number that way and the
 * app crashed. Its messages are formatted by vsnprintf(), which the linker
 * sends through here (--wrap in CMakeLists.txt). size_t and ptrdiff_t are as
 * wide as int on the Vita, so the letter can simply be left out. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int __real_vsnprintf(char *out, size_t size, const char *format, va_list args);
int __wrap_vsnprintf(char *out, size_t size, const char *format, va_list args);

static int needs_change(const char *format)
{
    while ((format = strchr(format, '%'))) {
        ++format;
        format += strspn(format, "-+ #0123456789.*");
        if (*format == 'z' || *format == 't') return 1;
        if (*format) ++format;
    }
    return 0;
}

int __wrap_vsnprintf(char *out, size_t size, const char *format, va_list args)
{
    char local[256];
    char *changed = local, *to;
    size_t length;
    int result;
    if (!needs_change(format)) return __real_vsnprintf(out, size, format, args);
    length = strlen(format);
    if (length >= sizeof(local) && !(changed = malloc(length + 1))) return -1;
    to = changed;
    while (*format) {
        size_t skip;
        if (*format != '%') { *to++ = *format++; continue; }
        skip = 1 + strspn(format + 1, "-+ #0123456789.*");
        memcpy(to, format, skip);
        to += skip;
        format += skip;
        if (*format == 'z' || *format == 't') ++format;
        if (*format) *to++ = *format++;
    }
    *to = '\0';
    result = __real_vsnprintf(out, size, changed, args);
    if (changed != local) free(changed);
    return result;
}
