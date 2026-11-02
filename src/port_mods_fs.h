/*
 * The few file system helpers the mod loader needs that SDL does not have (resolving a path through links, making a link
 * for the self test). Kept in a file of their own because they include the system headers (windows.h) that the decomp's
 * type shims do not mix with.
 */
#ifndef PORT_MODS_FS_H
#define PORT_MODS_FS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The real path of an existing file or directory with every link resolved, forward slashes, no trailing slash. 1 on success. */
int port_fs_canonical(const char* path, char* out, size_t size);

/* Whether `path` lies inside the directory `root` (both from port_fs_canonical; case-insensitive on Windows). A path equal
 * to the root is not inside it. */
int port_fs_within(const char* root, const char* path);

/* Runs fn(arg) and returns 1, or returns 0 when it raised a hardware exception (an access violation: Windows only; elsewhere
 * the call is unguarded and always returns 1). The scan runs the archive and texture converters on untrusted files through it. */
int port_fs_guarded_call(void (*fn)(void*), void* arg);

/* The running executable's own file (UTF-8, as the system names it): 1 on success. The versus manifest hashes it (port_manifest.h). */
int port_fs_exe_path(char* out, size_t size);
/* Self test helpers: a directory link (a junction or symbolic link) at `link` pointing to the directory `target`; 1 on
 * success (it can need privileges); a scratch directory in the system's temp folder; removal of a tree. */
int port_fs_make_dir_link(const char* link, const char* target);
int port_fs_temp_dir(char* out, size_t size);
void port_fs_remove_tree(const char* path);

#ifdef __cplusplus
}
#endif

#endif
