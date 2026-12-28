#include "hle.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// The game's data files go past 2 GB, and every read and write offset here is an off_t.
_Static_assert(sizeof(off_t) == 8, "off_t has to be 64 bits (_FILE_OFFSET_BITS=64)");

#define MAX_MODS 64

typedef struct {
    char name[256];
    char root[1024];
    int kind;  /* 0 = LayeredFS, 1 = UE4SS (Lua), 2 = Hybrid (UE4SS + LayeredFS) */
    bool enabled;
} ModEntry;

static pthread_mutex_t g_mods_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_mods_loaded = false;
static char g_mods_dir[1024] = "./mods";
static ModEntry g_mods[MAX_MODS];
static int g_mod_count = 0;

static void get_disabled_mods_path(char *out, size_t n) {
    const char *data = getenv("NIER_DATA");
    if (data && data[0]) {
        snprintf(out, n, "%s/disabled_mods.txt", data);
    } else {
        snprintf(out, n, "./disabled_mods.txt");
    }
}

static bool is_name_in_disabled_file(const char *name) {
    char path[1024];
    get_disabled_mods_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len > 0 && strcmp(line, name) == 0) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

// False for a mod switched off in the F1 menu. By name, so the Lua loader can ask before the mod list is built.
bool echo_fs_mod_name_enabled(const char *name) {
    return !is_name_in_disabled_file(name);
}

static void get_moghub_config_path_locked(char *out, size_t n) {
    snprintf(out, n, "%s/MogHub/config.ini", g_mods_dir);
}

static bool moghub_plugin_enabled_locked(const char *name) {
    char path[1400];
    get_moghub_config_path_locked(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return true;
    char line[512];
    bool in_plugins = false;
    bool enabled = true;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ';' || *p == '#' || *p == '\r' || *p == '\n' || *p == '\0') continue;
        if (*p == '[') {
            in_plugins = (strncasecmp(p, "[Plugins]", 9) == 0);
            continue;
        }
        if (!in_plugins) continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        char *ke = eq;
        while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
        size_t klen = (size_t)(ke - p);
        if (klen == strlen(name) && strncmp(p, name, klen) == 0) {
            char *v = eq + 1;
            while (*v == ' ' || *v == '\t') v++;
            enabled = (atoi(v) != 0);
        }
    }
    fclose(f);
    return enabled;
}

static void moghub_plugin_set_enabled_locked(const char *name, bool enabled) {
    char path[1400];
    get_moghub_config_path_locked(path, sizeof path);
    FILE *f = fopen(path, "rb");
    char *buf = NULL;
    size_t len = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        if (sz > 0 && sz < 1024 * 1024) {
            fseek(f, 0, SEEK_SET);
            buf = malloc((size_t)sz + 1);
            if (buf) {
                len = fread(buf, 1, (size_t)sz, f);
                buf[len] = '\0';
            }
        }
        fclose(f);
    }

    char tmp[1420];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        free(buf);
        return;
    }

    bool saw_plugins = false;
    bool in_plugins = false;
    bool wrote_key = false;
    if (buf) {
        char *cur = buf;
        while (*cur) {
            char *nl = strchr(cur, '\n');
            size_t lsz = nl ? (size_t)(nl - cur + 1) : strlen(cur);
            char line[512];
            size_t csz = lsz < sizeof(line) - 1 ? lsz : sizeof(line) - 1;
            memcpy(line, cur, csz);
            line[csz] = '\0';

            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '[') {
                if (in_plugins && !wrote_key && !enabled) {
                    fprintf(out, "%s = 0\n", name);
                    wrote_key = true;
                }
                in_plugins = (strncasecmp(p, "[Plugins]", 9) == 0);
                if (in_plugins) saw_plugins = true;
                fwrite(cur, 1, lsz, out);
            } else if (in_plugins && *p != ';' && *p != '#') {
                char *eq = strchr(p, '=');
                if (eq) {
                    char *ke = eq;
                    while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
                    size_t klen = (size_t)(ke - p);
                    if (klen == strlen(name) && strncmp(p, name, klen) == 0) {
                        if (!enabled) {
                            fprintf(out, "%s = 0\n", name);
                        }
                        wrote_key = true;
                        cur += lsz;
                        continue;
                    }
                }
                fwrite(cur, 1, lsz, out);
            } else {
                fwrite(cur, 1, lsz, out);
            }
            cur += lsz;
        }
    }
    if (!saw_plugins && !enabled) {
        if (len > 0 && buf && buf[len - 1] != '\n') fputc('\n', out);
        fprintf(out, "\n[Plugins]\n%s = 0\n", name);
    } else if (in_plugins && !wrote_key && !enabled) {
        if (len > 0 && buf && buf[len - 1] != '\n') fputc('\n', out);
        fprintf(out, "%s = 0\n", name);
    }

    free(buf);
    if (fclose(out) == 0) {
        remove(path);
        rename(tmp, path);
    } else {
        remove(tmp);
    }
}

static void save_disabled_mods_locked(void) {
    const char *data = getenv("NIER_DATA");
    if (data && data[0]) mkdir(data, 0755);
    char path[1024];
    get_disabled_mods_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < g_mod_count; i++) {
        // UE4SS Lua mods (kind 1/2) use enabled.txt and MogHub plugins (kind 3) use MogHub/config.ini.
        if (g_mods[i].kind == 0 && !g_mods[i].enabled) {
            fprintf(f, "%s\n", g_mods[i].name);
        }
    }
    fclose(f);
}

static int cmp_mod_entry(const void *a, const void *b) {
    return strcmp(((const ModEntry *)a)->name, ((const ModEntry *)b)->name);
}

