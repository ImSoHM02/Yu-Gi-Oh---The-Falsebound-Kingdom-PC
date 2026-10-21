#ifndef PORT_WIN_CONSOLE_H
#define PORT_WIN_CONSOLE_H

/* The executable is a windowed (GUI subsystem) program, so Windows opens no console window for it. Log output
 * still reaches a pipe or file the parent passed (scripted runs), or the terminal it was started from
 * (Windows only; a no-op elsewhere). */
void port_attach_console(void);

/* After port_attach_console: 1 if error output goes somewhere a person or a tool can read it (a pipe, a file or a
 * terminal), 0 if it is dropped (started from Explorer). Start-up errors show a message box only in the second case,
 * so that a scripted run never waits on one. Always 1 outside Windows. */
int port_console_present(void);

#endif
