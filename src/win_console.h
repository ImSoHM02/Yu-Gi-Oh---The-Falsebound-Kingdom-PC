#ifndef PORT_WIN_CONSOLE_H
#define PORT_WIN_CONSOLE_H

/* The executable is a windowed (GUI subsystem) program, so Windows opens no console window for it. Log output
 * still reaches a pipe or file the parent passed (scripted runs), or the terminal it was started from
 * (Windows only; a no-op elsewhere). */
void port_attach_console(void);

#endif