static void get_saves_dir(char *out, size_t n) {
    const char *data = getenv("NIER_DATA");
    if (data && data[0]) {
        mkdir(data, 0755);
        snprintf(out, n, "%s/saves", data);
    } else {
        snprintf(out, n, "./saves");
    }
}

static void scan_mods_locked(void) {
    const char *env_dir = getenv("ECHO_MODS_DIR");
    if (env_dir && env_dir[0]) {
        snprintf(g_mods_dir, sizeof g_mods_dir, "%s", env_dir);
    } else {
        const char *data = getenv("NIER_DATA");
        if (data && data[0]) {
            mkdir(data, 0755);
            snprintf(g_mods_dir, sizeof g_mods_dir, "%s/mods", data);
        } else {
            snprintf(g_mods_dir, sizeof g_mods_dir, "./mods");
        }
    }
    mkdir(g_mods_dir, 0755);

    g_mod_count = 0;
    DIR *d = opendir(g_mods_dir);
    if (!d) {
        g_mods_loaded = true;
        return;
    }

    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_mod_count < MAX_MODS) {
        if (de->d_name[0] == '.') continue;
        if (strcasecmp(de->d_name, "shared") == 0) continue;
        char mod_path[1024];
        snprintf(mod_path, sizeof mod_path, "%s/%s", g_mods_dir, de->d_name);
        struct stat st;
        if (stat(mod_path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        ModEntry *m = &g_mods[g_mod_count++];
        snprintf(m->name, sizeof m->name, "%s", de->d_name);

        char romfs_sub[1200];
        snprintf(romfs_sub, sizeof romfs_sub, "%s/romfs", mod_path);
        struct stat rst;
        bool has_romfs = (stat(romfs_sub, &rst) == 0 && S_ISDIR(rst.st_mode));
        if (has_romfs) {
            snprintf(m->root, sizeof m->root, "%s", romfs_sub);
        } else {
            snprintf(m->root, sizeof m->root, "%s", mod_path);
        }

        char lua_sub[1200];
        struct stat lst;
        snprintf(lua_sub, sizeof lua_sub, "%s/Scripts/main.lua", mod_path);
        bool has_lua = (stat(lua_sub, &lst) == 0 && S_ISREG(lst.st_mode));
        if (!has_lua) {
            snprintf(lua_sub, sizeof lua_sub, "%s/scripts/main.lua", mod_path);
            has_lua = (stat(lua_sub, &lst) == 0 && S_ISREG(lst.st_mode));
        }

        char moghub_sub[1200];
        struct stat mst;
        snprintf(moghub_sub, sizeof moghub_sub, "%s/moghub.lua", mod_path);
        bool has_moghub = (stat(moghub_sub, &mst) == 0 && S_ISREG(mst.st_mode));

        if (has_lua && has_romfs) {
            m->kind = 2;
        } else if (has_lua) {
            m->kind = 1;
        } else if (has_moghub) {
            m->kind = 3;
        } else {
            m->kind = 0;
        }
        if (m->kind == 1 || m->kind == 2) {
            char enabled_path[1200];
            struct stat est;
            snprintf(enabled_path, sizeof enabled_path, "%s/enabled.txt", mod_path);
            m->enabled = (stat(enabled_path, &est) == 0);
        } else if (m->kind == 3) {
            m->enabled = moghub_plugin_enabled_locked(m->name);
        } else {
            m->enabled = !is_name_in_disabled_file(m->name);
        }
    }
    closedir(d);

    if (g_mod_count > 1) {
        qsort(g_mods, (size_t)g_mod_count, sizeof(ModEntry), cmp_mod_entry);
    }
    for (int i = 0; i < g_mod_count; i++) {
        const char *kstr = (g_mods[i].kind == 2) ? "hybrid" : (g_mods[i].kind == 1) ? "ue4ss" : "layeredfs";
        LOG("[fs] mod[%d] '%s' [%s] (%s) -> %s\n",
            i, g_mods[i].name, kstr, g_mods[i].enabled ? "enabled" : "disabled", g_mods[i].root);
    }
    g_mods_loaded = true;
}

static void ensure_mods_loaded(void) {
    pthread_mutex_lock(&g_mods_mu);
    if (!g_mods_loaded) scan_mods_locked();
    pthread_mutex_unlock(&g_mods_mu);
}

const char *echo_fs_mods_dir(void) {
    ensure_mods_loaded();
    return g_mods_dir;
}

int echo_fs_mod_count(void) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    int n = g_mod_count;
    pthread_mutex_unlock(&g_mods_mu);
    return n;
}

const char *echo_fs_mod_name(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    const char *name = (index >= 0 && index < g_mod_count) ? g_mods[index].name : "";
    pthread_mutex_unlock(&g_mods_mu);
    return name;
}

bool echo_fs_mod_enabled(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    bool en = false;
    if (index >= 0 && index < g_mod_count) {
        if (g_mods[index].kind == 1 || g_mods[index].kind == 2) {
            char enabled_path[1400];
            struct stat est;
            snprintf(enabled_path, sizeof enabled_path, "%s/%s/enabled.txt", g_mods_dir, g_mods[index].name);
            en = (stat(enabled_path, &est) == 0);
            g_mods[index].enabled = en;
        } else if (g_mods[index].kind == 3) {
            en = moghub_plugin_enabled_locked(g_mods[index].name);
            g_mods[index].enabled = en;
        } else {
            en = g_mods[index].enabled;
        }
    }
    pthread_mutex_unlock(&g_mods_mu);
    return en;
}

int echo_fs_mod_kind(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    int k = (index >= 0 && index < g_mod_count) ? g_mods[index].kind : 0;
    pthread_mutex_unlock(&g_mods_mu);
    return k;
}

