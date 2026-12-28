#include "launcher.h"
#include "launcher_build.h"
#include "nup_reader.h"
#include "gamelib.h"
#include "plat.h"
#include "nnsdk/nvn/menu.h"
#include "ui_theme.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_vulkan.h"

using namespace launcher_build;

namespace {

enum class Page { MAIN, SETUP, SETTINGS };

struct UpdateCheckState {
    std::atomic<bool> has_update{false};
    std::mutex mu;
    std::string latest_tag;
};

bool parse_semver(const std::string& raw, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    size_t i = 0;
    if (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V')) ++i;
    int part = 0;
    bool any_digit = false;
    while (i < raw.size() && part < 3) {
        if (raw[i] >= '0' && raw[i] <= '9') {
            out[part] = out[part] * 10 + (raw[i] - '0');
            any_digit = true;
            ++i;
        } else if (raw[i] == '.') {
            ++part;
            ++i;
        } else {
            break;
        }
    }
    return any_digit;
}

bool is_newer_version(const std::string& remote, const std::string& current) {
    int r[3], c[3];
    if (!parse_semver(remote, r) || !parse_semver(current, c)) return false;
    for (int i = 0; i < 3; ++i) {
        if (r[i] != c[i]) return r[i] > c[i];
    }
    return false;
}

std::string parse_json_tag_name(const std::string& json) {
    const std::string key = "\"tag_name\"";
    size_t pos = json.find(key);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + key.size());
    if (pos == std::string::npos) return "";
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return "";
    size_t end = json.find('"', pos + 1);
    if (end == std::string::npos || end <= pos + 1) return "";
    return json.substr(pos + 1, end - pos - 1);
}

void start_update_check(std::shared_ptr<UpdateCheckState> st) {
    const char* cur = ECHO_VERSION;
    if (!cur || !cur[0] || strcmp(cur, "dev") == 0) return;
    const char* skip = getenv("ECHO_NO_UPDATE_CHECK");
    if (skip && skip[0] == '1') return;

    std::thread([st, current = std::string(cur)]() {
#ifdef _WIN32
        const char* cmd =
            "curl.exe -fsSL --proto =https --max-time 5 -H \"User-Agent: echo-recomp\" "
            "\"https://api.github.com/repos/patrickksmdev/echo-recomp/releases/latest\" 2>NUL";
#else
        const char* cmd =
            "curl -fsSL --proto '=https' --max-time 5 -H 'User-Agent: echo-recomp' "
            "'https://api.github.com/repos/patrickksmdev/echo-recomp/releases/latest' 2>/dev/null";
#endif
        FILE* fp = popen(cmd, "r");
        if (!fp) return;
        std::string body;
        char buf[1024];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), fp)) > 0 && body.size() < 65536) {
            body.append(buf, n);
        }
        pclose(fp);
        std::string tag = parse_json_tag_name(body);
        if (!tag.empty() && is_newer_version(tag, current)) {
            std::lock_guard<std::mutex> lk(st->mu);
            st->latest_tag = tag;
            st->has_update.store(true, std::memory_order_release);
        }
    }).detach();
}

struct ResPreset {
    const char* label;
    int w;
    int h;
};
constexpr ResPreset kResPresets[] = {
    {"1280 x 720 (HD)", 1280, 720},
    {"1920 x 1080 (Full HD)", 1920, 1080},
    {"2560 x 1440 (2K QHD)", 2560, 1440},
    {"3840 x 2160 (4K UHD)", 3840, 2160},
};
constexpr int kNumResPresets = static_cast<int>(sizeof(kResPresets) / sizeof(kResPresets[0]));

bool file_ok(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool dir_ok(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string data_dir_config_path() {
    const char* xdg_cfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdg_cfg && xdg_cfg[0]) {
        mkdir(xdg_cfg, 0755);
        std::string dir = std::string(xdg_cfg) + "/echo-recomp";
        mkdir(dir.c_str(), 0755);
        return dir + "/data_dir.txt";
    }
    if (home && home[0]) {
        std::string cfg = std::string(home) + "/.config";
        mkdir(cfg.c_str(), 0755);
        std::string dir = cfg + "/echo-recomp";
        mkdir(dir.c_str(), 0755);
        return dir + "/data_dir.txt";
    }
    return "";
}

void save_custom_data_dir(const std::string& path) {
    if (path.empty()) return;
    mkdir(path.c_str(), 0755);
    setenv("NIER_DATA", path.c_str(), 1);
    std::string cfg = data_dir_config_path();
    if (cfg.empty()) return;
    FILE* f = fopen(cfg.c_str(), "wb");
    if (f) {
        fprintf(f, "%s\n", path.c_str());
        fclose(f);
    }
}

void save_game_dir(const std::string& path) {
    if (path.empty()) return;
    std::string dir = nier_data_dir();
    mkdir(dir.c_str(), 0755);
    std::string p = dir + "/game_dir.txt";
    FILE* f = fopen(p.c_str(), "wb");
    if (f) {
        fprintf(f, "%s\n", path.c_str());
        fclose(f);
    }
}

bool flag_exists(const char* name) {
    return access((nier_data_dir() + "/" + name).c_str(), F_OK) == 0;
}

void set_flag_file(const char* name, bool present) {
    std::string p = nier_data_dir() + "/" + name;
    if (present) {
        FILE* f = fopen(p.c_str(), "wb");
        if (f) fclose(f);
    } else {
        unlink(p.c_str());
    }
}

bool validate_game_dir(const std::string& dir, std::string& out_msg) {
    if (dir.empty() || !dir_ok(dir)) {
        out_msg = "Folder not found. Choose the folder containing exefs and romfs.";
        return false;
    }
    int found = 0;
    std::string missing;
    if (file_ok(dir + "/exefs/main")) found++;
    else missing += "exefs/main ";
    if (file_ok(dir + "/exefs/subsdk0")) found++;
    else missing += "exefs/subsdk0 ";
    if (dir_ok(dir + "/romfs")) found++;
    else missing += "romfs ";

    if (found < 3) {
        out_msg = "Game files incomplete (" + std::to_string(found) + "/3). Missing: " + missing;
        return false;
    }

    // Verify exefs/main is a valid NSO0 matching the supported game build
    // (Final Fantasy Resonance USA/EU [0100606026F12000][v65536], Switch v1.0.1).
    static constexpr unsigned char kExpectedBuildId[16] = {
        0x84, 0xe1, 0x82, 0xf7, 0x2e, 0xe1, 0xda, 0x4f,
        0x47, 0x78, 0x04, 0xbd, 0x05, 0xb5, 0x4c, 0x15,
    };
    const std::string main_path = dir + "/exefs/main";
    FILE* f = fopen(main_path.c_str(), "rb");
    if (!f) {
        out_msg = "Could not open exefs/main for reading.";
        return false;
    }
    unsigned char hdr[0x60];
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (got < sizeof(hdr) || memcmp(hdr, "NSO0", 4) != 0) {
        out_msg = "exefs/main is not a valid NSO0 binary (corrupted or still encrypted).";
        return false;
    }
    if (memcmp(hdr + 0x40, kExpectedBuildId, sizeof(kExpectedBuildId)) != 0) {
        char got_hex[33];
        for (int i = 0; i < 16; ++i) {
            snprintf(got_hex + i * 2, 3, "%02x", hdr[0x40 + i]);
        }
        out_msg = std::string("Unsupported game version or region (exefs/main build ID ") +
                  got_hex + "). Expected USA/EU v1.0.1 [0100606026F12000][v65536].";
        return false;
    }

    out_msg = "Game files look good (USA/EU v1.0.1)!";
    return true;
}

struct LauncherPaths {
    std::string tools_root;  // Contains tools/gen.py, tools/fix_jumptables.py, runtime/src/{cpu,simd,gamelib}.h
    std::string work_root;   // Writable dir for generated/ and build/ (or $NIER_DATA for AppImage)
    bool is_appimage = false;
};

LauncherPaths detect_paths() {
    LauncherPaths out;
    char exe_dir[1024];
    std::string dir = plat_exe_dir(exe_dir, sizeof(exe_dir)) ? exe_dir : ".";

    const char* appimg = getenv("APPIMAGE");
    if (appimg && appimg[0]) {
        out.is_appimage = true;
    }

    if (file_ok(dir + "/../tools/gen.py") && file_ok(dir + "/../CMakeLists.txt")) {
        out.tools_root = dir + "/..";
    } else if (file_ok(dir + "/tools/gen.py") && file_ok(dir + "/CMakeLists.txt")) {
        out.tools_root = dir;
    } else if (file_ok(dir + "/../share/echo-recomp/tools/gen.py")) {
        out.tools_root = dir + "/../share/echo-recomp";
        out.is_appimage = true;
    } else if (file_ok(dir + "/share/echo-recomp/tools/gen.py")) {
        // The Windows zip: the exe at the top, the AppImage's share/ folder next to it
        out.tools_root = dir + "/share/echo-recomp";
        out.is_appimage = true;
    } else {
        out.tools_root = ".";
    }

    if (out.is_appimage || access(out.tools_root.c_str(), W_OK) != 0) {
        out.work_root = nier_data_dir();
    } else {
        out.work_root = out.tools_root;
    }
    return out;
}

void fnv1a_update_bytes(uint64_t& h, const void* data, size_t len) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
}

