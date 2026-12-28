#ifndef ECHO_UE4SS_MINI_H
#define ECHO_UE4SS_MINI_H

#include <stdint.h>
#include "rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fast flag checked on every rt_dispatch(0x7101472d10) call. */
extern volatile int g_ue4ss_hook_active;
/* Count of active native UFunction::Func (EX_CallMath / direct exec*) hooks. */
extern volatile int g_ue4ss_native_hook_count;

/* Called from rt_dispatch when pc == UObject::ProcessEvent (0x7101472d10).
 * Returns 1 if it already called fn(c) (or handled the call), 0 to fall through. */
int ue4ss_on_process_event(Cpu *c, GuestFn orig_fn);

/* Called from rt_dispatch when g_ue4ss_native_hook_count > 0.
 * Returns 1 if pc matched a hooked native UFunction::Func and orig_fn(c) was called. */
int ue4ss_on_native_hook(Cpu *c, uint64_t pc, GuestFn orig_fn);

/* Called periodically from hid_poll_locked (also runs ECHO_UE5_PROBE=1). */
void ue4ss_mini_tick(uint64_t t_ns);

/* Called from hle_nn_hid on SDL_KEYDOWN (!repeat) to trigger UE4SS RegisterKeyBind callbacks. */
void ue4ss_on_key_down(int sdl_scancode, uint16_t sdl_mod);

/* Dump last UE4SS Lua->UE5 calls on crash (safe if no calls happened). */
void ue4ss_dump_ring(void);

/* Resolve a UE5 UObject's short FName or full outer-chain name (safe on invalid pointers). */
int ue4ss_get_object_name(uint64_t obj, char *out, size_t cap);
void ue4ss_get_object_full_name(uint64_t obj, char *out, size_t cap);

/* For native runtime code that reads the game's objects (works without LuaJIT). 0 means not found.
 * An FName at an address, and a property or function of a UStruct or UClass by name (parents included). */
int ue4ss_get_fname_at(uint64_t addr, char *out, size_t cap);
uint64_t ue4ss_find_property(uint64_t ustruct, const char *prop_name);
uint64_t ue4ss_find_function(uint64_t uclass, const char *func_name);

/* MVP runtime UDataTable scalar override loader (CSV: RowName,Field1,Field2,...).
 * Supports Bool/Byte/Enum/Int8/Int16/UInt16/Int/UInt32/Int64/UInt64/Float/Double.
 * Only modifies existing rows; safe with or without LuaJIT. Returns fields updated. */
int ue4ss_apply_datatable_csv(uint64_t dt, const char *csv_path);

#ifdef __cplusplus
}
#endif

#endif