static void sync_ue4ss_enabled_file_locked(const ModEntry *m) {
    if (m->kind != 1 && m->kind != 2) return;
    char path[1400];
    snprintf(path, sizeof path, "%s/%s/enabled.txt", g_mods_dir, m->name);
    if (m->enabled) {
        FILE *f = fopen(path, "wb");
        if (f) fclose(f);
    } else {
        remove(path);
    }
}

void echo_fs_mod_set_enabled(int index, bool enabled) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    if (index >= 0 && index < g_mod_count) {
        g_mods[index].enabled = enabled;
        if (g_mods[index].kind == 3) {
            moghub_plugin_set_enabled_locked(g_mods[index].name, enabled);
        } else {
            save_disabled_mods_locked();
            sync_ue4ss_enabled_file_locked(&g_mods[index]);
        }
        LOG("[fs] mod '%s' %s\n", g_mods[index].name, enabled ? "enabled" : "disabled");
    }
    pthread_mutex_unlock(&g_mods_mu);
}

static bool g_hotkeys_loaded = false;

void echo_fs_reload_mods(void) {
    pthread_mutex_lock(&g_mods_mu);
    scan_mods_locked();
    g_hotkeys_loaded = false;
    pthread_mutex_unlock(&g_mods_mu);
}

/* ---------- MogHub plugin hotkeys (*Key entries in <mod>/config.ini) ---------- */
#define MAX_MOD_HOTKEYS 128

typedef struct {
    char mod[128];
    char path[1400];
    char section[64];
    char key[64];
    char value[64];
} ModHotkey;

static ModHotkey g_hotkeys[MAX_MOD_HOTKEYS];
static int g_hotkey_count = 0;

static bool ends_with_Key(const char *s, size_t len) {
    return len > 3 && s[len - 3] == 'K' && s[len - 2] == 'e' && s[len - 1] == 'y';
}

static void trim_in_place(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static void scan_hotkeys_locked(void) {
    g_hotkey_count = 0;
    g_hotkeys_loaded = true;
    for (int i = 0; i < g_mod_count && g_hotkey_count < MAX_MOD_HOTKEYS; i++) {
        if (g_mods[i].kind != 3) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s/config.ini", g_mods_dir, g_mods[i].name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;

        char line[512];
        char section[64] = "";
        while (fgets(line, sizeof line, f) && g_hotkey_count < MAX_MOD_HOTKEYS) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == ';' || *p == '#' || *p == '\r' || *p == '\n' || *p == '\0') continue;
            if (*p == '[') {
                char *rb = strchr(p + 1, ']');
                if (rb) {
                    size_t slen = (size_t)(rb - (p + 1));
                    if (slen >= sizeof(section)) slen = sizeof(section) - 1;
                    memcpy(section, p + 1, slen);
                    section[slen] = '\0';
                    trim_in_place(section);
                }
                continue;
            }
            char *eq = strchr(p, '=');
            if (!eq) continue;
            char *ke = eq;
            while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
            size_t klen = (size_t)(ke - p);
            if (!ends_with_Key(p, klen) || klen >= sizeof(g_hotkeys[0].key)) continue;

            ModHotkey *hk = &g_hotkeys[g_hotkey_count++];
            snprintf(hk->mod, sizeof hk->mod, "%s", g_mods[i].name);
            snprintf(hk->path, sizeof hk->path, "%s", path);
            snprintf(hk->section, sizeof hk->section, "%s", section);
            memcpy(hk->key, p, klen);
            hk->key[klen] = '\0';
            snprintf(hk->value, sizeof hk->value, "%s", eq + 1);
            trim_in_place(hk->value);
        }
        fclose(f);
    }
}

static void write_hotkey_ini_locked(const ModHotkey *hk, const char *new_val) {
    FILE *f = fopen(hk->path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz >= 1024 * 1024) {
        fclose(f);
        return;
    }
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return;
    }
    size_t len = fread(buf, 1, (size_t)sz, f);
    buf[len] = '\0';
    fclose(f);

    char tmp[1420];
    snprintf(tmp, sizeof tmp, "%s.tmp", hk->path);
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        free(buf);
        return;
    }

    char cur_sec[64] = "";
    bool replaced = false;
    char *cur = buf;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        size_t lsz = nl ? (size_t)(nl - cur + 1) : strlen(cur);
        char line[512];
        size_t csz = lsz < sizeof(line) - 1 ? lsz : sizeof(line) - 1;
        memcpy(line, cur, csz);
        line[csz] = '\0';

        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '[') {
            char *rb = strchr(p + 1, ']');
            if (rb) {
                size_t slen = (size_t)(rb - (p + 1));
                if (slen >= sizeof(cur_sec)) slen = sizeof(cur_sec) - 1;
                memcpy(cur_sec, p + 1, slen);
                cur_sec[slen] = '\0';
                trim_in_place(cur_sec);
            }
            fwrite(cur, 1, lsz, out);
        } else if (!replaced && strcasecmp(cur_sec, hk->section) == 0 && *p != ';' && *p != '#') {
            char *eq = strchr(p, '=');
            if (eq) {
                char *ke = eq;
                while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
                size_t klen = (size_t)(ke - p);
                if (klen == strlen(hk->key) && strncmp(p, hk->key, klen) == 0) {
                    bool has_crlf = (lsz >= 2 && cur[lsz - 2] == '\r' && cur[lsz - 1] == '\n');
                    bool has_lf = (lsz >= 1 && cur[lsz - 1] == '\n');
                    fprintf(out, "%s = %s%s", hk->key, new_val, has_crlf ? "\r\n" : (has_lf ? "\n" : ""));
                    replaced = true;
                } else {
                    fwrite(cur, 1, lsz, out);
                }
            } else {
                fwrite(cur, 1, lsz, out);
            }
        } else {
            fwrite(cur, 1, lsz, out);
        }
        if (!nl) break;
        cur = nl + 1;
    }

    fclose(out);
    free(buf);
    if (replaced) {
        if (rename(tmp, hk->path) != 0) {
            remove(hk->path);
            rename(tmp, hk->path);
        }
    } else {
        remove(tmp);
    }
}