bool fnv1a_update_file(uint64_t& h, const std::string& path, const std::string& tag) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fnv1a_update_bytes(h, tag.data(), tag.size());
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        fnv1a_update_bytes(h, buf, n);
    }
    fclose(f);
    return true;
}

struct BuildStamp {
    unsigned int abi = 0;
    std::string gen;    // tools/gen.py + tools/fix_jumptables.py
    std::string hdr;    // runtime/src/{cpu,simd,simd_fp}.h
    std::string entry;  // tools/gamelib_entry.c + runtime/src/gamelib.h
};

BuildStamp compute_build_stamp(const LauncherPaths& paths) {
    BuildStamp st;
    st.abi = static_cast<unsigned int>(ECHO_GAMELIB_ABI);
    const std::string& troot = paths.tools_root;

    auto hash_hex = [](uint64_t h) {
        char hex[32];
        snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
        return std::string(hex);
    };

    uint64_t h_gen = 14695981039346656037ULL;
    fnv1a_update_file(h_gen, troot + "/tools/gen.py", "tools/gen.py");
    fnv1a_update_file(h_gen, troot + "/tools/fix_jumptables.py", "tools/fix_jumptables.py");
    st.gen = hash_hex(h_gen);

    uint64_t h_hdr = 14695981039346656037ULL;
    fnv1a_update_file(h_hdr, troot + "/runtime/src/cpu.h", "runtime/src/cpu.h");
    fnv1a_update_file(h_hdr, troot + "/runtime/src/simd.h", "runtime/src/simd.h");
    fnv1a_update_file(h_hdr, troot + "/runtime/src/simd_fp.h", "runtime/src/simd_fp.h");
    st.hdr = hash_hex(h_hdr);

    uint64_t h_entry = 14695981039346656037ULL;
    fnv1a_update_file(h_entry, troot + "/tools/gamelib_entry.c", "tools/gamelib_entry.c");
    fnv1a_update_file(h_entry, troot + "/runtime/src/gamelib.h", "runtime/src/gamelib.h");
    st.entry = hash_hex(h_entry);

    return st;
}

bool is_local_dev_gamelib(const char* game_dir) {
    LauncherPaths paths = detect_paths();
    if (paths.is_appimage) return false;

    char found[1280];
    if (!gamelib_find(game_dir, found, sizeof(found))) return false;

    char exe_dir_buf[1024];
    if (!plat_exe_dir(exe_dir_buf, sizeof(exe_dir_buf))) return false;
    std::string exe_dir(exe_dir_buf);

    std::string local_lib = exe_dir + "/" + ECHO_GAMELIB_NAME;
    return local_lib == found;
}

std::string gamelib_stamp_path() {
    return nier_data_dir() + "/libecho_game.abi";
}

bool read_gamelib_stamp(BuildStamp& out) {
    std::string p = gamelib_stamp_path();
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;

    out = BuildStamp{};
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (sscanf(line, "abi=%u", &out.abi) == 1) continue;
        if (strncmp(line, "gen=", 4) == 0) {
            out.gen = line + 4;
            continue;
        }
        if (strncmp(line, "hdr=", 4) == 0) {
            out.hdr = line + 4;
            continue;
        }
        if (strncmp(line, "entry=", 6) == 0) {
            out.entry = line + 6;
            continue;
        }
        // Legacy format: single line with just the ABI integer.
        if (out.abi == 0) sscanf(line, "%u", &out.abi);
    }
    fclose(f);
    return true;
}

bool gamelib_stamp_matches(const LauncherPaths& paths) {
    BuildStamp disk;
    if (!read_gamelib_stamp(disk)) return false;
    BuildStamp cur = compute_build_stamp(paths);
    return disk.abi == cur.abi &&
           !disk.gen.empty() && disk.gen == cur.gen &&
           !disk.hdr.empty() && disk.hdr == cur.hdr &&
           !disk.entry.empty() && disk.entry == cur.entry;
}

void write_gamelib_stamp(const LauncherPaths& paths) {
    std::string dir = nier_data_dir();
    mkdir(dir.c_str(), 0755);
    std::string p = gamelib_stamp_path();
    BuildStamp cur = compute_build_stamp(paths);
    FILE* f = fopen(p.c_str(), "wb");
    if (f) {
        fprintf(f, "abi=%u\ngen=%s\nhdr=%s\nentry=%s\n",
                cur.abi, cur.gen.c_str(), cur.hdr.c_str(), cur.entry.c_str());
        fclose(f);
    }
}

void remove_gamelib_stamp() {
    unlink(gamelib_stamp_path().c_str());
}

// How much of --prepare's progress bar the extraction of the .nup file took, so the build's 0..1 goes after it.
float g_progress_done_before = 0.0f;
constexpr float kExtractShare = 0.3f;

void print_progress(float pct, const char* text) {
    if (pct < 0.0f) pct = 0.0f;
    if (pct > 1.0f) pct = 1.0f;
    pct = g_progress_done_before + pct * (1.0f - g_progress_done_before);
    fprintf(stdout, "progress %.2f %s\n", pct, text);
    fflush(stdout);
}

struct RebuildPlan {
    bool do_gen = false;
    bool do_jt = false;
    bool clean_all_obj = false;
    bool clean_entry_obj = false;
    bool outdated = false;
};

RebuildPlan make_rebuild_plan(const LauncherPaths& paths, bool lib_exists) {
    RebuildPlan plan;
    bool has_gen = dir_ok(paths.work_root + "/generated") && file_ok(paths.work_root + "/generated/main_table.c");
    if (!has_gen) {
        plan.do_gen = true;
        plan.do_jt = true;
        plan.clean_all_obj = true;
        plan.outdated = lib_exists;
        return plan;
    }
    if (!lib_exists) {
        return plan;
    }

    BuildStamp disk;
    if (!read_gamelib_stamp(disk)) {
        // Legacy or missing stamp: do a safe full rebuild once to record per-component hashes.
        plan.do_gen = true;
        plan.do_jt = true;
        plan.clean_all_obj = true;
        plan.outdated = true;
        return plan;
    }

    BuildStamp cur = compute_build_stamp(paths);
    bool abi_diff = disk.abi != cur.abi;
    bool gen_diff = disk.gen.empty() || disk.gen != cur.gen;
    bool hdr_diff = disk.hdr.empty() || disk.hdr != cur.hdr;
    bool entry_diff = disk.entry.empty() || disk.entry != cur.entry;

    if (abi_diff || gen_diff) {
        plan.do_gen = true;
        plan.do_jt = true;
    }
    if (abi_diff || hdr_diff) {
        plan.clean_all_obj = true;
    } else if (entry_diff) {
        plan.clean_entry_obj = true;
    }
    plan.outdated = abi_diff || gen_diff || hdr_diff || entry_diff;
    return plan;
}

