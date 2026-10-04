/*
 * Port shim: the decomp's Runtime/platform.h includes <sys/types.h> for
 * ssize_t. The Windows UCRT has no ssize_t (POSIX type).
 */
#ifndef PORT_SYS_TYPES_H
#define PORT_SYS_TYPES_H

#include_next <sys/types.h>
#include <stddef.h>
#include <stdint.h>

#ifndef _SSIZE_T_DEFINED
#define _SSIZE_T_DEFINED
typedef intptr_t ssize_t;
#endif

#endif