void echo_fs_hotkeys_reload(void) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    scan_hotkeys_locked();
    pthread_mutex_unlock(&g_mods_mu);
}

int echo_fs_hotkey_count(void) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    if (!g_hotkeys_loaded) scan_hotkeys_locked();
    int n = g_hotkey_count;
    pthread_mutex_unlock(&g_mods_mu);
    return n;
}

const char *echo_fs_hotkey_mod(int index) {
    pthread_mutex_lock(&g_mods_mu);
    const char *s = (index >= 0 && index < g_hotkey_count) ? g_hotkeys[index].mod : "";
    pthread_mutex_unlock(&g_mods_mu);
    return s;
}

const char *echo_fs_hotkey_section(int index) {
    pthread_mutex_lock(&g_mods_mu);
    const char *s = (index >= 0 && index < g_hotkey_count) ? g_hotkeys[index].section : "";
    pthread_mutex_unlock(&g_mods_mu);
    return s;
}

const char *echo_fs_hotkey_key(int index) {
    pthread_mutex_lock(&g_mods_mu);
    const char *s = (index >= 0 && index < g_hotkey_count) ? g_hotkeys[index].key : "";
    pthread_mutex_unlock(&g_mods_mu);
    return s;
}

const char *echo_fs_hotkey_value(int index) {
    pthread_mutex_lock(&g_mods_mu);
    const char *s = (index >= 0 && index < g_hotkey_count) ? g_hotkeys[index].value : "";
    pthread_mutex_unlock(&g_mods_mu);
    return s;
}

void echo_fs_hotkey_set(int index, const char *value) {
    if (!value) value = "NONE";
    pthread_mutex_lock(&g_mods_mu);
    if (index >= 0 && index < g_hotkey_count) {
        write_hotkey_ini_locked(&g_hotkeys[index], value);
        snprintf(g_hotkeys[index].value, sizeof g_hotkeys[index].value, "%s", value);
        LOG("[fs] hotkey %s:%s = %s\n", g_hotkeys[index].mod, g_hotkeys[index].key, value);
    }
    pthread_mutex_unlock(&g_mods_mu);
}

static bool is_rom_path(const char *guest_path, const char **out_rel) {
    const char *colon = strchr(guest_path, ':');
    const char *rel = colon ? colon + 1 : guest_path;
    while (*rel == '/') rel++;
    if (out_rel) *out_rel = rel;
    return (colon && strncmp(guest_path, "rom", 3) == 0);
}

static void join_rel(char *out, size_t n, const char *root, const char *rel) {
    if (rel && rel[0]) {
        snprintf(out, n, "%s/%s", root, rel);
    } else {
        snprintf(out, n, "%s", root);
    }
}

static bool is_ue4ss_mod_host_path(const char *rel) {
    if (!rel || !rel[0] || strstr(rel, "..") != NULL) return false;
    return strstr(rel, "ue4ss/Mods/") != NULL || strstr(rel, "/mods/") != NULL ||
           strncmp(rel, "mods/", 5) == 0;
}