bool run_build_sync(BuildState& st, const LauncherPaths& paths, const std::string& game_dir,
                    bool do_gen, bool do_jt, bool do_cmake, bool clean_all_obj, bool clean_entry_obj,
                    bool emit_progress) {
    {
        std::lock_guard lock(st.mu);
        st.log.clear();
    }
    st.open_log_file();
    st.running.store(true);
    st.cancel.store(false);
    st.finished_ok.store(false);
    st.failed.store(false);
    st.progress.store(0.05f);

    const std::string& troot = paths.tools_root;
    const std::string& wroot = paths.work_root;
    std::string py = file_ok(troot + "/.venv/bin/python") ? (troot + "/.venv/bin/python") :
                     file_ok(wroot + "/.venv/bin/python") ? (wroot + "/.venv/bin/python") : "python3";
    std::string py_env = dir_ok(troot + "/pylibs") ? ("PYTHONPATH='" + troot + "/pylibs' ") : "";
    std::string gen_dir = wroot + "/generated";
    std::string build_dir = wroot + "/build";
    int total = (do_gen ? 2 : 0) + (do_jt ? 1 : 0) + (do_cmake ? 1 : 0);
    if (total == 0) total = 1;
    int done = 0;

    auto report_step = [&](const char* msg) {
        st.set_status(msg);
        if (emit_progress) {
            print_progress(st.progress.load(std::memory_order_relaxed), msg);
        }
    };

    auto check_cancel = [&]() {
        if (st.cancel.load(std::memory_order_relaxed)) {
            st.append("\nCancelled.\n");
            st.set_status("Setup cancelled.");
            return true;
        }
        return false;
    };

    bool ok = false;
    try {
        if (!file_ok(troot + "/tools/gen.py")) {
            throw std::runtime_error("tools/gen.py not found at " + troot);
        }

        if (do_cmake) {
            remove_gamelib_stamp();
        }

#ifdef _WIN32
        // No bash on Windows: the same steps as below, one program at a time (launcher_win.cpp).
        {
            char exe_dir[1024];
            if (!plat_exe_dir(exe_dir, sizeof(exe_dir))) throw std::runtime_error("Could not find the folder of echo_recomp.exe");
            // A checkout keeps objects and the downloaded compiler in build/, a release next to generated/.
            BuildRequest req{troot, wroot, paths.is_appimage ? wroot : build_dir, game_dir,
                             std::string(exe_dir) + "/lib/libecho_recomp.dll.a",
                             do_gen, do_jt, do_cmake, clean_all_obj, clean_entry_obj};
            bool finished = run_build_steps_windows(req, st, report_step,
                                                    [&] { st.progress.store(static_cast<float>(++done) / total); });
            if (!finished) {
                check_cancel();
                goto out;
            }
        }
#else
        bool use_staging = do_gen && dir_ok(gen_dir) && file_ok(gen_dir + "/main_table.c");
        std::string gen_target = use_staging ? (wroot + "/generated_tmp") : gen_dir;

        if (do_gen) {
            std::string prep_dir = use_staging ? ("rm -rf '" + gen_target + "' && mkdir -p '" + gen_target + "'")
                                               : ("mkdir -p '" + gen_target + "'");
            report_step("Reading game modules (subsdk0)...");
            std::string c1 = prep_dir + " && " + py_env + "'" + py + "' '" + troot + "/tools/gen.py' subsdk0 '" +
                             game_dir + "/exefs/subsdk0' 0x7100000000 '" + gen_target + "' --simd c";
            if (run_shell_stream(c1, st) != 0) throw std::runtime_error("Failed while reading subsdk0");
            if (check_cancel()) goto out;
            st.progress.store(static_cast<float>(++done) / total);

            report_step("Reading game modules (main)...");
            std::string c2 = py_env + "'" + py + "' '" + troot + "/tools/gen.py' main '" + game_dir +
                             "/exefs/main' 0x7101000000 '" + gen_target + "' --simd c";
            if (run_shell_stream(c2, st) != 0) throw std::runtime_error("Failed while reading main");
            if (check_cancel()) goto out;
            st.progress.store(static_cast<float>(++done) / total);
        }

        if (do_jt) {
            report_step("Resolving jump tables...");
            std::string c3 = py_env + "'" + py + "' '" + troot + "/tools/fix_jumptables.py' --gen-dir '" + gen_target +
                             "' --nso '" + game_dir + "/exefs/main'";
            if (run_shell_stream(c3, st) != 0) throw std::runtime_error("Failed while resolving jump tables");
            if (check_cancel()) goto out;
            st.progress.store(static_cast<float>(++done) / total);
        }

        if (use_staging) {
            report_step("Syncing changed generated files...");
            std::string sync_cmd =
                "changed=0; kept=0; removed=0; "
                "for f in '" + gen_target + "'/*; do "
                "  [ -f \"$f\" ] || continue; "
                "  base=$(basename \"$f\"); dst='" + gen_dir + "'\"/$base\"; "
                "  if [ -f \"$dst\" ] && cmp -s \"$f\" \"$dst\"; then "
                "    kept=$((kept+1)); "
                "  else "
                "    cp -f \"$f\" \"$dst\"; changed=$((changed+1)); "
                "  fi; "
                "done; "
                "for dst in '" + gen_dir + "'/*.c; do "
                "  [ -f \"$dst\" ] || continue; "
                "  base=$(basename \"$dst\"); "
                "  if [ ! -e '" + gen_target + "'\"/$base\" ] && [ \"$base\" != \"\" ]; then "
                "    rm -f \"$dst\"; rm -f '" + wroot + "/obj/'\"$base.o\"; removed=$((removed+1)); "
                "  fi; "
                "done; "
                "rm -rf '" + gen_target + "'; "
                "echo \"[sync] updated=$changed unchanged=$kept removed=$removed\"";
            if (run_shell_stream(sync_cmd, st) != 0) throw std::runtime_error("Failed while syncing generated files");
            if (check_cancel()) goto out;
        }

        if (do_cmake) {
            report_step("Compiling game library (this may take a few minutes)...");
            std::string c4;
            if (!paths.is_appimage && file_ok(troot + "/CMakeLists.txt") && access(troot.c_str(), W_OK) == 0) {
                c4 = "cmake -S '" + troot + "' -B '" + build_dir +
                     "' -DCMAKE_BUILD_TYPE=Release && cmake --build '" + build_dir +
                     "' --target echo_game -j$(nproc)";
            } else {
                std::string out_so = nier_data_dir() + "/libecho_game.so";
                std::string obj_dir = wroot + "/obj";
                std::string inc_dir = troot + "/runtime/src";
                std::string entry_c = troot + "/tools/gamelib_entry.c";
                std::string clean_cmd;
                if (clean_all_obj) {
                    clean_cmd = "rm -rf '" + obj_dir + "' && ";
                } else if (clean_entry_obj) {
                    clean_cmd = "rm -f '" + obj_dir + "/gamelib_entry.c.o' && ";
                }
                std::string tc_dir = wroot + "/toolchain";
                std::string zig_dir = tc_dir + "/zig-0.17.0";
                std::string zig_wrap = tc_dir + "/zig-cc";
                std::string zig_url = "https://ziglang.org/download/0.17.0/zig-x86_64-linux-0.17.0.tar.xz";
                std::string zig_sha = "1cbe9df9f27e6b78d14ccbca43b6703a404ef79ef1c463de901d7f088d4e2026";
                c4 = clean_cmd + "mkdir -p '" + nier_data_dir() + "' '" + obj_dir + "' && "
                     "ECHO_CC=$(command -v clang || command -v gcc || true); "
                     "if [ -z \"$ECHO_CC\" ]; then "
                     "ZIG_DIR='" + zig_dir + "'; ZIG_WRAP='" + zig_wrap + "'; "
                     "if [ ! -x \"$ZIG_DIR/zig\" ]; then "
                     "echo '[cc] No system clang/gcc found; downloading portable Zig 0.17.0 compiler...'; "
                     "mkdir -p '" + tc_dir + "' && "
                     "DL='" + tc_dir + "/zig-x86_64-linux-0.17.0.tar.xz'; "
                     "curl -fL --proto '=https' -o \"$DL.part\" '" + zig_url + "' && mv -f \"$DL.part\" \"$DL\" || exit 1; "
                     "GOT=$(sha256sum \"$DL\" | cut -d' ' -f1); "
                     "if [ \"$GOT\" != '" + zig_sha + "' ]; then "
                     "rm -f \"$DL\"; echo 'ERROR: Zig archive sha256 mismatch' >&2; exit 1; fi; "
                     "rm -rf '" + tc_dir + "/zig-x86_64-linux-0.17.0' \"$ZIG_DIR\" && "
                     "tar -xJf \"$DL\" -C '" + tc_dir + "' && mv '" + tc_dir + "/zig-x86_64-linux-0.17.0' \"$ZIG_DIR\" && rm -f \"$DL\" || exit 1; "
                     "for d in \"$ZIG_DIR/lib/libc/include\"/*; do case \"$(basename \"$d\")\" in *linux*|*glibc*) ;; *) rm -rf \"$d\" ;; esac; done; "
                     "for d in \"$ZIG_DIR/lib/libc\"/*; do case \"$(basename \"$d\")\" in include|glibc) ;; *) rm -rf \"$d\" ;; esac; done; "
                     "rm -rf \"$ZIG_DIR/lib/libcxx\" \"$ZIG_DIR/lib/libcxxabi\" \"$ZIG_DIR/lib/libtsan\" \"$ZIG_DIR/lib/docs\" \"$ZIG_DIR/doc\"; "
                     "fi && "
                     "printf '#!/bin/sh\\nHERE=$(dirname \"$0\")\\nexport ZIG_GLOBAL_CACHE_DIR=\"$HERE/cache\"\\nexport ZIG_LOCAL_CACHE_DIR=\"$HERE/cache\"\\nexec \"$HERE/zig-0.17.0/zig\" cc \"$@\"\\n' > \"$ZIG_WRAP\" && "
                     "chmod +x \"$ZIG_WRAP\" && "
                     "ECHO_CC=\"$ZIG_WRAP\"; "
                     "fi && "
                     "export ECHO_CC ECHO_INC_DIR='" + inc_dir + "' ECHO_OBJ_DIR='" + obj_dir + "' && "
                     "printf '%s\\0' '" + gen_dir + "'/*.c '" + entry_c + "' | "
                     "xargs -0 -P $(nproc) -n 1 sh -c 'base=$(basename \"$1\"); out=\"$ECHO_OBJ_DIR/$base.o\"; "
                     "if [ ! \"$out\" -nt \"$1\" ]; then echo \"[cc] $base\"; "
                     "\"$ECHO_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
                     "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
                     "-I\"$ECHO_INC_DIR\" -c \"$1\" -o \"$out\" || exit 255; fi' _ && "
                     "echo '[ld] Linking libecho_game.so...' && "
                     "\"$ECHO_CC\" -shared -Wl,--allow-shlib-undefined '" + obj_dir + "'/*.o -o '" + out_so + "'";
            }
            if (run_shell_stream(c4, st) != 0) throw std::runtime_error("Failed while compiling the game library");
            if (check_cancel()) goto out;
            st.progress.store(static_cast<float>(++done) / total);
        }
#endif

        write_gamelib_stamp(paths);
        st.progress.store(1.0f);
        st.finished_ok.store(true);
        st.append("\nAll done! You can click PLAY now.\n");
        st.set_status("Game files ready!");
        if (emit_progress) {
            print_progress(1.0f, "Game library ready");
        }
        ok = true;
    } catch (const std::exception& e) {
        st.failed.store(true);
        st.append(std::string("\nError: ") + e.what() + "\n");
        st.set_status(std::string(e.what()) + " (open Details for log)");
    }
out:
    st.close_log_file();
    st.running.store(false);
    return ok;
}

