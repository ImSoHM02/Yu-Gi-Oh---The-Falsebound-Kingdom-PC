/*
 * Port shim over Aurora's <dolphin/ar.h>.
 *
 *  - The SDK's ar.h also declares the ARQ request queue (ARQRequest, ARQ_* constants, ARQInit and
 *    friends); Aurora keeps those in <dolphin/arq.h> (implemented in lib/dolphin/AR.cpp). The sound
 *    driver includes only ar.h.
 *  - The SDK's ARAM transfer calls take the main-memory side as a 32-bit address (`u32`). The sound driver
 *    passes real host pointers (the decomp's sources cast them to `uintptr_t`, PC port rule 2), which a `u32`
 *    parameter would truncate. ARStartDMA and ARQPostRequest are therefore macros for the port's own
 *    functions (port/src/snd_host.cpp), which take the address as `uintptr_t`:
 *      - ARStartDMA copies between ARAM (a host buffer, `ARGetStorageAddress()`) and main memory at once;
 *      - ARQPostRequest does the copy at once too, but delivers the completion callback at the start of the
 *        next AX frame instead of inside the call (Aurora's own ARQPostRequest calls it before returning,
 *        which breaks the driver: it sets its next phase after the call returns and the callback checks it).
 *    The ARQ callback takes `ARQRequest*` as in the SDK.
 */
#ifndef PORT_DOLPHIN_AR_H
#define PORT_DOLPHIN_AR_H

#include_next <dolphin/ar.h>
#include <dolphin/arq.h>

#ifdef __cplusplus
extern "C" {
#endif

void port_ARStartDMA(u32 type, uintptr_t mainmem_addr, u32 aram_addr, u32 length);
void port_ARQPostRequest(ARQRequest* task, u32 owner, u32 type, u32 priority, uintptr_t source, uintptr_t dest,
                         u32 length, void (*callback)(ARQRequest*));

#ifdef __cplusplus
}
#endif

#define ARStartDMA(type, mainmem_addr, aram_addr, length) \
    port_ARStartDMA((type), (uintptr_t)(mainmem_addr), (aram_addr), (length))
#define ARQPostRequest(task, owner, type, priority, source, dest, length, callback)                           \
    port_ARQPostRequest((task), (owner), (type), (priority), (uintptr_t)(source), (uintptr_t)(dest), (length), \
                        (callback))

#endif