static bool resolve_rom_path(const char *rel, char *out, size_t n, const char **out_mod) {
    /* Allow UE4SS Lua mods (e.g. ImportFileAsTexture2D) to read host files inside mods/ or ue4ss/Mods/. */
    if (is_ue4ss_mod_host_path(rel)) {
        char abs_cand[1024];
#ifdef _WIN32
        bool is_abs = (rel[0] == '/' || rel[0] == '\\' ||
                       (((rel[0] >= 'A' && rel[0] <= 'Z') || (rel[0] >= 'a' && rel[0] <= 'z')) && rel[1] == ':'));
#else
        bool is_abs = (rel[0] == '/');
#endif
        if (is_abs) snprintf(abs_cand, sizeof abs_cand, "%s", rel);
        else snprintf(abs_cand, sizeof abs_cand, "/%s", rel);
        struct stat st;
        if (stat(abs_cand, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(out, n, "%s", abs_cand);
            if (out_mod) *out_mod = "ue4ss";
            return true;
        }
    }

    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    const char *paks_prefix = "FFRS/Content/Paks/";
    bool is_paks = (rel && strncmp(rel, paks_prefix, strlen(paks_prefix)) == 0);
    const char *paks_rel = is_paks ? (rel + strlen(paks_prefix)) : NULL;
    for (int i = g_mod_count - 1; i >= 0; i--) {
        if (!g_mods[i].enabled) continue;
        char candidate[1024];
        join_rel(candidate, sizeof candidate, g_mods[i].root, rel);
        struct stat st;
        if (stat(candidate, &st) == 0) {
            snprintf(out, n, "%s", candidate);
            if (out_mod) *out_mod = g_mods[i].name;
            pthread_mutex_unlock(&g_mods_mu);
            return true;
        }
        /* Also map unified PC mod layouts: <mod>/Paks/~mods/<file> and <mod>/Paks/<file> */
        if (is_paks && paks_rel && paks_rel[0]) {
            const char *alt_subs[2] = { "Paks/~mods", "Paks" };
            for (int a = 0; a < 2; a++) {
                snprintf(candidate, sizeof candidate, "%s/%s/%s", g_mods[i].root, alt_subs[a], paks_rel);
                if (stat(candidate, &st) == 0) {
                    snprintf(out, n, "%s", candidate);
                    if (out_mod) *out_mod = g_mods[i].name;
                    pthread_mutex_unlock(&g_mods_mu);
                    return true;
                }
            }
        }
    }
    pthread_mutex_unlock(&g_mods_mu);

    char base[1024];
    snprintf(base, sizeof base, "%s/romfs", g_game_dir);
    join_rel(out, n, base, rel);
    if (out_mod) *out_mod = NULL;
    struct stat st;
    return stat(out, &st) == 0;
}

#define MAX_DLC 64

typedef struct {
    int index;
    char root[1024];
} DlcEntry;

typedef struct {
    char name[32];
    char root[1024];
} DlcMount;

static pthread_mutex_t g_dlc_mu = PTHREAD_MUTEX_INITIALIZER;
static DlcMount g_dlc_mounts[16];

// A DLC is a folder named with its number in dlc/, next to exefs and romfs or in the data folder (where the ones taken
// out of a .nup go). The game's own folder wins when both have the same number. Sorted by number.
static int scan_dlc(DlcEntry *out, int max) {
    const char *data = getenv("NIER_DATA");
    const char *parents[2] = {g_game_dir, data && data[0] ? data : "."};
    int count = 0;
    for (int p = 0; p < 2; p++) {
        char dlc_dir[1024];
        snprintf(dlc_dir, sizeof dlc_dir, "%s/dlc", parents[p]);
        DIR *d = opendir(dlc_dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            const char *name = e->d_name;
            size_t digits = strspn(name, "0123456789");
            if (digits == 0 || digits > 4 || name[digits] || name[0] == '0') continue;
            int index = atoi(name);
            if (index > 2047) continue;
            DlcEntry found = {.index = index};
            snprintf(found.root, sizeof found.root, "%s/%s", dlc_dir, name);
            struct stat st;
            if (stat(found.root, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            int at = 0;
            while (at < count && out[at].index < index) at++;
            if ((at < count && out[at].index == index) || count >= max) continue;
            memmove(&out[at + 1], &out[at], (size_t)(count - at) * sizeof out[0]);
            out[at] = found;
            count++;
        }
        closedir(d);
    }
    return count;
}

// "aoc0:/x" to the folder MountAddOnContent tied to aoc0. False if the name isn't a mounted DLC.
static bool resolve_dlc_path(const char *guest_path, char *out, size_t n) {
    const char *colon = strchr(guest_path, ':');
    if (!colon) return false;
    size_t len = (size_t)(colon - guest_path);
    const char *rel = colon + 1;
    while (*rel == '/') rel++;
    bool found = false;
    pthread_mutex_lock(&g_dlc_mu);
    for (size_t i = 0; i < sizeof g_dlc_mounts / sizeof g_dlc_mounts[0] && !found; i++) {
        const DlcMount *m = &g_dlc_mounts[i];
        if (!m->name[0] || strlen(m->name) != len || strncmp(m->name, guest_path, len) != 0) continue;
        found = true;
        if (out) {
            // With ".." in it the path becomes one that never exists, so nothing outside the DLC's folder is read
            if (strstr(rel, "..")) out[0] = '\0';
            else join_rel(out, n, m->root, rel);
        }
    }
    pthread_mutex_unlock(&g_dlc_mu);
    return found;
}

static void map_fs_path(const char *guest_path, char *out, size_t n) {
    const char *rel = NULL;
    if (is_rom_path(guest_path, &rel)) {
        resolve_rom_path(rel, out, n, NULL);
    } else if (!resolve_dlc_path(guest_path, out, n)) {
        char saves_dir[1024];
        get_saves_dir(saves_dir, sizeof saves_dir);
        snprintf(out, n, "%s/%s", saves_dir, rel);
    }
}

HLE_FUNC("_ZN2nn2fs17QueryMountRomSizeEPm", hle_fs_query_rom_size) {
    ST64(c->x[0], 0);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8MountRomEPKcPvm", hle_fs_mount_rom) {
    LOG("[fs] MountRom(%s)\n", (const char *)(uintptr_t)c->x[0]);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs13UnmountMountEPKc", hle_fs_unmount_mount) { (void)c; }
HLE_FUNC("_ZN2nn2fs7UnmountEPKc", hle_fs_unmount) {
    const char *name = (const char *)(uintptr_t)c->x[0];
    if (!name) return;
    pthread_mutex_lock(&g_dlc_mu);
    for (size_t i = 0; i < sizeof g_dlc_mounts / sizeof g_dlc_mounts[0]; i++) {
        if (strcmp(g_dlc_mounts[i].name, name) == 0) g_dlc_mounts[i].name[0] = '\0';
    }
    pthread_mutex_unlock(&g_dlc_mu);
}

HLE_FUNC("_ZN2nn3aoc17CountAddOnContentEv", hle_aoc_count) {
    DlcEntry found[MAX_DLC];
    c->x[0] = (uint64_t)scan_dlc(found, MAX_DLC);
}

HLE_FUNC("_ZN2nn3aoc16ListAddOnContentEPiii", hle_aoc_list) {
    int32_t *out = (int32_t *)(uintptr_t)c->x[0];
    int offset = (int)c->x[1], wanted = (int)c->x[2], filled = 0;
    DlcEntry found[MAX_DLC];
    int count = scan_dlc(found, MAX_DLC);
    for (int i = offset < 0 ? 0 : offset; out && i < count && filled < wanted; i++) out[filled++] = found[i].index;
    LOG("[fs] ListAddOnContent -> %d of %d DLC\n", filled, count);
    c->x[0] = (uint64_t)filled;
}

HLE_FUNC("_ZN2nn2fs31QueryMountAddOnContentCacheSizeEPmi", hle_fs_query_aoc_cache) {
    ST64(c->x[0], 0x4000);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs17MountAddOnContentEPKciPvm", hle_fs_mount_aoc) {
    const char *name = (const char *)(uintptr_t)c->x[0];
    int index = (int)c->x[1];
    DlcEntry found[MAX_DLC];
    int count = scan_dlc(found, MAX_DLC);
    const DlcEntry *dlc = NULL;
    for (int i = 0; i < count; i++) {
        if (found[i].index == index) dlc = &found[i];
    }
    DlcMount *slot = NULL;
    pthread_mutex_lock(&g_dlc_mu);
    for (size_t i = 0; dlc && name && i < sizeof g_dlc_mounts / sizeof g_dlc_mounts[0]; i++) {
        DlcMount *m = &g_dlc_mounts[i];
        if (strcmp(m->name, name) == 0) {
            slot = m;
            break;
        }
        if (!m->name[0] && !slot) slot = m;
    }
    if (slot && strlen(name) < sizeof slot->name) {
        snprintf(slot->name, sizeof slot->name, "%s", name);
        snprintf(slot->root, sizeof slot->root, "%s", dlc->root);
    } else {
        slot = NULL;
    }
    pthread_mutex_unlock(&g_dlc_mu);
    LOG("[fs] MountAddOnContent(%s, DLC %d) -> %s\n", name ? name : "(null)", index, slot ? dlc->root : "NOT FOUND");
    c->x[0] = slot ? RES_OK : MAKE_RESULT(2, 1002);  // TargetNotFound
}
HLE_FUNC("_ZN2nn2fs6CommitEPKc", hle_fs_commit) { c->x[0] = RES_OK; }
HLE_FUNC("_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE", hle_fs_ensure_save) {
    char saves_dir[1024];
    get_saves_dir(saves_dir, sizeof saves_dir);
    mkdir(saves_dir, 0755);
    c->x[0] = RES_OK;
}
static bool dir_has_files(const char *path, int depth) {
    if (depth > 8) return false;
    DIR *d = opendir(path);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && !found) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[1024];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) found = true;
        else if (S_ISDIR(st.st_mode)) found = dir_has_files(child, depth + 1);
    }
    closedir(d);
    return found;
}

static bool copy_file_bytes(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return false;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (fclose(out) != 0) ok = false;
    fclose(in);
    return ok;
}

static int copy_dir_recursive(const char *src, const char *dst, int depth) {
    if (depth > 8) return 0;
    DIR *d = opendir(src);
    if (!d) return 0;
    mkdir(dst, 0755);
    int copied = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sp[1024], dp[1024];
        snprintf(sp, sizeof sp, "%s/%s", src, e->d_name);
        snprintf(dp, sizeof dp, "%s/%s", dst, e->d_name);
        struct stat st;
        if (stat(sp, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            copied += copy_dir_recursive(sp, dp, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (copy_file_bytes(sp, dp)) copied++;
        }
    }
    closedir(d);
    return copied;
}

static void remove_dir_recursive(const char *path, int depth) {
    if (depth > 8) return;
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[1024];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) remove_dir_recursive(child, depth + 1);
        else unlink(child);
    }
    closedir(d);
    rmdir(path);
}

