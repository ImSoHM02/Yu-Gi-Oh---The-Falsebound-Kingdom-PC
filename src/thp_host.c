/*
 * Host glue of the movie player (src/game/thp.c, unchanged except for one guarded line, see below).
 *
 * The player is a state machine on a game thread (priority 9, entry movie_thread_main) that DVD read callbacks and the
 * scene tick wake with OSResumeThread; each wake does one step (movie_player_step) and the thread suspends itself again. The
 * port has no threads that run in parallel (sdk_os.c): it registers that entry as a "host thread", which sdk_os.c then
 * runs on the main thread, to its next self-suspend, wherever the DVD pump runs (dvd_host.c). Nothing of the player
 * itself is replaced.
 *
 * What else the player needs from the port, and where it is:
 *   - its header structs and frame size words in host byte order: thp_convert.c, called from the read hook in dvd_host.c;
 *   - the AI: snd_ai.cpp (AIRegisterDMACallback returns the sound driver's callback, the DMA buffers are played and
 *     the buffer AX programmed is readable through port_AIGetDMAStartPtr, which thp.c's TARGET_PC branch calls);
 *   - the picture: Aurora's THPVideoDecode writes the three planes in the GameCube's I8 tile order and movie_draw_frame draws
 *     them with the 4-stage YUV to RGB TEV set-up through Aurora's GX, like any other textured quad.
 * See port/docs/file-conversion.md ("THP movies") and port/docs/audio.md ("THP").
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/dvd_file.h>

void* movie_thread_main(void* arg); /* thp.c: the player thread's entry */
void port_os_register_host_thread_entry(void* (*entry)(void*)); /* sdk_os.c */
extern char* movie_names[1]; /* thp.c: the table of movie files by index (movie_open); one entry */

void port_thp_host_init(void)
{
    port_os_register_host_thread_entry(movie_thread_main);
}

/* Dev only: --movie-file / PORT_MOVIE_FILE. The title opens movie 0 of the table; this puts another disc file there, or "none":
 * no file, so that `movie_open(0, 0)` returns 0 and the title goes on as it does when a movie cannot be opened (the flow, and
 * so every frame number, of the runs before the movie player worked). */
int port_thp_set_opening_movie(const char* path)
{
    static char name[DVD_PATH_MAX];

    if (path != NULL && strcmp(path, "none") == 0) {
        movie_names[0] = NULL;
        return 1;
    }
    if (path == NULL || strlen(path) >= sizeof(name) || !dvd_file_exists(path)) {
        return 0;
    }
    strcpy(name, path);
    movie_names[0] = name;
    return 1;
}