void start_build_thread(BuildState& st, const LauncherPaths& paths, const std::string& game_dir,
                        bool do_gen, bool do_jt, bool do_cmake, bool clean_all_obj, bool clean_entry_obj) {
    std::thread([&st, paths, game_dir, do_gen, do_jt, do_cmake, clean_all_obj, clean_entry_obj]() {
        run_build_sync(st, paths, game_dir, do_gen, do_jt, do_cmake, clean_all_obj, clean_entry_obj, false);
    }).detach();
}

// The .nup file first, on the build's own thread, so the bar, the log and Cancel are the same ones.
// False if there's nothing to build from: cancelled, or the file can't be used.
bool run_extract_sync(BuildState& st, const std::string& nup_path) {
    {
        std::lock_guard lock(st.mu);
        st.log.clear();
    }
    st.open_log_file();
    st.running.store(true);
    st.cancel.store(false);
    st.finished_ok.store(false);
    st.failed.store(false);
    st.progress.store(0.0f);

    bool ok = false;
    try {
        ok = extract_nup(st, nup_path, [&](float fraction, const char*) { st.progress.store(fraction); });
        if (!ok) {
            st.append("\nCancelled.\n");
            st.set_status("Setup cancelled.");
        }
    } catch (const std::exception& e) {
        st.failed.store(true);
        st.append(std::string("\nError: ") + e.what() + "\n");
        st.set_status(e.what());
    }
    st.close_log_file();
    if (!ok) st.running.store(false);
    return ok;
}

void start_nup_build_thread(BuildState& st, const LauncherPaths& paths, const std::string& nup_path, const std::string& game_dir,
                            bool do_gen, bool do_jt, bool do_cmake, bool clean_all_obj, bool clean_entry_obj) {
    // Set here and not on the thread, so the window is busy from this frame on
    st.running.store(true);
    std::thread([&st, paths, nup_path, game_dir, do_gen, do_jt, do_cmake, clean_all_obj, clean_entry_obj]() {
        if (!run_extract_sync(st, nup_path)) return;
        run_build_sync(st, paths, game_dir, do_gen, do_jt, do_cmake, clean_all_obj, clean_entry_obj, false);
    }).detach();
}

// Standalone Vulkan context for the pre-boot launcher window.
struct LauncherVk {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D extent{1120, 660};
    VkRenderPass render_pass = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> fbs;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore sem_acq = VK_NULL_HANDLE;
    VkSemaphore sem_ren = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
};

void destroy_swapchain(LauncherVk& v) {
    for (auto fb : v.fbs) vkDestroyFramebuffer(v.device, fb, nullptr);
    v.fbs.clear();
    for (auto iv : v.views) vkDestroyImageView(v.device, iv, nullptr);
    v.views.clear();
    if (v.swapchain) {
        vkDestroySwapchainKHR(v.device, v.swapchain, nullptr);
        v.swapchain = VK_NULL_HANDLE;
    }
}

bool create_swapchain(LauncherVk& v, SDL_Window* win) {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(v.gpu, v.surface, &caps);
    uint32_t fc = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(v.gpu, v.surface, &fc, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fc);
    vkGetPhysicalDeviceSurfaceFormatsKHR(v.gpu, v.surface, &fc, fmts.data());
    VkSurfaceFormatKHR chosen = fmts[0];
    for (const auto& f : fmts) {
        if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    v.format = chosen.format;
    int w = 1120, h = 660;
    SDL_Vulkan_GetDrawableSize(win, &w, &h);
    v.extent = {
        std::clamp(static_cast<uint32_t>(std::max(w, 1)), caps.minImageExtent.width, caps.maxImageExtent.width),
        std::clamp(static_cast<uint32_t>(std::max(h, 1)), caps.minImageExtent.height, caps.maxImageExtent.height),
    };
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = v.surface;
    sci.minImageCount = std::max(2u, caps.minImageCount);
    if (caps.maxImageCount > 0 && sci.minImageCount > caps.maxImageCount) sci.minImageCount = caps.maxImageCount;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = v.extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(v.device, &sci, nullptr, &v.swapchain) != VK_SUCCESS) return false;

    uint32_t ic = 0;
    vkGetSwapchainImagesKHR(v.device, v.swapchain, &ic, nullptr);
    v.images.resize(ic);
    vkGetSwapchainImagesKHR(v.device, v.swapchain, &ic, v.images.data());

    if (!v.render_pass) {
        VkAttachmentDescription att{};
        att.format = v.format;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sp{};
        sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sp.colorAttachmentCount = 1;
        sp.pColorAttachments = &ref;
        VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpci.attachmentCount = 1;
        rpci.pAttachments = &att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sp;
        if (vkCreateRenderPass(v.device, &rpci, nullptr, &v.render_pass) != VK_SUCCESS) return false;
    }

    for (VkImage img : v.images) {
        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = v.format;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView iv = VK_NULL_HANDLE;
        if (vkCreateImageView(v.device, &ivci, nullptr, &iv) != VK_SUCCESS) return false;
        v.views.push_back(iv);

        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = v.render_pass;
        fci.attachmentCount = 1;
        fci.pAttachments = &iv;
        fci.width = v.extent.width;
        fci.height = v.extent.height;
        fci.layers = 1;
        VkFramebuffer fb = VK_NULL_HANDLE;
        if (vkCreateFramebuffer(v.device, &fci, nullptr, &fb) != VK_SUCCESS) return false;
        v.fbs.push_back(fb);
    }
    return true;
}

bool init_vk(LauncherVk& v, SDL_Window* win) {
    uint32_t ec = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(win, &ec, nullptr)) return false;
    std::vector<const char*> exts(ec);
    SDL_Vulkan_GetInstanceExtensions(win, &ec, exts.data());

    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "echo-recomp launcher";
    ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    ici.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ici.ppEnabledExtensionNames = exts.data();
    if (vkCreateInstance(&ici, nullptr, &v.instance) != VK_SUCCESS) return false;
    if (!SDL_Vulkan_CreateSurface(win, v.instance, &v.surface)) return false;

    uint32_t gc = 0;
    vkEnumeratePhysicalDevices(v.instance, &gc, nullptr);
    if (gc == 0) return false;
    std::vector<VkPhysicalDevice> gpus(gc);
    vkEnumeratePhysicalDevices(v.instance, &gc, gpus.data());
    v.gpu = gpus[0];

    uint32_t qc = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(v.gpu, &qc, nullptr);
    std::vector<VkQueueFamilyProperties> qps(qc);
    vkGetPhysicalDeviceQueueFamilyProperties(v.gpu, &qc, qps.data());
    bool found = false;
    for (uint32_t i = 0; i < qc; ++i) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(v.gpu, i, v.surface, &present);
        if ((qps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
            v.queue_family = i;
            found = true;
            break;
        }
    }
    if (!found) return false;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = v.queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    const char* dev_ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = &dev_ext;
    if (vkCreateDevice(v.gpu, &dci, nullptr, &v.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(v.device, v.queue_family, 0, &v.queue);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = v.queue_family;
    vkCreateCommandPool(v.device, &cpci, nullptr, &v.cmd_pool);
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = v.cmd_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    vkAllocateCommandBuffers(v.device, &cbai, &v.cmd);

    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCreateSemaphore(v.device, &sci, nullptr, &v.sem_acq);
    vkCreateSemaphore(v.device, &sci, nullptr, &v.sem_ren);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(v.device, &fci, nullptr, &v.fence);

    return create_swapchain(v, win);
}

void shutdown_vk(LauncherVk& v) {
    if (!v.device) return;
    vkDeviceWaitIdle(v.device);
    destroy_swapchain(v);
    if (v.render_pass) vkDestroyRenderPass(v.device, v.render_pass, nullptr);
    if (v.fence) vkDestroyFence(v.device, v.fence, nullptr);
    if (v.sem_acq) vkDestroySemaphore(v.device, v.sem_acq, nullptr);
    if (v.sem_ren) vkDestroySemaphore(v.device, v.sem_ren, nullptr);
    if (v.cmd_pool) vkDestroyCommandPool(v.device, v.cmd_pool, nullptr);
    vkDestroyDevice(v.device, nullptr);
    if (v.surface) vkDestroySurfaceKHR(v.instance, v.surface, nullptr);
    if (v.instance) vkDestroyInstance(v.instance, nullptr);
}

void apply_style(float scale, const echo_ui::UiFonts& fonts) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14.0f;
    s.ChildRounding = 10.0f;
    s.FrameRounding = 8.0f;
    s.GrabRounding = 6.0f;
    s.PopupRounding = 8.0f;
    s.ScrollbarRounding = 8.0f;
    s.WindowBorderSize = 1.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.WindowPadding = ImVec2(26.0f, 22.0f);
    s.FramePadding = ImVec2(14.0f, 9.0f);
    s.ItemSpacing = ImVec2(12.0f, 10.0f);

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.08f, 0.12f, 0.96f);
    c[ImGuiCol_ChildBg] = ImVec4(0.05f, 0.06f, 0.09f, 0.92f);
    c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.09f, 0.13f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.32f, 0.38f, 0.52f, 0.32f);
    c[ImGuiCol_Text] = echo_ui::kText;
    c[ImGuiCol_TextDisabled] = echo_ui::kTextMuted;
    c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.15f, 0.21f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.23f, 0.32f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.23f, 0.29f, 0.40f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.15f, 0.19f, 0.26f, 0.92f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.23f, 0.29f, 0.40f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.36f, 0.50f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.23f, 0.33f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.30f, 0.42f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.29f, 0.36f, 0.50f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.32f, 0.38f, 0.52f, 0.24f);
    c[ImGuiCol_PlotHistogram] = echo_ui::kAccent;
    c[ImGuiCol_CheckMark] = echo_ui::kAccent;

    s.ScaleAllSizes(scale);
    ImGui::GetIO().FontGlobalScale = fonts.font_scale(scale);
}