static int cmp_backup_name(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void backup_saves_once(const char *saves_dir) {
    static int g_backed_up = 0;
    if (__atomic_test_and_set(&g_backed_up, __ATOMIC_SEQ_CST)) return;
    const char *env = getenv("ECHO_NO_SAVE_BACKUP");
    if (env && env[0] == '1') return;
    if (!dir_has_files(saves_dir, 0)) return;

    char root[1024];
    const char *data = getenv("NIER_DATA");
    if (data && data[0]) snprintf(root, sizeof root, "%s/saves_backup", data);
    else snprintf(root, sizeof root, "./saves_backup");
    mkdir(root, 0755);

    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char stamp[32];
    if (!tm || strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", tm) == 0) return;

    char dst[1100];
    snprintf(dst, sizeof dst, "%s/%s", root, stamp);
    int n = copy_dir_recursive(saves_dir, dst, 0);
    if (n > 0) {
        LOG("[fs] save backup created: %s (%d files)\n", dst, n);
    }

    // Keep only the 5 most recent backups
    DIR *d = opendir(root);
    if (!d) return;
    char names[64][32];
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && count < 64) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (strlen(e->d_name) == 15 && e->d_name[8] == '_') {
            snprintf(names[count++], sizeof names[0], "%s", e->d_name);
        }
    }
    closedir(d);
    if (count > 5) {
        qsort(names, (size_t)count, sizeof names[0], cmp_backup_name);
        for (int i = 0; i < count - 5; i++) {
            char old_dir[1100];
            snprintf(old_dir, sizeof old_dir, "%s/%s", root, names[i]);
            remove_dir_recursive(old_dir, 0);
        }
    }
}

HLE_FUNC("_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE", hle_fs_mount_save) {
    char saves_dir[1024];
    get_saves_dir(saves_dir, sizeof saves_dir);
    mkdir(saves_dir, 0755);
    backup_saves_once(saves_dir);
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn2fs15GetSaveDataSizeEPlS1_RKNS_7account3UidE", hle_fs_save_size) {
    if (c->x[0]) ST64(c->x[0], 64ull << 20);
    if (c->x[1]) ST64(c->x[1], 16ull << 20);
    c->x[0] = RES_OK;
}

