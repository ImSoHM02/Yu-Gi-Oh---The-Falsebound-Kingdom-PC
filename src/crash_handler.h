#ifndef PORT_CRASH_HANDLER_H
#define PORT_CRASH_HANDLER_H

/* Installs an unhandled-exception filter that prints a symbolised stack trace (Windows; no-op elsewhere). */
void port_install_crash_handler(void);

/* Prints the symbolised stack of the calling thread to stderr (diagnostics; the PDB must be next to the executable). */
void port_print_stack(void);

#endif
