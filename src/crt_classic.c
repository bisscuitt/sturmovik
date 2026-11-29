/* C library functions for the classic Windows build (STURMOVIK_BACKEND=win32) that msvcrt.dll
 * of Windows 98 SE (6.0.8397) does not have. mingw-w64's import library maps strtoll / strtoull
 * onto msvcrt's _strtoi64 / _strtoui64, which arrived with msvcrt 7.0 (Windows XP); its scanf
 * (the C99 one, __USE_MINGW_ANSI_STDIO) calls them. Defined here, the linker takes these instead
 * of the import (tools/check-imports.sh win98se). */
/* (only in the classic Windows build: the test harnesses compile all of src/ natively) */
#if defined(_WIN32) && defined(STURMOVIK_CLASSIC_WIN)
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>

static int digit(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

/* the magnitude, the sign and whether it overflowed `limit` (as unsigned) */
static unsigned long long parse(const char *s, char **end, int base, bool *neg, unsigned long long limit, bool *over)
{
    const char *p = s;
    unsigned long long v = 0;
    bool any = false;
    *neg = false, *over = false;
    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
        if (end) *end = (char *)s;
        return 0;
    }
    while (isspace((unsigned char)*p)) p++;
    if (*p == '+' || *p == '-') *neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit((unsigned char)p[2]) < 16)
        p += 2, base = 16;
    else if (base == 0)
        base = *p == '0' ? 8 : 10;
    for (int d; (d = digit((unsigned char)*p)) < base; p++) {
        any = true;
        if (*over) continue;
        if (v > (limit - (unsigned long long)d) / (unsigned long long)base) *over = true;
        else v = v * (unsigned long long)base + (unsigned long long)d;
    }
    if (end) *end = (char *)(any ? p : s);
    return v;
}

long long strtoll(const char *s, char **end, int base)
{
    bool neg, over;
    unsigned long long lim = (unsigned long long)LLONG_MAX + 1; /* |LLONG_MIN| */
    unsigned long long v = parse(s, end, base, &neg, lim, &over);
    if (!over && !neg && v == lim) over = true;
    if (over) {
        errno = ERANGE;
        return neg ? LLONG_MIN : LLONG_MAX;
    }
    return neg ? (long long)(0 - v) : (long long)v;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    bool neg, over;
    unsigned long long v = parse(s, end, base, &neg, ULLONG_MAX, &over);
    if (over) {
        errno = ERANGE;
        return ULLONG_MAX;
    }
    return neg ? 0 - v : v;
}

#else
typedef int su_empty_translation_unit;
#endif