void draw_background(ImDrawList* dl, float w, float h) {
    // Smooth dark atmospheric gradient with a subtle golden/blue ambient glow on the right.
    ImU32 top_l = IM_COL32(10, 13, 22, 255);
    ImU32 top_r = IM_COL32(18, 25, 44, 255);
    ImU32 bot_l = IM_COL32(7, 9, 15, 255);
    ImU32 bot_r = IM_COL32(20, 17, 29, 255);
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(w, h), top_l, top_r, bot_r, bot_l);

    // Subtle concentric decorative resonance rings on the right side.
    ImVec2 center(w * 0.74f, h * 0.47f);
    const float base = std::min(w, h);
    for (int i = 0; i < 4; ++i) {
        float r = base * (0.20f + i * 0.13f);
        dl->AddCircle(center, r, IM_COL32(240, 190, 90, 22 - i * 4), 96, 1.4f);
    }
    dl->AddCircleFilled(center, base * 0.16f, IM_COL32(82, 124, 205, 18), 64);
    dl->AddCircleFilled(center, base * 0.08f, IM_COL32(245, 196, 98, 26), 48);

    // Minimalist crystal / echo diamond motif
    auto add_diamond = [&](float rx, float ry, ImU32 fill, ImU32 stroke, float thick) {
        ImVec2 pts[4] = {
            ImVec2(center.x, center.y - ry),
            ImVec2(center.x + rx, center.y),
            ImVec2(center.x, center.y + ry),
            ImVec2(center.x - rx, center.y),
        };
        if ((fill >> 24) > 0) dl->AddConvexPolyFilled(pts, 4, fill);
        if ((stroke >> 24) > 0) dl->AddPolyline(pts, 4, stroke, ImDrawFlags_Closed, thick);
    };
    add_diamond(base * 0.095f, base * 0.155f, IM_COL32(240, 190, 90, 12), IM_COL32(245, 198, 102, 58), 1.4f);
    add_diamond(base * 0.055f, base * 0.092f, IM_COL32(245, 204, 118, 22), IM_COL32(250, 214, 138, 92), 1.2f);
    dl->AddLine(ImVec2(center.x, center.y - base * 0.155f), ImVec2(center.x, center.y + base * 0.155f),
                IM_COL32(245, 204, 118, 40), 1.0f);
    dl->AddLine(ImVec2(center.x - base * 0.095f, center.y), ImVec2(center.x + base * 0.095f, center.y),
                IM_COL32(245, 204, 118, 28), 1.0f);

    // Vertical left panel fade for crisp menu readability.
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(w * 0.56f, h),
                                IM_COL32(6, 8, 13, 195), IM_COL32(6, 8, 13, 0),
                                IM_COL32(6, 8, 13, 0), IM_COL32(6, 8, 13, 215));
}

bool menu_item_button(const char* label, int style_kind, bool enabled, float width, float height) {
    // style_kind: 0 = secondary, 1 = primary (gold), 2 = ghost/subtle
    ImGui::BeginDisabled(!enabled);
    if (style_kind == 1) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.88f, 0.67f, 0.24f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.96f, 0.77f, 0.34f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.76f, 0.56f, 0.17f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, echo_ui::kOnAccent);
    } else if (style_kind == 2) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.25f, 0.34f, 0.48f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.24f, 0.30f, 0.42f, 0.68f));
        ImGui::PushStyleColor(ImGuiCol_Text, echo_ui::kTextMuted);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.17f, 0.24f, 0.82f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.29f, 0.40f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.29f, 0.36f, 0.50f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, echo_ui::kText);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.08f, 0.5f));
    bool clicked = ImGui::Button(label, ImVec2(width, height));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    return clicked;
}

}  // namespace

// Procedural 64x64 RGBA window icon matching the launcher crystal/echo motif.
extern "C" void echo_set_window_icon(SDL_Window* win) {
    if (!win) return;
    constexpr int S = 64;
    std::vector<uint32_t> px(S * S, 0);

    auto blend = [&](int x, int y, float r, float g, float b, float a) {
        if (x < 0 || y < 0 || x >= S || y >= S || a <= 0.0f) return;
        a = std::clamp(a, 0.0f, 1.0f);
        uint32_t dst = px[y * S + x];
        float da = ((dst >> 24) & 0xFF) / 255.0f;
        float dr = ((dst >> 16) & 0xFF) / 255.0f;
        float dg = ((dst >> 8) & 0xFF) / 255.0f;
        float db = (dst & 0xFF) / 255.0f;
        float out_a = a + da * (1.0f - a);
        if (out_a <= 0.0f) return;
        float out_r = (r * a + dr * da * (1.0f - a)) / out_a;
        float out_g = (g * a + dg * da * (1.0f - a)) / out_a;
        float out_b = (b * a + db * da * (1.0f - a)) / out_a;
        uint32_t A = static_cast<uint32_t>(std::clamp(out_a, 0.0f, 1.0f) * 255.0f + 0.5f);
        uint32_t R = static_cast<uint32_t>(std::clamp(out_r, 0.0f, 1.0f) * 255.0f + 0.5f);
        uint32_t G = static_cast<uint32_t>(std::clamp(out_g, 0.0f, 1.0f) * 255.0f + 0.5f);
        uint32_t B = static_cast<uint32_t>(std::clamp(out_b, 0.0f, 1.0f) * 255.0f + 0.5f);
        px[y * S + x] = (A << 24) | (R << 16) | (G << 8) | B;
    };

    const float cx = (S - 1) * 0.5f;
    const float cy = (S - 1) * 0.5f;
    const float half = 29.0f;
    const float rad = 11.0f;

    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float fx = static_cast<float>(x);
            float fy = static_cast<float>(y);

            // Rounded-square SDF for icon badge background
            float qx = std::fabs(fx - cx) - (half - rad);
            float qy = std::fabs(fy - cy) - (half - rad);
            float sdf_bg = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) +
                           std::min(std::max(qx, qy), 0.0f) - rad;
            float bg_a = std::clamp(0.5f - sdf_bg, 0.0f, 1.0f);
            if (bg_a <= 0.0f) continue;

            // Subtle dark slate vertical gradient
            float t = fy / static_cast<float>(S - 1);
            blend(x, y, 0.08f - t * 0.03f, 0.11f - t * 0.04f, 0.18f - t * 0.05f, bg_a);

            // Soft golden border along badge edge
            float border_a = std::clamp(1.0f - std::fabs(sdf_bg + 1.2f) / 1.1f, 0.0f, 1.0f) * bg_a * 0.55f;
            blend(x, y, 0.94f, 0.76f, 0.34f, border_a);

            // Subtle concentric resonance ring
            float dist_c = std::hypot(fx - cx, fy - cy);
            float ring_a = std::clamp(1.0f - std::fabs(dist_c - 20.5f) / 1.1f, 0.0f, 1.0f) * bg_a * 0.28f;
            blend(x, y, 0.94f, 0.76f, 0.34f, ring_a);

            // Soft inner ambient glow
            float glow_a = std::clamp(1.0f - dist_c / 20.0f, 0.0f, 1.0f);
            glow_a = glow_a * glow_a * 0.22f * bg_a;
            blend(x, y, 0.95f, 0.78f, 0.36f, glow_a);

            // Two-tone crystal diamond motif
            float dx = std::fabs(fx - cx) / 12.5f;
            float dy = std::fabs(fy - cy) / 20.5f;
            float manh = dx + dy;
            float cryst_a = std::clamp((1.0f - manh) * 14.0f, 0.0f, 1.0f) * bg_a;
            if (cryst_a > 0.0f) {
                if (fx < cx) {
                    // Left lit facet (warm bright gold)
                    float shade = (fy < cy) ? 1.0f : 0.88f;
                    blend(x, y, 0.98f * shade, 0.84f * shade, 0.45f * shade, cryst_a);
                } else {
                    // Right shaded facet (deep amber gold)
                    float shade = (fy < cy) ? 0.84f : 0.68f;
                    blend(x, y, 0.90f * shade, 0.68f * shade, 0.26f * shade, cryst_a);
                }
            }
            // Crisp highlight outline on diamond
            float edge_a = std::clamp(1.0f - std::fabs(manh - 1.0f) * 18.0f, 0.0f, 1.0f) * bg_a * 0.65f;
            blend(x, y, 1.0f, 0.92f, 0.66f, edge_a);
        }
    }

    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
        px.data(), S, S, 32, S * 4, SDL_PIXELFORMAT_ARGB8888);
    if (surf) {
        SDL_SetWindowIcon(win, surf);
        SDL_FreeSurface(surf);
    }
}