// nn::account stubs
HLE_FUNC("_ZN2nn7account10InitializeEv", hle_acc_init) { (void)c; }
HLE_FUNC("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", hle_acc_try_open) {
    if (c->x[0]) {
        ST64(c->x[0], 1ull);
        ST64(c->x[0] + 8, 0ull);
    }
    c->x[0] = 1; // bool true
}
HLE_FUNC("_ZN2nn7account12PopOpenUsersEPiPNS0_10UserHandleEi", hle_acc_pop_users) {
    if (c->x[0]) ST32(c->x[0], 1);
    if (c->x[1] && c->x[2] > 0) {
        ST64(c->x[1], 1ull);
        ST64(c->x[1] + 8, 0ull);
    }
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", hle_acc_get_uid) {
    if (c->x[0]) {
        ST64(c->x[0], 0x1122334455667788ull);
        ST64(c->x[0] + 8, 0x99aabbccddeeff01ull);
    }
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn7account9CloseUserERKNS0_10UserHandleE", hle_acc_close) { (void)c; }
HLE_FUNC("_ZN2nn7account13PushOpenUsersEv", hle_acc_push_users) { (void)c; }

HLE_FUNC("_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", hle_fs_get_entry_type) {
    uint32_t *out_type = (uint32_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    char host[1024];
    map_fs_path(path, host, sizeof host);
    struct stat st;
    if (stat(host, &st) != 0) {
        LOG("[fs] GetEntryType(%s) -> NOT FOUND (%s)\n", path, host);
        c->x[0] = MAKE_RESULT(2, 1); // PathNotFound
        return;
    }
    *out_type = S_ISDIR(st.st_mode) ? 0 : 1; // 0=Directory, 1=File
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci", hle_fs_open_file) {
    uint64_t *handle_out = (uint64_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    int mode = (int)c->x[2];
    const char *rel = NULL;
    const char *mod_name = NULL;
    char host[1024];
    if (is_rom_path(path, &rel)) {
        resolve_rom_path(rel, host, sizeof host, &mod_name);
    } else {
        map_fs_path(path, host, sizeof host);
    }
    if ((mode & 2) && resolve_dlc_path(path, NULL, 0)) {
        LOG("[fs] OpenFile(%s, mode=%d) -> a DLC is read only\n", path, mode);
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    const char *fmode = (mode & 2) ? ((mode & 1) ? "r+b" : "wb") : "rb";
    FILE *f = fopen(host, fmode);
    if (!f && (mode & 2)) f = fopen(host, "w+b");
    if (!f) {
        LOG("[fs] OpenFile(%s, mode=%d) -> NOT FOUND (%s)\n", path, mode, host);
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    if (mod_name) {
        LOG("[fs] OpenFile(%s) -> ok [mod: %s]\n", path, mod_name);
    } else {
        LOG("[fs] OpenFile(%s) -> ok\n", path);
    }
    *handle_out = (uint64_t)(uintptr_t)f;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9CloseFileENS0_10FileHandleE", hle_fs_close_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    if (f) fclose(f);
}

HLE_FUNC("_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE", hle_fs_get_file_size) {
    int64_t *out_sz = (int64_t *)(uintptr_t)c->x[0];
    FILE *f = (FILE *)(uintptr_t)c->x[1];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    off_t cur = ftello(f);
    fseeko(f, 0, SEEK_END);
    *out_sz = (int64_t)ftello(f);
    fseeko(f, cur, SEEK_SET);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm", hle_fs_read_file_3) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t off = (int64_t)c->x[1];
    void *dst = (void *)(uintptr_t)c->x[2];
    size_t sz = (size_t)c->x[3];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    fseeko(f, (off_t)off, SEEK_SET);
    (void)fread(dst, 1, sz, f);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm", hle_fs_read_file_4) {
    uint64_t *out_read = (uint64_t *)(uintptr_t)c->x[0];
    FILE *f = (FILE *)(uintptr_t)c->x[1];
    int64_t off = (int64_t)c->x[2];
    void *dst = (void *)(uintptr_t)c->x[3];
    size_t sz = (size_t)c->x[4];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    fseeko(f, (off_t)off, SEEK_SET);
    *out_read = (uint64_t)fread(dst, 1, sz, f);
    c->x[0] = RES_OK;
}

typedef struct {
    char name[769];
    char reserved0[3];
    int8_t type;
    char reserved1[3];
    int64_t size;
} NnFsDirectoryEntry;

typedef struct {
    DIR *dir;
    char base[1024];
    int mode;
    /* Merged directory listing for rom: paths (base + enabled mods) */
    bool merged;
    NnFsDirectoryEntry *entries;
    int64_t count;
    int64_t cap;
    int64_t pos;
} OpenDir;

static void merged_dir_add_layer(OpenDir *od, const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", dir_path, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && !(od->mode & 1)) || (!is_dir && !(od->mode & 2))) continue;

        /* Deduplicate by name; later layers (mods) override earlier ones */
        int64_t found = -1;
        for (int64_t i = 0; i < od->count; i++) {
            if (strcmp(od->entries[i].name, de->d_name) == 0) {
                found = i;
                break;
            }
        }
        NnFsDirectoryEntry *ent;
        if (found >= 0) {
            ent = &od->entries[found];
        } else {
            if (od->count >= od->cap) {
                int64_t new_cap = od->cap ? od->cap * 2 : 64;
                NnFsDirectoryEntry *nb = realloc(od->entries, (size_t)new_cap * sizeof(NnFsDirectoryEntry));
                if (!nb) continue;
                od->entries = nb;
                od->cap = new_cap;
            }
            ent = &od->entries[od->count++];
        }
        memset(ent, 0, sizeof *ent);
        snprintf(ent->name, sizeof ent->name, "%s", de->d_name);
        ent->type = is_dir ? 0 : 1;
        ent->size = is_dir ? 0 : (int64_t)st.st_size;
    }
    closedir(d);
}

HLE_FUNC("_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci", hle_fs_open_dir) {
    uint64_t *handle_out = (uint64_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    int mode = (int)c->x[2];
    const char *rel = NULL;

    if (is_rom_path(path, &rel)) {
        ensure_mods_loaded();
        bool any_exists = false;
        char base_root[1024];
        char base_dir[1024];
        snprintf(base_root, sizeof base_root, "%s/romfs", g_game_dir);
        join_rel(base_dir, sizeof base_dir, base_root, rel);
        struct stat st;
        if (stat(base_dir, &st) == 0 && S_ISDIR(st.st_mode)) any_exists = true;

        OpenDir *od = calloc(1, sizeof *od);
        od->merged = true;
        od->mode = mode;

        if (any_exists) merged_dir_add_layer(od, base_dir);

        pthread_mutex_lock(&g_mods_mu);
        bool is_paks_dir = (rel && (strcmp(rel, "FFRS/Content/Paks") == 0 || strcmp(rel, "FFRS/Content/Paks/") == 0));
        for (int i = 0; i < g_mod_count; i++) {
            if (!g_mods[i].enabled) continue;
            char mdir[1024];
            join_rel(mdir, sizeof mdir, g_mods[i].root, rel);
            if (stat(mdir, &st) == 0 && S_ISDIR(st.st_mode)) {
                any_exists = true;
                merged_dir_add_layer(od, mdir);
            }
            if (is_paks_dir) {
                const char *alt_subs[2] = { "Paks", "Paks/~mods" };
                for (int a = 0; a < 2; a++) {
                    snprintf(mdir, sizeof mdir, "%s/%s", g_mods[i].root, alt_subs[a]);
                    if (stat(mdir, &st) == 0 && S_ISDIR(st.st_mode)) {
                        any_exists = true;
                        merged_dir_add_layer(od, mdir);
                    }
                }
            }
        }
        pthread_mutex_unlock(&g_mods_mu);

        if (!any_exists) {
            free(od->entries);
            free(od);
            LOG("[fs] OpenDirectory(%s) -> NOT FOUND (%s)\n", path, base_dir);
            c->x[0] = MAKE_RESULT(2, 1);
            return;
        }
        LOG("[fs] OpenDirectory(%s) -> ok (%lld entries)\n", path, (long long)od->count);
        *handle_out = (uint64_t)(uintptr_t)od;
        c->x[0] = RES_OK;
        return;
    }

    char host[1024];
    map_fs_path(path, host, sizeof host);
    DIR *d = opendir(host);
    if (!d) {
        LOG("[fs] OpenDirectory(%s) -> NOT FOUND (%s)\n", path, host);
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    LOG("[fs] OpenDirectory(%s) -> ok\n", path);
    OpenDir *od = calloc(1, sizeof *od);
    od->dir = d;
    snprintf(od->base, sizeof od->base, "%s", host);
    od->mode = mode;
    *handle_out = (uint64_t)(uintptr_t)od;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE", hle_fs_close_dir) {
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[0];
    if (od) {
        if (od->dir) closedir(od->dir);
        free(od->entries);
        free(od);
    }
}

HLE_FUNC("_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", hle_fs_dir_count) {
    int64_t *out = (int64_t *)(uintptr_t)c->x[0];
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[1];
    if (!od) { *out = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    if (od->merged) {
        *out = od->count;
        c->x[0] = RES_OK;
        return;
    }
    if (!od->dir) { *out = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    long pos = telldir(od->dir);
    rewinddir(od->dir);
    int64_t cnt = 0;
    struct dirent *de;
    while ((de = readdir(od->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", od->base, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && (od->mode & 1)) || (!is_dir && (od->mode & 2))) cnt++;
    }
    seekdir(od->dir, pos);
    *out = cnt;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", hle_fs_read_dir) {
    int64_t *out_cnt = (int64_t *)(uintptr_t)c->x[0];
    NnFsDirectoryEntry *entries = (NnFsDirectoryEntry *)(uintptr_t)c->x[1];
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[2];
    int64_t max_entries = (int64_t)c->x[3];
    if (!od) { *out_cnt = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    if (od->merged) {
        int64_t n = 0;
        while (n < max_entries && od->pos < od->count) {
            entries[n++] = od->entries[od->pos++];
        }
        *out_cnt = n;
        c->x[0] = RES_OK;
        return;
    }
    if (!od->dir) { *out_cnt = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    int64_t n = 0;
    struct dirent *de;
    while (n < max_entries && (de = readdir(od->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", od->base, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && !(od->mode & 1)) || (!is_dir && !(od->mode & 2))) continue;
        memset(&entries[n], 0, sizeof entries[n]);
        snprintf(entries[n].name, sizeof entries[n].name, "%s", de->d_name);
        entries[n].type = is_dir ? 0 : 1;
        entries[n].size = is_dir ? 0 : (int64_t)st.st_size;
        n++;
    }
    *out_cnt = n;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs10CreateFileEPKcl", hle_fs_create_file) {
    const char *path = (const char *)(uintptr_t)c->x[0];
    int64_t size = (int64_t)c->x[1];
    char host[1024];
    map_fs_path(path, host, sizeof host);
    FILE *f = resolve_dlc_path(path, NULL, 0) ? NULL : fopen(host, "wb");
    if (!f) {
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    if (size > 0) {
        if (ftruncate(fileno(f), (off_t)size) != 0) {}
    }
    fclose(f);
    LOG("[fs] CreateFile(%s, %lld) -> ok\n", path, (long long)size);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs11SetFileSizeENS0_10FileHandleEl", hle_fs_set_file_size) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t size = (int64_t)c->x[1];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    fflush(f);
    if (ftruncate(fileno(f), (off_t)size) != 0) {}
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", hle_fs_write_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t offset = (int64_t)c->x[1];
    const void *buf = (const void *)(uintptr_t)c->x[2];
    size_t size = (size_t)c->x[3];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    fseeko(f, (off_t)offset, SEEK_SET);
    if (size > 0 && buf) fwrite(buf, 1, size, f);
    fflush(f);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9FlushFileENS0_10FileHandleE", hle_fs_flush_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    if (f) fflush(f);
    c->x[0] = RES_OK;
}
