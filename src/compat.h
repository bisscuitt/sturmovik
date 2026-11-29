/* Small portability shims for the C library (POSIX vs Windows CRTs). Include it instead of
 * <strings.h>. MinGW-w64 has strcasecmp/strncasecmp in <strings.h>; MSVC only has _stricmp. */
#ifndef SU_COMPAT_H
#define SU_COMPAT_H

#if defined(_MSC_VER)
#include <string.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

#endif
