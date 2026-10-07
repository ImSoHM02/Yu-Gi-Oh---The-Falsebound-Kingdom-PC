/*
 * Port shim over Aurora's <dolphin/ar.h>.
 *
 *  - The SDK's ar.h also declares the ARQ request queue (ARQRequest, ARQ_* constants, ARQInit and
 *    friends); Aurora keeps those in <dolphin/arq.h> (implemented in lib/dolphin/AR.cpp). The sound
 *    driver includes only ar.h.
 *  - The SDK's ARQ completion callback takes `ARQRequest*`; Aurora's takes the same pointer as a
 *    `uintptr_t`. Both are one integer register on x64, so the wrapper below passes the driver's
 *    callback through unchanged.
 */
#ifndef PORT_DOLPHIN_AR_H
#define PORT_DOLPHIN_AR_H

#include_next <dolphin/ar.h>
#include <dolphin/arq.h>

static __inline void port_ARQPostRequest(ARQRequest* task, u32 owner, u32 type, u32 priority, uintptr_t source,
                                         uintptr_t dest, u32 length, void (*callback)(ARQRequest*))
{
    ARQPostRequest(task, owner, type, priority, source, dest, length, (ARQCallback)callback);
}

#define ARQPostRequest(task, owner, type, priority, source, dest, length, callback) \
    port_ARQPostRequest((task), (owner), (type), (priority), (source), (dest), (length), (callback))

#endif