extern "C" bool echo_run_launcher(const char* initial_game_dir, const char* reason,
                                  char* out_game_dir, size_t out_size) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) return false;
    }

    SDL_Window* win = SDL_CreateWindow("echo-recomp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1120, 660, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!win) return false;
    echo_set_window_icon(win);

    LauncherVk vk{};
    if (!init_vk(vk, win)) {
        shutdown_vk(vk);
        SDL_DestroyWindow(win);
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    echo_ui::UiFonts fonts = echo_ui::load_ui_fonts();
    ImGui_ImplSDL2_InitForVulkan(win);

    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_1;
    init.Instance = vk.instance;
    init.PhysicalDevice = vk.gpu;
    init.Device = vk.device;
    init.QueueFamily = vk.queue_family;
    init.Queue = vk.queue;
    init.RenderPass = vk.render_pass;
    init.MinImageCount = std::max<uint32_t>(2, static_cast<uint32_t>(vk.images.size()));
    init.ImageCount = std::max<uint32_t>(2, static_cast<uint32_t>(vk.images.size()));
    init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.DescriptorPoolSize = 8;
    ImGui_ImplVulkan_Init(&init);

    LauncherPaths paths = detect_paths();
    char game_buf[1024];
    snprintf(game_buf, sizeof(game_buf), "%s", (initial_game_dir && initial_game_dir[0]) ? initial_game_dir : "../game");
    char data_buf[1024];
    snprintf(data_buf, sizeof(data_buf), "%s", nier_data_dir().c_str());

    // The game as a .nup file: the file as it was the last time, and game_buf is the folder it's extracted to
    std::string nup_applied = load_nup_input();
    bool nup_mode = std::string(game_buf) == extracted_game_dir() || (!nup_applied.empty() && !dir_ok(game_buf));
    char folder_buf[1024], nup_buf[1024];
    snprintf(folder_buf, sizeof(folder_buf), "%s", nup_mode ? "" : game_buf);
    snprintf(nup_buf, sizeof(nup_buf), "%s", nup_applied.c_str());

    bool initial_lib_present = gamelib_present(game_buf);
    bool is_local_dev = is_local_dev_gamelib(game_buf);
    RebuildPlan plan = is_local_dev ? RebuildPlan{} : make_rebuild_plan(paths, initial_lib_present);
    bool initial_lib_outdated = initial_lib_present && !is_local_dev && plan.outdated;
    bool do_gen = is_local_dev ? !(dir_ok(paths.work_root + "/generated") && file_ok(paths.work_root + "/generated/main_table.c"))
                               : plan.do_gen;
    bool do_jt = is_local_dev ? do_gen : plan.do_jt;
    bool do_cmake = true;
    bool show_details = false;

    Page page = initial_lib_present ? Page::MAIN : Page::SETUP;
    BuildState state;
    if (reason && reason[0]) state.append(std::string(reason) + "\n");
    auto update_state = std::make_shared<UpdateCheckState>();
    start_update_check(update_state);

    float last_scale = 0.0f;
    bool quit = false;
    bool play = false;

    while (!quit && !play) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT) quit = true;
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) quit = true;
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE && page != Page::MAIN &&
                !state.running.load()) {
                page = Page::MAIN;
            }
        }
        if (quit) break;

        int dw = 0, dh = 0;
        SDL_Vulkan_GetDrawableSize(win, &dw, &dh);
        if (dw > 0 && dh > 0 && (static_cast<uint32_t>(dw) != vk.extent.width || static_cast<uint32_t>(dh) != vk.extent.height)) {
            vkDeviceWaitIdle(vk.device);
            destroy_swapchain(vk);
            create_swapchain(vk, win);
        }

        const float scale = std::clamp(vk.extent.height / 660.0f, 0.9f, 2.0f);
        if (std::fabs(scale - last_scale) > 0.04f) {
            apply_style(scale, fonts);
            last_scale = scale;
        }

        vkWaitForFences(vk.device, 1, &vk.fence, VK_TRUE, UINT64_MAX);
        uint32_t img_idx = 0;
        VkResult ar = vkAcquireNextImageKHR(vk.device, vk.swapchain, UINT64_MAX, vk.sem_acq, VK_NULL_HANDLE, &img_idx);
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) {
            vkDeviceWaitIdle(vk.device);
            destroy_swapchain(vk);
            create_swapchain(vk, win);
            continue;
        }
        vkResetFences(vk.device, 1, &vk.fence);

        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        const float W = static_cast<float>(vk.extent.width);
        const float H = static_cast<float>(vk.extent.height);
        draw_background(ImGui::GetBackgroundDrawList(), W, H);

        if (!state.running.load(std::memory_order_acquire)) {
            snprintf(game_buf, sizeof(game_buf), "%s", nup_mode ? extracted_game_dir().c_str() : folder_buf);
        }
        std::string val_msg;
        bool game_ok = validate_game_dir(game_buf, val_msg);
        char lib_path[1280];
        bool lib_ok = gamelib_find(game_buf, lib_path, sizeof(lib_path));
        bool ready = game_ok && lib_ok;
        bool busy = state.running.load(std::memory_order_acquire);
        bool lib_outdated = lib_ok && !busy && !is_local_dev_gamelib(game_buf) &&
                            !state.finished_ok.load(std::memory_order_acquire) && initial_lib_outdated;

        if (page == Page::MAIN) {
            // Left-aligned vertical start screen menu
            const float mx = W * 0.08f;
            const float my = H * 0.16f;
            const float btn_w = std::clamp(W * 0.25f, 250.0f, 340.0f);
            const float menu_w = std::max(btn_w + 48.0f, 440.0f * scale);
            const float btn_h = 46.0f * scale;

            ImGui::SetNextWindowPos(ImVec2(mx, my), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(menu_w, H * 0.76f), ImGuiCond_Always);
            ImGui::Begin("##main_menu", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove);

            echo_ui::push_bold(fonts);
            ImGui::SetWindowFontScale(2.0f);
            ImGui::TextColored(echo_ui::kText, "echo-recomp");
            ImGui::SetWindowFontScale(1.0f);
            echo_ui::pop_bold(fonts);

            ImGui::TextColored(echo_ui::kTextMuted, "Final Fantasy Resonance (v1.0.1)");
            ImGui::SameLine(0.0f, 10.0f * scale);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1.0f * scale);
            echo_ui::draw_badge(ECHO_VERSION, IM_COL32(238, 190, 82, 38), IM_COL32(246, 204, 112, 245), scale, 0.80f);
            if (update_state->has_update.load(std::memory_order_acquire)) {
                std::string tag;
                {
                    std::lock_guard<std::mutex> lk(update_state->mu);
                    tag = update_state->latest_tag;
                }
                if (!tag.empty()) {
                    ImGui::SameLine(0.0f, 8.0f * scale);
                    std::string badge = "Update: " + tag;
                    echo_ui::draw_badge(badge.c_str(), IM_COL32(89, 214, 143, 38), IM_COL32(120, 232, 168, 255), scale, 0.78f);
                }
            }
            ImGui::Dummy(ImVec2(0, 26.0f * scale));

            echo_ui::push_bold(fonts);
            if (menu_item_button("PLAY", 1, ready && !busy, btn_w, btn_h)) {
                play = true;
            }
            echo_ui::pop_bold(fonts);

            if (!ready) {
                ImGui::PushTextWrapPos(btn_w);
                ImGui::TextColored(echo_ui::kWarning, "Set up your game files to play.");
                ImGui::PopTextWrapPos();
            } else if (lib_outdated) {
                ImGui::PushTextWrapPos(menu_w - 24.0f);
                ImGui::TextColored(echo_ui::kWarning,
                                   "New version detected. Rebuild in GAME FILES to update, or click PLAY to launch the current build.");
                ImGui::PopTextWrapPos();
            }
            ImGui::Dummy(ImVec2(0, 6.0f * scale));

            if (menu_item_button("GAME FILES", 0, true, btn_w, btn_h)) {
                page = Page::SETUP;
            }
            ImGui::Dummy(ImVec2(0, 4.0f * scale));
            if (menu_item_button("SETTINGS", 0, true, btn_w, btn_h)) {
                page = Page::SETTINGS;
            }
            ImGui::Dummy(ImVec2(0, 10.0f * scale));
            if (menu_item_button("QUIT", 2, true, btn_w, btn_h * 0.86f)) {
                quit = true;
            }

            // Bottom-left compact status indicator
            ImGui::SetCursorPosY(H * 0.68f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 dot = ImGui::GetCursorScreenPos();
            dot.x += 6.0f * scale;
            dot.y += 9.0f * scale;
            ImU32 dot_col = ready ? IM_COL32(89, 214, 143, 255) : IM_COL32(242, 194, 92, 255);
            dl->AddCircleFilled(dot, 4.5f * scale, dot_col, 16);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 18.0f * scale);
            ImGui::TextColored(ready ? echo_ui::kSuccess : echo_ui::kWarning,
                               ready ? "Game files ready" : "Game files not set up");

            ImGui::End();

            // Bottom-right compact summary card showing current display/FPS profile
            if (W >= 820.0f && ready) {
                const float card_w = 248.0f * scale;
                ImGui::SetNextWindowPos(ImVec2(W - mx - card_w, H * 0.80f - 18.0f * scale), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(card_w, 0.0f), ImGuiCond_Always);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.12f, 0.62f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.38f, 0.52f, 0.28f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * scale, 12.0f * scale));
                ImGui::Begin("##main_summary", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                ImGui::SetWindowFontScale(0.84f);
                ImGui::TextColored(echo_ui::kTextDim, "CURRENT PROFILE");
                ImGui::SetWindowFontScale(0.92f);
                bool fs = echo_menu_fullscreen();
                bool u60 = flag_exists("60fps");
                ImGui::TextColored(echo_ui::kText, "%s  •  %s",
                                   fs ? "Borderless" : "Windowed",
                                   u60 ? "60 FPS" : "30 FPS");
                if (!fs) {
                    ImGui::TextColored(echo_ui::kTextMuted, "%d x %d", echo_menu_window_width(), echo_menu_window_height());
                } else {
                    ImGui::TextColored(echo_ui::kTextMuted, "Press F1 in-game for settings");
                }
                ImGui::SetWindowFontScale(1.0f);
                ImGui::End();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(2);
            }
        } else if (page == Page::SETUP) {
            const float cw = std::min(W - 48.0f, std::clamp(W * 0.72f, 580.0f * scale, 880.0f * scale));
            const float ch = show_details
                                 ? std::min(H - 48.0f, std::clamp(H * 0.86f, 520.0f * scale, 680.0f * scale))
                                 : std::min(H - 48.0f, std::clamp(H * 0.70f, 430.0f * scale, 530.0f * scale));
            ImGui::SetNextWindowPos(ImVec2(W * 0.5f, H * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(cw, ch), ImGuiCond_Always);
            ImGui::Begin("##setup_card", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse);

            echo_ui::push_bold(fonts);
            ImGui::SetWindowFontScale(1.38f);
            ImGui::TextColored(echo_ui::kText, "Game files");
            ImGui::SetWindowFontScale(1.0f);
            echo_ui::pop_bold(fonts);
            ImGui::PushTextWrapPos(cw - 48.0f);
            ImGui::SetWindowFontScale(0.92f);
            ImGui::TextColored(echo_ui::kTextMuted, "%s",
                               nup_mode ? "Choose your own Final Fantasy Resonance .nup file, with the v1.0.1 update inside. "
                                          "It's extracted once into the data folder (8.6 GB), then building runs once on "
                                          "your PC."
                                        : "Select the folder containing your extracted Final Fantasy Resonance v1.0.1 files "
                                          "(exefs and romfs). Building runs once on your PC.");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopTextWrapPos();
            ImGui::Spacing();

            ImGui::BeginDisabled(busy);
            if (ImGui::RadioButton("Extracted folder", !nup_mode)) nup_mode = false;
            ImGui::SameLine(0.0f, 24.0f * scale);
            if (ImGui::RadioButton(".nup file", nup_mode)) nup_mode = true;
            ImGui::Spacing();

            const float browse_w = 112.0f * scale;
            if (!nup_mode) {
                ImGui::TextColored(echo_ui::kText, "Game folder (exefs & romfs)");
                ImGui::PushItemWidth(-(browse_w + 14.0f * scale));
                ImGui::InputText("##game_dir", folder_buf, sizeof(folder_buf));
                ImGui::PopItemWidth();
                ImGui::SameLine();
                if (echo_ui::secondary_button("Browse...##game", ImVec2(browse_w, 0))) {
                    std::string picked = pick_directory_dialog("Choose Game Folder (with exefs and romfs)");
                    if (!picked.empty()) snprintf(folder_buf, sizeof(folder_buf), "%s", picked.c_str());
                }
            } else {
                ImGui::TextColored(echo_ui::kText, "Game file (.nup)");
                ImGui::PushItemWidth(-(browse_w + 14.0f * scale));
                ImGui::InputText("##game_nup", nup_buf, sizeof(nup_buf));
                ImGui::PopItemWidth();
                ImGui::SameLine();
                if (echo_ui::secondary_button("Browse...##nup", ImVec2(browse_w, 0))) {
                    std::string picked = pick_file_dialog("Choose the game (.nup)", "nup");
                    if (!picked.empty()) snprintf(nup_buf, sizeof(nup_buf), "%s", picked.c_str());
                }
            }
            ImGui::EndDisabled();

            const bool file_changed = nup_mode && nup_applied != nup_buf;
            ImGui::SetWindowFontScale(0.90f);
            if (!nup_mode || (game_ok && !file_changed)) {
                ImGui::TextColored(game_ok ? echo_ui::kSuccess : echo_ui::kWarning, "%s", val_msg.c_str());
            } else if (!nup_buf[0]) {
                ImGui::TextColored(echo_ui::kWarning, "Choose a .nup file with the game and its v1.0.1 update inside.");
            } else if (game_ok) {
                ImGui::TextColored(echo_ui::kWarning, "The file changed. Rebuild Game extracts it again.");
            } else if (dir_ok(game_buf) && !file_changed) {
                ImGui::TextColored(echo_ui::kWarning, "%s", val_msg.c_str());
            } else {
                ImGui::TextColored(echo_ui::kTextMuted, "Set up & Play extracts it and builds the game.");
            }
            ImGui::SetWindowFontScale(1.0f);

            ImGui::Spacing();
            ImGui::TextColored(echo_ui::kText, "Install / Data folder (library, saves, mods, settings)");
            ImGui::BeginDisabled(busy);
            ImGui::PushItemWidth(-(browse_w + 14.0f * scale));
            if (ImGui::InputText("##data_dir", data_buf, sizeof(data_buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                save_custom_data_dir(data_buf);
                if (paths.is_appimage || access(paths.tools_root.c_str(), W_OK) != 0) paths.work_root = data_buf;
            }
            ImGui::PopItemWidth();
            ImGui::SameLine();
            if (echo_ui::secondary_button("Browse...##data", ImVec2(browse_w, 0))) {
                std::string picked = pick_directory_dialog("Choose Install / Data Folder");
                if (!picked.empty()) {
                    snprintf(data_buf, sizeof(data_buf), "%s", picked.c_str());
                    save_custom_data_dir(data_buf);
                    if (paths.is_appimage || access(paths.tools_root.c_str(), W_OK) != 0) paths.work_root = data_buf;
                }
            }
            ImGui::EndDisabled();

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (busy || state.progress.load() > 0.0f) {
                ImGui::ProgressBar(state.progress.load(), ImVec2(-1, 22.0f * scale), "");
                ImGui::TextColored(state.failed.load() ? echo_ui::kDanger : echo_ui::kTextMuted,
                                   "%s", state.get_status().c_str());
                ImGui::Spacing();
            } else if (ready && lib_outdated) {
                ImGui::TextColored(echo_ui::kWarning,
                                   "Built with a different version. Rebuild to update, or click PLAY NOW to launch as-is.");
                ImGui::Spacing();
            } else if (ready) {
                ImGui::TextColored(echo_ui::kSuccess,
                                   "Your game is compiled and ready to play.");
                ImGui::Spacing();
            }

            if (state.failed.load(std::memory_order_relaxed)) show_details = true;

            // Action row: Back & Details on the left; Rebuild / PLAY NOW on the right
            const float act_h = 38.0f * scale;
            const float back_w = 92.0f * scale;
            const float det_w = 122.0f * scale;
            const float build_w = 148.0f * scale;
            const float play_w = 128.0f * scale;

            ImGui::BeginDisabled(busy);
            if (echo_ui::secondary_button("Back", ImVec2(back_w, act_h))) {
                page = Page::MAIN;
            }
            ImGui::EndDisabled();

            ImGui::SameLine();
            if (echo_ui::ghost_button(show_details ? "Hide log" : "Details & log", ImVec2(det_w, act_h))) {
                show_details = !show_details;
            }

            if (busy) {
                const float pad_r = ImGui::GetStyle().WindowPadding.x;
                const float right_x = cw - pad_r - 110.0f * scale;
                ImGui::SameLine();
                if (right_x > ImGui::GetCursorPosX() + 12.0f * scale) {
                    ImGui::SetCursorPosX(right_x);
                }
                if (echo_ui::secondary_button("Cancel", ImVec2(110.0f * scale, act_h))) {
                    state.cancel.store(true);
                    int pid = state.active_pid.load();
                    if (pid > 0) stop_process(pid);
                }
            } else {
                const float pad_r = ImGui::GetStyle().WindowPadding.x;
                const float right_total = build_w + (ready ? (10.0f * scale + play_w) : 0.0f);
                const float right_x = cw - pad_r - right_total;
                ImGui::SameLine();
                if (right_x > ImGui::GetCursorPosX() + 12.0f * scale) {
                    ImGui::SetCursorPosX(right_x);
                }

                ImGui::BeginDisabled(nup_mode ? !nup_buf[0] : !game_ok);
                const char* build_label = ready ? "Rebuild Game" : "Set up & Play";
                bool trigger_build = false;
                if (ready) {
                    // When already compiled, Rebuild is secondary so PLAY NOW stands out
                    trigger_build = echo_ui::secondary_button(build_label, ImVec2(build_w, act_h));
                } else {
                    echo_ui::push_bold(fonts);
                    trigger_build = echo_ui::primary_button(build_label, ImVec2(build_w, act_h));
                    echo_ui::pop_bold(fonts);
                }
                if (trigger_build) {
                    save_custom_data_dir(data_buf);
                    if (nup_mode) snprintf(game_buf, sizeof(game_buf), "%s", extracted_game_dir().c_str());
                    save_game_dir(game_buf);
                    if (paths.is_appimage || access(paths.tools_root.c_str(), W_OK) != 0) paths.work_root = data_buf;
                    show_details = false;
                    if (nup_mode) {
                        nup_applied = nup_buf;
                        save_nup_input(nup_applied);
                        start_nup_build_thread(state, paths, nup_applied, game_buf, do_gen, do_jt, do_cmake,
                                               plan.clean_all_obj, plan.clean_entry_obj);
                    } else {
                        start_build_thread(state, paths, game_buf, do_gen, do_jt, do_cmake,
                                           plan.clean_all_obj, plan.clean_entry_obj);
                    }
                }
                ImGui::EndDisabled();

                if (ready) {
                    ImGui::SameLine(0.0f, 10.0f * scale);
                    echo_ui::push_bold(fonts);
                    if (echo_ui::primary_button("PLAY NOW", ImVec2(play_w, act_h))) {
                        play = true;
                    }
                    echo_ui::pop_bold(fonts);
                }
            }

            if (show_details) {
                ImGui::Spacing();
                ImGui::BeginDisabled(busy);
                ImGui::Checkbox("Regenerate C code", &do_gen);
                ImGui::SameLine();
                ImGui::Checkbox("Resolve jump tables", &do_jt);
                ImGui::SameLine();
                ImGui::Checkbox("Compile library", &do_cmake);
                ImGui::EndDisabled();

                ImGui::SetWindowFontScale(0.86f);
                ImGui::TextDisabled("Log file: %s/launcher.log", nier_data_dir().c_str());
                ImGui::SetWindowFontScale(1.0f);
                ImGui::BeginChild("BuildLog", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
                echo_ui::push_mono(fonts);
                {
                    std::lock_guard lock(state.mu);
                    ImGui::TextUnformatted(state.log.c_str());
                    if (busy && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20.0f) ImGui::SetScrollHereY(1.0f);
                }
                echo_ui::pop_mono(fonts);
                ImGui::EndChild();
            }

            ImGui::End();
        } else if (page == Page::SETTINGS) {
            const float cw = std::min(W - 48.0f, std::clamp(W * 0.58f, 520.0f * scale, 680.0f * scale));
            ImGui::SetNextWindowPos(ImVec2(W * 0.5f, H * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(cw, 0.0f), ImGuiCond_Always);
            ImGui::Begin("##settings_card", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);

            echo_ui::push_bold(fonts);
            ImGui::SetWindowFontScale(1.38f);
            ImGui::TextColored(echo_ui::kText, "Settings");
            ImGui::SetWindowFontScale(1.0f);
            echo_ui::pop_bold(fonts);
            ImGui::SetWindowFontScale(0.92f);
            ImGui::TextColored(echo_ui::kTextMuted,
                               "Press F1 in game to adjust these and more anytime.");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            bool fs = echo_menu_fullscreen();
            if (echo_ui::setting_toggle_row("##l_fs", "Fullscreen Borderless",
                                            "Toggle with F11 or Alt+Enter while playing.",
                                            &fs, false, fonts, scale)) {
                echo_menu_set_fullscreen(fs);
            }

            // Window Resolution row (disabled when borderless fullscreen is active)
            {
                const float start_x = ImGui::GetCursorPosX();
                const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
                const float combo_w = std::min(220.0f * scale, avail * 0.48f);
                const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
                float row_y = ImGui::GetCursorPosY();
                ImGui::BeginDisabled(fs);
                echo_ui::draw_setting_label_col(
                    "Window Resolution",
                    fs ? "Applies in windowed mode only." : "Initial window size on launch.",
                    false, fonts, left_w, scale);
                float end_y = ImGui::GetCursorPosY();

                int cur_w = echo_menu_window_width();
                int cur_h = echo_menu_window_height();
                int cur_idx = -1;
                for (int i = 0; i < kNumResPresets; ++i) {
                    if (kResPresets[i].w == cur_w && kResPresets[i].h == cur_h) cur_idx = i;
                }
                char custom_lbl[64];
                const char* preview = (cur_idx >= 0) ? kResPresets[cur_idx].label : custom_lbl;
                if (cur_idx < 0) snprintf(custom_lbl, sizeof(custom_lbl), "%d x %d (Custom)", cur_w, cur_h);

                ImGui::SetCursorPos(ImVec2(start_x + avail - combo_w,
                                           row_y + std::max(0.0f, ((end_y - row_y) - 34.0f * scale) * 0.5f)));
                ImGui::SetNextItemWidth(combo_w);
                if (ImGui::BeginCombo("##l_res", preview)) {
                    for (int i = 0; i < kNumResPresets; ++i) {
                        bool sel = (i == cur_idx);
                        if (ImGui::Selectable(kResPresets[i].label, sel)) {
                            echo_menu_set_window_size(kResPresets[i].w, kResPresets[i].h);
                        }
                        if (sel) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 38.0f * scale) + 6.0f * scale));
                echo_ui::draw_row_divider();
                ImGui::Dummy(ImVec2(0, 6.0f * scale));
            }

            bool unlock60 = flag_exists("60fps");
            if (echo_ui::setting_toggle_row("##l_60fps", "Unlock 60 FPS",
                                            "Runs at 60 FPS instead of the Switch 30 FPS cap.",
                                            &unlock60, false, fonts, scale, false)) {
                set_flag_file("60fps", unlock60);
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            if (echo_ui::secondary_button("Back", ImVec2(104.0f * scale, 38.0f * scale))) {
                page = Page::MAIN;
            }

            ImGui::End();
        }

        ImGui::Render();

        vkResetCommandBuffer(vk.cmd, 0);
        VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(vk.cmd, &cbbi);

        VkClearValue clear{};
        clear.color = {{0.05f, 0.06f, 0.09f, 1.0f}};
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = vk.render_pass;
        rpbi.framebuffer = vk.fbs[img_idx];
        rpbi.renderArea = {{0, 0}, vk.extent};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;
        vkCmdBeginRenderPass(vk.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vk.cmd);
        vkCmdEndRenderPass(vk.cmd);
        vkEndCommandBuffer(vk.cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &vk.sem_acq;
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &vk.cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &vk.sem_ren;
        vkQueueSubmit(vk.queue, 1, &si, vk.fence);

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &vk.sem_ren;
        pi.swapchainCount = 1;
        pi.pSwapchains = &vk.swapchain;
        pi.pImageIndices = &img_idx;
        vkQueuePresentKHR(vk.queue, &pi);
    }

    if (state.running.load()) {
        state.cancel.store(true);
        int pid = state.active_pid.load();
        if (pid > 0) stop_process(pid);
    }

    vkDeviceWaitIdle(vk.device);
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    shutdown_vk(vk);
    SDL_DestroyWindow(win);

    if (play && out_game_dir && out_size > 0) {
        save_game_dir(game_buf);
        snprintf(out_game_dir, out_size, "%s", game_buf);
    }
    return play;
}

extern "C" bool echo_gamelib_needs_update(const char* game_dir, char* out_reason, size_t out_size) {
    if (!gamelib_present(game_dir)) return false;
    if (is_local_dev_gamelib(game_dir)) return false;
    LauncherPaths paths = detect_paths();
    if (gamelib_stamp_matches(paths)) return false;
    if (out_reason && out_size > 0) {
        snprintf(out_reason, out_size,
                 "Game library was built with an older version. Rebuild in GAME FILES to update, or click PLAY to launch the existing build.");
    }
    return true;
}

extern "C" int echo_prepare_headless(const char* game_c) {
    std::string game_dir = game_c ? game_c : "";
    auto wrong_input = [](const std::string& why) {
        fprintf(stdout, "wrong-input game %s\n", why.c_str());
        fflush(stdout);
        return 1;
    };

    BuildState state;
    const bool from_nup = is_nup_path(game_dir);
    if (from_nup) {
        try {
            bool extracted = false;
            extract_nup(state, game_dir, [&](float fraction, const char* text) {
                extracted = true;
                print_progress(fraction * kExtractShare, text);
            });
            if (extracted) g_progress_done_before = kExtractShare;
        } catch (const nup::Error& e) {
            return wrong_input(e.what());
        } catch (const std::exception& e) {
            fprintf(stderr, "Couldn't read the game file: %s\n", e.what());
            fflush(stderr);
            return 1;
        }
        game_dir = extracted_game_dir();
    }

    std::string msg;
    if (!validate_game_dir(game_dir, msg)) {
        if (from_nup) {
            return wrong_input("The game has to be v1.0.1, and this .nup doesn't have that update in it. Make the .nup "
                               "again with the update.");
        }
        return wrong_input(msg);
    }

    LauncherPaths paths = detect_paths();
    if (gamelib_present(game_dir.c_str()) && gamelib_stamp_matches(paths)) {
        save_game_dir(game_dir);
        print_progress(1.0f, "Already built");
        return 0;
    }

    bool lib_present = gamelib_present(game_dir.c_str());
    RebuildPlan plan = make_rebuild_plan(paths, lib_present);
    bool do_gen = plan.do_gen;
    bool do_jt = plan.do_jt;
    bool do_cmake = true;

    if (!run_build_sync(state, paths, game_dir, do_gen, do_jt, do_cmake,
                        plan.clean_all_obj, plan.clean_entry_obj, true)) {
        fprintf(stderr, "%s\n", state.get_status().c_str());
        fflush(stderr);
        return 1;
    }

    save_game_dir(game_dir);
    return 0;
}
