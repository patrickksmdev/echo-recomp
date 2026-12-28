#ifndef ECHO_PATCH_LOADER_H
#define ECHO_PATCH_LOADER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ECHO_PATCH_APPLIED = 0,
    ECHO_PATCH_DISABLED = 1,
    ECHO_PATCH_MISMATCH = 2,
    ECHO_PATCH_UNMAPPED = 3,
    ECHO_PATCH_INVALID = 4,
} EchoPatchStatus;

/* Scan $ECHO_MODS_DIR/<mod>/patches/ (.ini files) for enabled mods and apply
 * validated guest memory patches (addr + expected original bytes -> new bytes).
 * Safe no-op when no patches exist or when ECHO_PATCHES=0. */
void patch_loader_init(void);

int patch_loader_applied_count(void);

/* Metadata & per-patch toggle accessors for the F1 -> Mods overlay.
 * Toggle changes persist to $NIER_DATA/disabled_patches.txt and apply on restart. */
int patch_loader_count(void);
const char *patch_loader_mod_name(int index);
const char *patch_loader_file_name(int index);
const char *patch_loader_name(int index);
int patch_loader_status(int index);
bool patch_loader_enabled(int index);
void patch_loader_set_enabled(int index, bool enabled);

#ifdef __cplusplus
}
#endif

#endif /* ECHO_PATCH_LOADER_H */
