/*
 * Entry point of the PC port: initialises Aurora and hands over to the game.
 *
 * This is the link-bring-up version. It exists so that the executable has an entry point and pulls in
 * every unit; it is not expected to run the game correctly.
 *
 * TODO(port-runtime): replace the call to game_main_original with the port's own main loop. The
 * original `main()` (src/game/main.c, compiled here under that name) never returns: it initialises the
 * game, then runs one iteration per displayed frame, each lasting GameSysState.min_retraces (2)
 * retraces, i.e. logic and drawing at 30 Hz. The port needs a tick accumulator (30 Hz logic, render
 * interpolation), the virtual retrace that drives VIWaitForRetrace and the retrace callbacks (see
 * sdk_vi.c), and aurora_update/begin_frame/end_frame around each rendered frame.
 */
#include <stdio.h>
#include <stdlib.h>

#include <aurora/aurora.h>
#include <aurora/main.h> /* `#define main aurora_main`: Aurora's own main() calls this one after SDL setup */

/* src/game/main.c, built with -Dmain=game_main_original. */
extern void game_main_original(void);

static void port_log(AuroraLogLevel level, const char* module, const char* message, unsigned int len)
{
    static const char* const names[] = { "DEBUG", "INFO", "WARNING", "ERROR", "FATAL" };
    FILE* out = level >= LOG_ERROR ? stderr : stdout;

    (void)len;
    fprintf(out, "[%s: %s;%s]\n", names[level], module, message);
    if (level == LOG_FATAL) {
        fflush(out);
        abort();
    }
}

int main(int argc, char* argv[])
{
    AuroraConfig config = { 0 };

    config.appName = "Yu-Gi-Oh! The Falsebound Kingdom";
    config.logCallback = port_log;
    config.logLevel = LOG_INFO;
    config.mem1Size = MEM1_DEFAULT_SIZE;
    config.mem2Size = ARAM_DEFAULT_SIZE; /* ARAM: the sound driver streams banks into it through ARQ */

    aurora_initialize(argc, argv, &config);
    game_main_original();
    aurora_shutdown();
    return 0;
}
