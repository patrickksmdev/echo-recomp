#ifndef ECHO_PLUGIN_LOADER_H
#define ECHO_PLUGIN_LOADER_H

#include <stdint.h>
#include "rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fast flags checked in rt_dispatch() — 0 when no native plugin hooks are registered. */
extern volatile int g_plugin_hook_count;
extern volatile int g_plugin_ufunc_hook_count;

/* Scan $NIER_DATA/mods/<mod>/plugin/ and load enabled native plugins (.so / .dll).
 * Safe to call when no plugins exist or when ECHO_PLUGINS=0. */
void plugin_loader_init(void);

/* Called from rt_dispatch() only when g_plugin_hook_count > 0.
 * Returns 1 if a plugin hook handled the call, 0 to continue to orig_fn. */
int plugin_on_dispatch(Cpu *c, uint64_t pc, GuestFn orig_fn);

/* Called from rt_dispatch() on ProcessEvent only when g_plugin_ufunc_hook_count > 0.
 * Returns 1 if a plugin hook handled the call, 0 to continue to orig_fn. */
int plugin_on_process_event(Cpu *c, GuestFn orig_fn);

/* Called periodically from hid_poll_locked(). */
void plugin_loader_tick(uint64_t t_ns);

/* Invoke optional echo_plugin_shutdown() on all loaded plugins. */
void plugin_loader_shutdown(void);

/* Metadata accessors for the F1 -> Mods overlay. */
int plugin_loader_count(void);
const char *plugin_loader_name(int index);
const char *plugin_loader_version(int index);
const char *plugin_loader_mod_name(int index);

/* Plugin-registered F1 UI options (toggles and int sliders). */
typedef enum {
    ECHO_OPT_TOGGLE = 0,
    ECHO_OPT_SLIDER_INT = 1,
} EchoPluginOptionKind;

typedef struct {
    int plugin_index;
    EchoPluginOptionKind kind;
    const char *label;
    const char *desc;
    int *value;
    int min_val;
    int max_val;
    void (*on_change)(int new_value);
} EchoPluginOption;

int plugin_loader_option_count(void);
const EchoPluginOption *plugin_loader_option_get(int index);

#ifdef __cplusplus
}
#endif

#endif /* ECHO_PLUGIN_LOADER_H */
