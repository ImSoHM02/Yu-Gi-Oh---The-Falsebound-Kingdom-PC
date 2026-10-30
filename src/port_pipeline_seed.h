#ifndef PORT_PIPELINE_SEED_H
#define PORT_PIPELINE_SEED_H

/* Aurora's starter pipeline cache, initial_pipeline_cache.db next to the program (port/docs/pipeline-seed.md). Aurora reads it by itself
 * at start; the port only listens to what Aurora says about it, for the self test. */

#include <aurora/aurora.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Before aurora_initialize: PORT_PIPELINE_SEED=0 (a test hook) keeps Aurora from merging the seed. */
void port_pipeline_seed_configure(AuroraConfig* config);

/* Called with every Aurora log line (pc_main.c's log callback): keeps Aurora's verdict on the seed file. */
void port_pipeline_seed_note(const char* module, const char* message);

/* The self test part: the seed was found next to the program and merged with no row skipped. Returns the failure count. */
int port_selftest_pipeline_seed(void);

#ifdef __cplusplus
}
#endif

#endif
