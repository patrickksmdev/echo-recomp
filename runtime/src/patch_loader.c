#include "patch_loader.h"
#include "plat.h"
#include "rt.h"

#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_PATCH_BYTES 256
#define MAX_PATCH_RECORDS 256
#define MAX_DISABLED_PATCHES 256

extern const char *echo_fs_mods_dir(void);
extern bool echo_fs_mod_name_enabled(const char *name);

typedef struct {
    char key[384];
    char mod_name[128];
    char file_name[128];
    char name[128];
    int status;
    bool enabled;
} PatchRecord;

static pthread_mutex_t g_patch_mu = PTHREAD_MUTEX_INITIALIZER;
static PatchRecord g_patches[MAX_PATCH_RECORDS];
static int g_patch_count = 0;
static char g_disabled_keys[MAX_DISABLED_PATCHES][384];
static int g_disabled_count = 0;
static int g_applied_count = 0;

static void get_disabled_patches_path(char *out, size_t n) {
    const char *data = getenv("NIER_DATA");
    if (data && data[0]) {
        snprintf(out, n, "%s/disabled_patches.txt", data);
    } else {
        snprintf(out, n, "./disabled_patches.txt");
    }
}

static char *trim_ws(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void load_disabled_patches_locked(void) {
    g_disabled_count = 0;
    char path[1400];
    get_disabled_patches_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f) && g_disabled_count < MAX_DISABLED_PATCHES) {
        char *s = trim_ws(line);
        if (!*s || *s == '#' || *s == ';') continue;
        snprintf(g_disabled_keys[g_disabled_count++], sizeof g_disabled_keys[0], "%s", s);
    }
    fclose(f);
}

static void save_disabled_patches_locked(void) {
    char path[1400];
    get_disabled_patches_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < g_disabled_count; i++) {
        fprintf(f, "%s\n", g_disabled_keys[i]);
    }
    fclose(f);
}

static bool is_key_disabled_locked(const char *key) {
    for (int i = 0; i < g_disabled_count; i++) {
        if (strcmp(g_disabled_keys[i], key) == 0) return true;
    }
    return false;
}

static void record_patch(const char *mod_name, const char *file_name, const char *patch_name,
                         const char *key, int status, bool enabled) {
    pthread_mutex_lock(&g_patch_mu);
    if (g_patch_count < MAX_PATCH_RECORDS) {
        PatchRecord *r = &g_patches[g_patch_count++];
        snprintf(r->key, sizeof r->key, "%s", key);
        snprintf(r->mod_name, sizeof r->mod_name, "%s", mod_name);
        snprintf(r->file_name, sizeof r->file_name, "%s", file_name);
        snprintf(r->name, sizeof r->name, "%s", patch_name);
        r->status = status;
        r->enabled = enabled;
    }
    pthread_mutex_unlock(&g_patch_mu);
}

static int parse_hex_bytes(const char *s, uint8_t *out, int max_bytes) {
    int count = 0;
    const char *p = s;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ',' || *p == ':' || *p == '-')) p++;
        if (!*p) break;
        if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) return -1;
        if (count >= max_bytes) return -1;
        char pair[3] = {p[0], p[1], '\0'};
        out[count++] = (uint8_t)strtoul(pair, NULL, 16);
        p += 2;
    }
    return count;
}

static bool verify_pages_readable(uint64_t addr, size_t size) {
    if (size == 0 || size > UINT64_MAX - addr) return false;
    size_t page = plat_page_size();
    if (page == 0) page = 4096;
    uint8_t probe;
    uint64_t cur = addr;
    uint64_t end = addr + size;
    while (cur < end) {
        if (!plat_mem_read((const void *)(uintptr_t)cur, &probe, 1)) return false;
        uint64_t next = (cur & ~(uint64_t)(page - 1)) + page;
        cur = (next > cur && next < end) ? next : end;
    }
    return plat_mem_read((const void *)(uintptr_t)(end - 1), &probe, 1);
}

typedef struct {
    char name[128];
    uint64_t addr;
    uint8_t expect[MAX_PATCH_BYTES];
    int expect_len;
    uint8_t write[MAX_PATCH_BYTES];
    int write_len;
} PatchEntry;

