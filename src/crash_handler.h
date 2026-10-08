#ifndef PORT_CRASH_HANDLER_H
#define PORT_CRASH_HANDLER_H

/* Installs an unhandled-exception filter that prints a symbolised stack trace (Windows; no-op elsewhere). */
void port_install_crash_handler(void);

/* Prints the symbolised stack of the calling thread to stderr (diagnostics; the PDB must be next to the executable). */
void port_print_stack(void);

/* Name of the function that contains `addr` (from the PDB; "?" when it is unknown or not on Windows), for diagnostics. */
void port_symbol_name(const void* addr, char* out, int outlen);

/* Return addresses of the calling thread's stack, innermost caller of the caller first (skips this function and the
 * one that called it). Returns how many were stored (0 elsewhere than Windows). Cheap enough for a per-draw check. */
int port_stack_addresses(void** out, int max);

#endif
