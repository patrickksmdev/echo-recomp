# Deep Modding Guide (Non-Lua)

In addition to **LayeredFS** asset replacements and **UE4SS (Lua)** / **MogHub** scripts, `echo-recomp` supports native C/C++ plugins, SPIR-V shader overrides, declarative data patches, and runtime `UDataTable` CSV scalar overrides.

---

## 1. Native Plugins (`.so` / `.dll` — ABI v1)

Native plugins run compiled C/C++ code directly inside the host process with zero interpreter overhead.

> **Security notice:** Native plugins have full system access with the same permissions as `echo_recomp`. Only install plugins from trusted authors. Set `ECHO_PLUGINS=0` to disable all native plugins globally.

### Folder Layout
```text
$NIER_DATA/mods/<ModName>/plugin/<plugin_name>.so    # Linux x86-64
%LOCALAPPDATA%\echo-recomp\mods\<ModName>\plugin\<plugin_name>.dll  # Windows x86-64
```

Plugins respect the mod's enabled/disabled state in `F1` → **Mods** (`$NIER_DATA/disabled_mods.txt`). Loaded plugins appear in the **`NATIVE PLUGINS`** card.

### Minimal Example
See [`tools/tests/sample_plugin.c`](../tools/tests/sample_plugin.c) and [`runtime/src/echo_plugin.h`](../runtime/src/echo_plugin.h).

Required export:
```c
ECHO_PLUGIN_EXPORT int echo_plugin_init(const EchoHostAPI *host, EchoPluginInfo *out_info);
```

Optional exports:
```c
ECHO_PLUGIN_EXPORT void echo_plugin_on_frame(uint64_t monotonic_ns);
ECHO_PLUGIN_EXPORT void echo_plugin_shutdown(void);
```

### Host API (`EchoHostAPI`)
- `log(fmt, ...)` — logs to the same stream as `echo_recomp`.
- `mem_read(addr, dst, size)` — crash-safe read using `plat_mem_read`.
- `mem_write(addr, src, size)` — page-checked write into writable guest memory.
- `hook_dispatch(guest_pc, fn)` / `unhook_dispatch(guest_pc, fn)` — lock-free hook registration for indirect `rt_dispatch()` calls (vtables, function pointers, `ProcessEvent`, `FUNC_Native`, and HLE stubs). Zero overhead when no hooks are registered.
- `add_toggle(label, desc, &val, on_change)` / `add_slider_int(label, desc, &val, min, max, on_change)` — register native controls rendered directly inside `F1` → **Mods** → **NATIVE PLUGINS** (no ImGui dependency required in plugins).
- `get_uobject_name(uobj, out, cap)` / `get_uobject_full_name(uobj, out, cap)` — resolve UE5 `UObject` / `UFunction` names safely (useful inside `ProcessEvent` hooks).
- `hook_ufunction(func_name, fn)` / `unhook_ufunction(func_name, fn)` — hook UE5 `ProcessEvent` calls by `UFunction` short name (e.g. `"ReceiveBeginPlay"`), full name substring, or `"*"` to observe all calls. Works with or without Lua mods loaded and preserves ABI v1 backwards compatibility.

### Compiling (Linux)
```bash
clang -shared -fPIC -O2 -Iruntime/src tools/tests/sample_plugin.c -o sample_plugin.so
```

### Compiling (Windows MSYS2 CLANG64)
```bash
clang -shared -O2 -Iruntime/src tools/tests/sample_plugin.c -o sample_plugin.dll
```

---

## 2. SPIR-V Shader Overrides

Any enabled mod can replace compiled Vulkan shaders by placing a `.spv` file named after the shader's 64-bit fingerprint (`<16 lowercase hex chars>.spv`):

```text
$NIER_DATA/mods/<ModName>/shaders/4a8fd44bc135f16a.spv
```

`echo-recomp` validates the file size (`20 bytes .. 16 MB`, multiple of 4) and SPIR-V magic header (`0x07230203`), replaces the translated module before `vkCreateShaderModule()`, and recomputes `spirv_id` for pipeline caching.

When no enabled mod has a `shaders/` directory, the lookup is a single empty-map check with zero filesystem I/O.

---

## 3. Declarative Data / Rodata Patches (`patches/*.ini`)

For simple constant/table edits in guest memory (`.rodata` / `.data`), enabled mods can place `.ini` patch files under:

```text
$NIER_DATA/mods/<ModName>/patches/<name>.ini
```

Example:
```ini
[patch]
name = Example Data Patch
addr = 0x7106fb1414
expect = 74 00 2e 00
write  = 74 00 2e 00
```

- Every patch validates that `expect` and `write` have the same length, every page is mapped (`plat_mem_read`), and the original bytes match `expect` before writing.
- Mismatches are safely skipped and logged.
- Multiple `[patch]` sections are supported in a single `.ini` file.
- Individual patches can be toggled on/off in `F1` → **Mods** → **PATCHES** (persisted to `$NIER_DATA/disabled_patches.txt`; changes take effect after restarting the game).
- Set `ECHO_PATCHES=0` to disable all declarative patches globally.
- *Note:* Because `echo-recomp` is a static recompiler, memory patches affect guest **data** (constants/tables/strings), not already-compiled C functions. For code hooks, use a Native Plugin (Section 1).

---

## 4. Runtime `UDataTable` CSV Scalar Overrides (`datatables/*.csv`)

Enabled mods can override scalar fields of existing rows in loaded UE5 `UDataTable` assets without LuaJIT by placing a CSV file named after the `UDataTable` object under:

```text
$NIER_DATA/mods/<ModName>/datatables/<DataTableName>.csv
```

Example (`DT_Example.csv`):
```csv
RowName,MaxHP,Attack,CriticalRate,IsBoss
Goblin_01,150,24,0.15,false
Slime_01,80,12,0.05,0
```

- The first column must be the row key (`FName`); remaining column headers match UE5 `FProperty` names on the table's row struct.
- Supported scalar types: `BoolProperty`, `ByteProperty`, `EnumProperty`, `Int8Property`, `Int16Property`, `UInt16Property`, `IntProperty`, `UInt32Property`, `Int64Property`, `UInt64Property`, `FloatProperty`, and `DoubleProperty`.
- Only **existing rows** are modified (no guest heap allocations are performed). Unknown rows, columns, and non-scalar fields are safely skipped.
- Overrides run once automatically after `GUObjectArray` is populated, with zero per-frame overhead when no `datatables/` folder exists in enabled mods.