static void flush_patch(const char *mod_name, const char *file_name, PatchEntry *pe, int entry_idx) {
    if (!pe->addr || pe->write_len <= 0) return;
    char display_name[128];
    if (pe->name[0]) {
        snprintf(display_name, sizeof display_name, "%s", pe->name);
    } else {
        snprintf(display_name, sizeof display_name, "%s #%d", file_name, entry_idx + 1);
    }
    char key[384];
    snprintf(key, sizeof key, "%s/%s:%s", mod_name, file_name, display_name);

    pthread_mutex_lock(&g_patch_mu);
    bool disabled = is_key_disabled_locked(key);
    pthread_mutex_unlock(&g_patch_mu);
    if (disabled) {
        record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_DISABLED, false);
        LOG("[patch] skipped '%s' (%s/%s): disabled in disabled_patches.txt\n",
            display_name, mod_name, file_name);
        return;
    }

    if (pe->expect_len != pe->write_len) {
        record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_INVALID, true);
        LOG("[patch] skipped '%s' (%s/%s): expect_len=%d != write_len=%d\n",
            display_name, mod_name, file_name, pe->expect_len, pe->write_len);
        return;
    }
    if (!verify_pages_readable(pe->addr, (size_t)pe->write_len)) {
        record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_UNMAPPED, true);
        LOG("[patch] skipped '%s' (%s/%s): unmapped address 0x%llx\n",
            display_name, mod_name, file_name, (unsigned long long)pe->addr);
        return;
    }
    uint8_t actual[MAX_PATCH_BYTES];
    if (!plat_mem_read((const void *)(uintptr_t)pe->addr, actual, (size_t)pe->expect_len)) {
        record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_UNMAPPED, true);
        LOG("[patch] skipped '%s' (%s/%s): failed reading 0x%llx\n",
            display_name, mod_name, file_name, (unsigned long long)pe->addr);
        return;
    }
    if (memcmp(actual, pe->expect, (size_t)pe->expect_len) != 0) {
        record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_MISMATCH, true);
        LOG("[patch] skipped '%s' (%s/%s): original bytes mismatch at 0x%llx\n",
            display_name, mod_name, file_name, (unsigned long long)pe->addr);
        return;
    }
    memcpy((void *)(uintptr_t)pe->addr, pe->write, (size_t)pe->write_len);
    g_applied_count++;
    record_patch(mod_name, file_name, display_name, key, ECHO_PATCH_APPLIED, true);
    LOG("[patch] applied '%s' (%s/%s): %d byte(s) at 0x%llx\n",
        display_name, mod_name, file_name, pe->write_len,
        (unsigned long long)pe->addr);
}

static void apply_patch_file(const char *mod_name, const char *file_name, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    PatchEntry pe;
    memset(&pe, 0, sizeof pe);
    int entry_idx = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *s = trim_ws(line);
        if (!*s || *s == ';' || *s == '#') continue;
        if (*s == '[') {
            if (pe.addr && pe.write_len > 0) {
                flush_patch(mod_name, file_name, &pe, entry_idx++);
            }
            memset(&pe, 0, sizeof pe);
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim_ws(s);
        char *v = trim_ws(eq + 1);
        if (!strcasecmp(k, "name")) {
            snprintf(pe.name, sizeof pe.name, "%s", v);
        } else if (!strcasecmp(k, "addr")) {
            pe.addr = strtoull(v, NULL, 0);
        } else if (!strcasecmp(k, "expect")) {
            pe.expect_len = parse_hex_bytes(v, pe.expect, MAX_PATCH_BYTES);
        } else if (!strcasecmp(k, "write")) {
            pe.write_len = parse_hex_bytes(v, pe.write, MAX_PATCH_BYTES);
        }
    }
    if (pe.addr && pe.write_len > 0) {
        flush_patch(mod_name, file_name, &pe, entry_idx);
    }
    fclose(f);
}

static bool has_ini_ext(const char *name) {
    size_t len = strlen(name);
    if (len <= 4) return false;
    return strcasecmp(name + len - 4, ".ini") == 0;
}

