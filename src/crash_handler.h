#ifndef PORT_CRASH_HANDLER_H
#define PORT_CRASH_HANDLER_H

/* Installs an unhandled-exception filter that prints a symbolised stack trace (Windows; no-op elsewhere). */
void port_install_crash_handler(void);

#endif
