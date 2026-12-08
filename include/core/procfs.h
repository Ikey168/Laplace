/* Laplace core: what programs read under /proc and /sys.
 *
 * Nothing is stored: a path is looked up here before the filesystem, and
 * opening a file takes its text then, opening a directory its entries. The
 * text is a function of the machine's state and of journaled clock reads, so it
 * replays. A path that is not listed here falls through to the filesystem.
 */

#ifndef CORE_PROCFS_H
#define CORE_PROCFS_H

#include <stdint.h>
#include <stdbool.h>
#include "process.h"

typedef enum { PF_NONE = 0, PF_FILE, PF_DIR, PF_LINK, PF_MEM } pf_kind_t;

typedef struct {
    pf_kind_t  kind;
    uint32_t   id;          /* which one (procfs.c) */
    process_t* t;           /* whose, under /proc/PID */
    int32_t    fd;          /* /proc/PID/fd/N */
} pf_node_t;

/* Links whose target is a file itself, not a path to look up. */
#define PF_IS_EXE(n)  ((n)->kind == PF_LINK && (n)->id == 1)
#define PF_IS_FD(n)   ((n)->kind == PF_LINK && (n)->id == 2)

/* `path` is absolute. */
bool        procfs_find(process_t* reader, const char* path, pf_node_t* n);
const char* procfs_text(process_t* reader, const pf_node_t* n, uint32_t* len);
/* Directory entry `index`: its name (at least 32 bytes) and d_type; false at the end. */
bool        procfs_dirent(const pf_node_t* n, uint32_t index, char* name, uint8_t* type);
/* What a link says: its length. `out` has at least 320 bytes. */
uint32_t    procfs_readlink(const pf_node_t* n, char* out);

/* The memory programs are told of. */
#define PROCFS_MEM_PAGES 1003520

/* uname's fields, for /proc/version and /proc/sys/kernel too. */
extern const char* const g_uname[6];

#endif /* CORE_PROCFS_H */