void patch_loader_init(void) {
    static int initialized = 0;
    if (__atomic_test_and_set(&initialized, __ATOMIC_SEQ_CST)) return;

    const char *env = getenv("ECHO_PATCHES");
    if (env && env[0] == '0') {
        LOG("[patch] disabled via ECHO_PATCHES=0\n");
        return;
    }

    pthread_mutex_lock(&g_patch_mu);
    load_disabled_patches_locked();
    pthread_mutex_unlock(&g_patch_mu);

    const char *mods_dir = echo_fs_mods_dir();
    if (!mods_dir || !mods_dir[0]) return;

    DIR *d = opendir(mods_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (strcasecmp(de->d_name, "shared") == 0) continue;
        if (!echo_fs_mod_name_enabled(de->d_name)) continue;

        char pdir[1200];
        snprintf(pdir, sizeof pdir, "%s/%s/patches", mods_dir, de->d_name);
        struct stat st;
        if (stat(pdir, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        DIR *pd = opendir(pdir);
        if (!pd) continue;
        struct dirent *pe;
        while ((pe = readdir(pd)) != NULL) {
            if (pe->d_name[0] == '.') continue;
            if (!has_ini_ext(pe->d_name)) continue;
            char full[1500];
            snprintf(full, sizeof full, "%s/%s", pdir, pe->d_name);
            apply_patch_file(de->d_name, pe->d_name, full);
        }
        closedir(pd);
    }
    closedir(d);

    if (g_applied_count > 0) {
        LOG("[patch] %d declarative patch(es) applied\n", g_applied_count);
    }
}

int patch_loader_applied_count(void) {
    return g_applied_count;
}

int patch_loader_count(void) {
    pthread_mutex_lock(&g_patch_mu);
    int n = g_patch_count;
    pthread_mutex_unlock(&g_patch_mu);
    return n;
}

const char *patch_loader_mod_name(int index) {
    pthread_mutex_lock(&g_patch_mu);
    const char *s = (index >= 0 && index < g_patch_count) ? g_patches[index].mod_name : "";
    pthread_mutex_unlock(&g_patch_mu);
    return s;
}

const char *patch_loader_file_name(int index) {
    pthread_mutex_lock(&g_patch_mu);
    const char *s = (index >= 0 && index < g_patch_count) ? g_patches[index].file_name : "";
    pthread_mutex_unlock(&g_patch_mu);
    return s;
}

const char *patch_loader_name(int index) {
    pthread_mutex_lock(&g_patch_mu);
    const char *s = (index >= 0 && index < g_patch_count) ? g_patches[index].name : "";
    pthread_mutex_unlock(&g_patch_mu);
    return s;
}

int patch_loader_status(int index) {
    pthread_mutex_lock(&g_patch_mu);
    int st = (index >= 0 && index < g_patch_count) ? g_patches[index].status : ECHO_PATCH_INVALID;
    pthread_mutex_unlock(&g_patch_mu);
    return st;
}

bool patch_loader_enabled(int index) {
    pthread_mutex_lock(&g_patch_mu);
    bool en = (index >= 0 && index < g_patch_count) ? g_patches[index].enabled : false;
    pthread_mutex_unlock(&g_patch_mu);
    return en;
}

void patch_loader_set_enabled(int index, bool enabled) {
    pthread_mutex_lock(&g_patch_mu);
    if (index >= 0 && index < g_patch_count) {
        PatchRecord *r = &g_patches[index];
        r->enabled = enabled;
        int found = -1;
        for (int i = 0; i < g_disabled_count; i++) {
            if (strcmp(g_disabled_keys[i], r->key) == 0) {
                found = i;
                break;
            }
        }
        if (!enabled && found < 0 && g_disabled_count < MAX_DISABLED_PATCHES) {
            snprintf(g_disabled_keys[g_disabled_count++], sizeof g_disabled_keys[0], "%s", r->key);
        } else if (enabled && found >= 0) {
            for (int i = found; i + 1 < g_disabled_count; i++) {
                memcpy(g_disabled_keys[i], g_disabled_keys[i + 1], sizeof g_disabled_keys[0]);
            }
            g_disabled_count--;
        }
        save_disabled_patches_locked();
    }
    pthread_mutex_unlock(&g_patch_mu);
}
