#include "nnsdk/nvn/menu.h"
#include "input_map.h"
#include "pad_style.h"

#include <SDL2/SDL.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>
#else
#include <dirent.h>
#include <dlfcn.h>
#include <sys/wait.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_vulkan.h"
#include "nnsdk/nvn/commands.h"
#include "nnsdk/nvn/flags.h"
#include "nnsdk/nvn/hud.h"
#include "nnsdk/nvn/nvn.h"
#include "nnsdk/runtime.h"
#include "../../plat.h"
#include "../../patch_loader.h"
#include "../../plugin_loader.h"
#include "../../ui_theme.h"

extern "C" {
extern char** g_launch_argv;
SDL_Window* hle_vi_get_window(void);
void hle_vi_request_toggle_fullscreen(void);
void hle_vi_request_window_size(int width, int height);
const char* echo_fs_mods_dir(void);
int echo_fs_mod_count(void);
const char* echo_fs_mod_name(int index);
bool echo_fs_mod_enabled(int index);
int echo_fs_mod_kind(int index);
void echo_fs_mod_set_enabled(int index, bool enabled);
void echo_fs_reload_mods(void);
void echo_fs_hotkeys_reload(void);
int echo_fs_hotkey_count(void);
const char* echo_fs_hotkey_mod(int index);
const char* echo_fs_hotkey_section(int index);
const char* echo_fs_hotkey_key(int index);
const char* echo_fs_hotkey_value(int index);
void echo_fs_hotkey_set(int index, const char* value);
}

namespace {

std::atomic<bool> g_open{false};
std::atomic<int> g_bind_hotkey_idx{-1};
std::atomic<int> g_bind_input_act{-1};
std::atomic<int> g_bind_input_kind{0};  // 0 = keyboard, 1 = controller
std::atomic<int> g_bind_cooldown{0};    // suppress B-close / L/R tab for a few frames after binding
std::vector<std::string> g_bind_pad_seq;
uint64_t g_bind_pad_held_mask = 0;
std::atomic<bool> g_focus_content_pending{false};
bool g_focus_footer_pending = false;
bool g_restore_content_nav_pending = false;
ImGuiID g_prev_content_nav_id = 0;
ImGuiID g_last_content_nav_id = 0;
ImGuiWindow* g_last_content_nav_win = nullptr;
int g_down_wait = 0;
std::atomic<bool> g_settings_loaded{false};
std::atomic<float> g_volume{1.0f};
std::atomic<bool> g_mute{false};
std::atomic<int> g_op_mode{1};  // 1 = Docked, 0 = Handheld
std::atomic<bool> g_fullscreen{true};
std::atomic<int> g_win_width{1280};
std::atomic<int> g_win_height{720};
std::atomic<int> g_render_scale{0};  // 0 = Auto (Switch dynamic), 50..250 = forced ScreenPercentage %
std::atomic<float> g_fsr_sharpness{0.25f};  // RCAS attenuation in stops (0.0 = sharpest, 1.0 = softest)
std::atomic<int> g_encounter_rate{100};  // 0..300% (step 25%), 100 = default Switch encounter rate
std::atomic<bool> g_cursor_memory{false};  // bypass FindListFirstIndex gate to remember battle commands
std::atomic<int> g_exp_rate{100};  // 0..300% (step 25%), 100 = default EXP rate
std::atomic<int> g_gil_rate{100};  // 0..300% (step 25%), 100 = default Gil rate
std::atomic<int> g_vision_xp_rate{100};  // 0..300% (step 25%), 100 = default Vision MR Point rate
std::atomic<int> g_fps_cap{0};           // 0 = Auto (30/60), >0 = target FPS cap, -1 = Unlimited
std::atomic<int> g_pad_style{0};         // 0 = Auto, 1 = Nintendo, 2 = PlayStation 5, 3 = PlayStation 4, 4 = Xbox

struct FpsCapPreset {
    const char* label;
    int fps;
};
constexpr FpsCapPreset kFpsCapPresets[] = {
    {"Auto (Switch / 60 FPS)", 0},
    {"30 FPS", 30},
    {"60 FPS", 60},
    {"90 FPS", 90},
    {"120 FPS", 120},
    {"Unlimited", -1},
};
constexpr int kNumFpsCapPresets = static_cast<int>(sizeof(kFpsCapPresets) / sizeof(kFpsCapPresets[0]));

constexpr const char* kPadStyleLabels[] = {"Auto (detect controller)", "Nintendo (A/B, X/Y)", "PlayStation 5", "PlayStation 4",
                                           "Xbox / PC (B/A, Y/X)"};
constexpr int kNumPadStyles = static_cast<int>(sizeof(kPadStyleLabels) / sizeof(kPadStyleLabels[0]));

void open_host_folder(const char* path) {
    if (!path || !path[0]) return;
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", path, nullptr, nullptr, SW_SHOWNORMAL);
#else
    pid_t pid = fork();
    if (pid == 0) {
        pid_t grand = fork();
        if (grand == 0) {
            execlp("xdg-open", "xdg-open", path, (char*)nullptr);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
#endif
}

struct RenderScalePreset {
    const char* label;
    int percent;
};
constexpr RenderScalePreset kRenderScalePresets[] = {
    {"Auto (Switch Dynamic)", 0},
    {"75%", 75},
    {"100% (Native 1080p / 720p)", 100},
    {"125%", 125},
    {"133% (1440p target)", 133},
    {"150%", 150},
    {"200% (4K target)", 200},
};
constexpr int kNumRenderScalePresets = static_cast<int>(sizeof(kRenderScalePresets) / sizeof(kRenderScalePresets[0]));

struct ResolutionPreset {
    const char* label;
    int width;
    int height;
};
constexpr ResolutionPreset kResolutionPresets[] = {
    {"1280 x 720 (HD)", 1280, 720},
    {"1920 x 1080 (Full HD)", 1920, 1080},
    {"2560 x 1440 (2K QHD)", 2560, 1440},
    {"3840 x 2160 (4K UHD)", 3840, 2160},
};
constexpr int kNumResolutionPresets = static_cast<int>(sizeof(kResolutionPresets) / sizeof(kResolutionPresets[0]));

std::mutex g_settings_mu;
std::mutex g_event_mu;
std::vector<SDL_Event> g_pending_events;

std::mutex g_vk_mu;
bool g_imgui_init = false;
VkFormat g_rp_format = VK_FORMAT_UNDEFINED;
VkRenderPass g_render_pass = VK_NULL_HANDLE;
VkExtent2D g_fb_extent{};
uint32_t g_swapchain_image_count = 0;
float g_last_scale = 0.0f;

struct ImageTarget {
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
};
std::unordered_map<uint64_t, ImageTarget> g_targets;

std::string data_dir() {
    const char* d = getenv("NIER_DATA");
    return (d && d[0]) ? std::string(d) : std::string(".");
}

std::string ini_path() {
    return data_dir() + "/echo_settings.ini";
}

bool flag_exists(const char* name) {
    std::string p = data_dir() + "/" + name;
    return access(p.c_str(), F_OK) == 0;
}

void set_flag_file(const char* name, bool present) {
    std::string p = data_dir() + "/" + name;
    if (present) {
        FILE* f = fopen(p.c_str(), "wb");
        if (f) fclose(f);
    } else {
        unlink(p.c_str());
    }
}

void load_settings_once() {
    if (g_settings_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_settings_mu);
    if (g_settings_loaded.load(std::memory_order_relaxed)) return;

    FILE* f = fopen(ini_path().c_str(), "rb");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            std::string key(line);
            const char* val = eq + 1;
            if (key == "volume") {
                float v = strtof(val, nullptr);
                g_volume.store(std::clamp(v, 0.0f, 1.0f), std::memory_order_relaxed);
            } else if (key == "mute") {
                g_mute.store(atoi(val) != 0, std::memory_order_relaxed);
            } else if (key == "operation_mode") {
                g_op_mode.store(atoi(val) ? 1 : 0, std::memory_order_relaxed);
            } else if (key == "fullscreen") {
                g_fullscreen.store(atoi(val) != 0, std::memory_order_relaxed);
            } else if (key == "window_width") {
                int w = atoi(val);
                if (w >= 320 && w <= 7680) g_win_width.store(w, std::memory_order_relaxed);
            } else if (key == "window_height") {
                int h = atoi(val);
                if (h >= 240 && h <= 4320) g_win_height.store(h, std::memory_order_relaxed);
            } else if (key == "render_scale") {
                int s = atoi(val);
                if (s == 0 || (s >= 50 && s <= 250)) g_render_scale.store(s, std::memory_order_relaxed);
            } else if (key == "fsr_sharpness") {
                float sh = strtof(val, nullptr);
                g_fsr_sharpness.store(std::clamp(sh, 0.0f, 1.0f), std::memory_order_relaxed);
            } else if (key == "encounter_rate") {
                int r = atoi(val);
                g_encounter_rate.store(std::clamp((r / 25) * 25, 0, 300), std::memory_order_relaxed);
            } else if (key == "cursor_memory") {
                g_cursor_memory.store(atoi(val) != 0, std::memory_order_relaxed);
            } else if (key == "exp_rate") {
                int r = atoi(val);
                g_exp_rate.store(std::clamp((r / 25) * 25, 0, 300), std::memory_order_relaxed);
            } else if (key == "gil_rate") {
                int r = atoi(val);
                g_gil_rate.store(std::clamp((r / 25) * 25, 0, 300), std::memory_order_relaxed);
            } else if (key == "vision_xp_rate") {
                int r = atoi(val);
                g_vision_xp_rate.store(std::clamp((r / 25) * 25, 0, 300), std::memory_order_relaxed);
            } else if (key == "fps_cap") {
                int cap = atoi(val);
                if (cap == -1 || cap == 0 || cap == 30 || cap == 60 || cap == 90 || cap == 120) {
                    g_fps_cap.store(cap, std::memory_order_relaxed);
                }
            } else if (key == "pad_style") {
                int ps = atoi(val);
                if (ps >= 0 && ps < kNumPadStyles) g_pad_style.store(ps, std::memory_order_relaxed);
            }
        }
        fclose(f);
    }
    g_settings_loaded.store(true, std::memory_order_release);
}

void save_settings() {
    std::lock_guard lock(g_settings_mu);
    std::string dir = data_dir();
    mkdir(dir.c_str(), 0755);
    FILE* f = fopen(ini_path().c_str(), "wb");
    if (!f) return;
    fprintf(f, "volume=%.3f\n", g_volume.load(std::memory_order_relaxed));
    fprintf(f, "mute=%d\n", g_mute.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "operation_mode=%d\n", g_op_mode.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "fullscreen=%d\n", g_fullscreen.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "window_width=%d\n", g_win_width.load(std::memory_order_relaxed));
    fprintf(f, "window_height=%d\n", g_win_height.load(std::memory_order_relaxed));
    fprintf(f, "render_scale=%d\n", g_render_scale.load(std::memory_order_relaxed));
    fprintf(f, "fsr_sharpness=%.2f\n", g_fsr_sharpness.load(std::memory_order_relaxed));
    fprintf(f, "encounter_rate=%d\n", g_encounter_rate.load(std::memory_order_relaxed));
    fprintf(f, "cursor_memory=%d\n", g_cursor_memory.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "exp_rate=%d\n", g_exp_rate.load(std::memory_order_relaxed));
    fprintf(f, "gil_rate=%d\n", g_gil_rate.load(std::memory_order_relaxed));
    fprintf(f, "vision_xp_rate=%d\n", g_vision_xp_rate.load(std::memory_order_relaxed));
    fprintf(f, "fps_cap=%d\n", g_fps_cap.load(std::memory_order_relaxed));
    fprintf(f, "pad_style=%d\n", g_pad_style.load(std::memory_order_relaxed));
    fclose(f);
}

int g_active_tab = 0;  // 0=Video, 1=Audio, 2=Gameplay, 3=Fixes, 4=Mods
echo_ui::UiFonts g_fonts{};

void apply_style(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14.0f;
    s.ChildRounding = 10.0f;
    s.FrameRounding = 8.0f;
    s.GrabRounding = 6.0f;
    s.PopupRounding = 8.0f;
    s.TabRounding = 7.0f;
    s.ScrollbarRounding = 8.0f;
    s.WindowBorderSize = 1.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.WindowPadding = ImVec2(0.0f, 0.0f);
    s.FramePadding = ImVec2(12.0f, 7.0f);
    s.ItemSpacing = ImVec2(10.0f, 8.0f);
    s.ScrollbarSize = 10.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.065f, 0.078f, 0.112f, 0.985f);
    c[ImGuiCol_ChildBg] = ImVec4(0.088f, 0.105f, 0.148f, 0.96f);
    c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.09f, 0.13f, 0.99f);
    c[ImGuiCol_Border] = ImVec4(0.32f, 0.38f, 0.52f, 0.28f);
    c[ImGuiCol_Text] = echo_ui::kText;
    c[ImGuiCol_TextDisabled] = echo_ui::kTextMuted;
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.19f, 0.24f, 0.33f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.18f, 0.25f, 0.95f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.28f, 0.40f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.36f, 0.52f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.23f, 0.33f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.29f, 0.36f, 0.50f, 1.00f);
    c[ImGuiCol_CheckMark] = echo_ui::kAccent;
    c[ImGuiCol_SliderGrab] = echo_ui::kAccentDim;
    c[ImGuiCol_SliderGrabActive] = echo_ui::kAccent;
    c[ImGuiCol_PlotHistogram] = echo_ui::kAccent;
    c[ImGuiCol_Separator] = ImVec4(0.32f, 0.38f, 0.52f, 0.24f);
    c[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.06f, 0.09f, 0.40f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.34f, 0.39f, 0.49f, 0.72f);
    c[ImGuiCol_ScrollbarGrabHovered] = echo_ui::kAccentDim;
    c[ImGuiCol_ScrollbarGrabActive] = echo_ui::kAccent;
    c[ImGuiCol_NavCursor] = ImVec4(0.41f, 0.75f, 1.00f, 0.95f);

    s.ScaleAllSizes(scale);
    ImGui::GetIO().FontGlobalScale = g_fonts.font_scale(scale);
}

void draw_section_label(const char* title, float scale, bool restart_all = false) {
    echo_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(echo_ui::kAccent, "%s", title);
    ImGui::SetWindowFontScale(1.0f);
    echo_ui::pop_bold(g_fonts);
    if (restart_all) {
        ImGui::SameLine(0.0f, 8.0f * scale);
        echo_ui::draw_badge("Restart", IM_COL32(238, 175, 62, 42), IM_COL32(246, 198, 102, 240), scale, 0.76f);
    }
    ImGui::Spacing();
    echo_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));
}

void draw_desc(const char* text) {
    ImGui::SetWindowFontScale(0.90f);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(echo_ui::kTextMuted, "%s", text);
    ImGui::PopTextWrapPos();
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
}

void draw_slider_int_row(const char* id, const char* title, const char* desc, int* step, int min_s, int max_s,
                         const char* fmt, bool needs_restart, float scale, bool* changed_out,
                         bool divider_after = true) {
    const float start_x = ImGui::GetCursorPosX();
    const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
    const float ctrl_w = std::min(210.0f * scale, avail * 0.44f);
    const float left_w = std::max(120.0f * scale, avail - ctrl_w - 16.0f * scale);
    float row_y = ImGui::GetCursorPosY();
    echo_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    if (ImGui::SliderInt(id, step, min_s, max_s, fmt)) {
        *changed_out = true;
    }
    // Allow direct D-Pad Left/Right adjustment when focused so gamepad users don't get stuck in slider edit mode.
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, true)) {
            *step = std::clamp(*step - 1, min_s, max_s);
            *changed_out = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true) ||
                   ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, true)) {
            *step = std::clamp(*step + 1, min_s, max_s);
            *changed_out = true;
        }
    }

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        echo_ui::draw_row_divider();
        ImGui::Dummy(ImVec2(0, 6.0f * scale));
    }
}

void draw_slider_float_row(const char* id, const char* title, const char* desc, float* val, float min_v, float max_v,
                           const char* fmt, bool needs_restart, float scale, bool* changed_out,
                           bool divider_after = true) {
    const float start_x = ImGui::GetCursorPosX();
    const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
    const float ctrl_w = std::min(210.0f * scale, avail * 0.44f);
    const float left_w = std::max(120.0f * scale, avail - ctrl_w - 16.0f * scale);
    float row_y = ImGui::GetCursorPosY();
    echo_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    if (ImGui::SliderFloat(id, val, min_v, max_v, fmt)) {
        *changed_out = true;
    }
    // Allow direct D-Pad Left/Right adjustment when focused so gamepad users don't get stuck in slider edit mode.
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        const float step = (max_v - min_v) * 0.05f;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, true)) {
            *val = std::clamp(*val - step, min_v, max_v);
            *changed_out = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true) ||
                   ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, true)) {
            *val = std::clamp(*val + step, min_v, max_v);
            *changed_out = true;
        }
    }

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        echo_ui::draw_row_divider();
        ImGui::Dummy(ImVec2(0, 6.0f * scale));
    }
}

bool draw_nav_button(const char* label, bool selected, float width, float height) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected) {
        dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), IM_COL32(42, 49, 68, 220), 8.0f);
        dl->AddRectFilled(ImVec2(p.x, p.y + 8.0f), ImVec2(p.x + 4.0f, p.y + height - 8.0f),
                          IM_COL32(242, 194, 87, 255), 2.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.25f, 0.35f, 0.55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.26f, 0.32f, 0.45f, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          selected ? ImVec4(0.95f, 0.76f, 0.34f, 1.00f) : ImVec4(0.86f, 0.87f, 0.90f, 1.00f));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.14f, 0.5f));
    bool clicked = ImGui::Button(label, ImVec2(width, height));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return clicked;
}

void destroy_targets_locked(VkDevice device) {
    for (auto& [k, t] : g_targets) {
        if (t.fb) vkDestroyFramebuffer(device, t.fb, nullptr);
        if (t.view) vkDestroyImageView(device, t.view, nullptr);
    }
    g_targets.clear();
}

bool create_render_pass_locked(VkDevice device, VkFormat format) {
    if (g_render_pass && g_rp_format == format) return true;
    destroy_targets_locked(device);
    if (g_render_pass) {
        vkDestroyRenderPass(device, g_render_pass, nullptr);
        g_render_pass = VK_NULL_HANDLE;
    }

    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    VkAttachmentReference color_ref{};
    color_ref.attachment = 0;
    color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = 0;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;

    if (vkCreateRenderPass(device, &rpci, nullptr, &g_render_pass) != VK_SUCCESS) {
        NVN_LOG("[menu] vkCreateRenderPass failed\n");
        return false;
    }
    g_rp_format = format;
    return true;
}

bool ensure_imgui_locked(nvn::VkContext* c, SDL_Window* win, VkFormat format, uint32_t img_count) {
    if (!create_render_pass_locked(c->device, format)) return false;

    if (g_imgui_init) {
        if (img_count > g_swapchain_image_count && img_count >= 2) {
            ImGui_ImplVulkan_SetMinImageCount(img_count);
            g_swapchain_image_count = img_count;
        }
        return true;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // keep ImGui layout stateless
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    g_fonts = echo_ui::load_ui_fonts();

    if (!ImGui_ImplSDL2_InitForVulkan(win)) {
        NVN_LOG("[menu] ImGui_ImplSDL2_InitForVulkan failed\n");
        ImGui::DestroyContext();
        return false;
    }

    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_1;
    init.Instance = c->instance;
    init.PhysicalDevice = c->gpu;
    init.Device = c->device;
    init.QueueFamily = c->queue_family;
    init.Queue = c->queue;
    init.RenderPass = g_render_pass;
    init.MinImageCount = std::max(img_count, 2u);
    init.ImageCount = std::max(img_count, 2u);
    init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.DescriptorPoolSize = 8;

    {
        std::lock_guard queue_lock(nvn::vk_queue_mutex());
        if (!ImGui_ImplVulkan_Init(&init)) {
            NVN_LOG("[menu] ImGui_ImplVulkan_Init failed\n");
            ImGui_ImplSDL2_Shutdown();
            ImGui::DestroyContext();
            return false;
        }
    }

    g_swapchain_image_count = init.ImageCount;
    g_imgui_init = true;
    g_last_scale = 0.0f;
    NVN_LOG("[menu] ImGui overlay initialized\n");
    return true;
}

ImageTarget* get_target_locked(VkDevice device, VkImage image, VkExtent2D extent, VkFormat format) {
    if (g_fb_extent.width != extent.width || g_fb_extent.height != extent.height) {
        destroy_targets_locked(device);
        g_fb_extent = extent;
    }
    uint64_t key = reinterpret_cast<uint64_t>(image);
    auto it = g_targets.find(key);
    if (it != g_targets.end()) return &it->second;

    ImageTarget t{};
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device, &vci, nullptr, &t.view) != VK_SUCCESS) return nullptr;

    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fci.renderPass = g_render_pass;
    fci.attachmentCount = 1;
    fci.pAttachments = &t.view;
    fci.width = extent.width;
    fci.height = extent.height;
    fci.layers = 1;
    if (vkCreateFramebuffer(device, &fci, nullptr, &t.fb) != VK_SUCCESS) {
        vkDestroyImageView(device, t.view, nullptr);
        return nullptr;
    }

    auto [ins, _] = g_targets.emplace(key, t);
    return &ins->second;
}

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                   VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                   VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void draw_menu_ui(SDL_Window* win, VkExtent2D extent) {
    // Stronger dark scrim over the game frame so menus stay crisp and readable.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)extent.width, (float)extent.height),
                                                  IM_COL32(5, 7, 11, 212));

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float margin = 28.0f * scale;
    const float max_w = std::max(320.0f, static_cast<float>(extent.width) - margin * 2.0f);
    const float max_h = std::max(240.0f, static_cast<float>(extent.height) - margin * 2.0f);
    const float w = std::min(max_w, std::clamp(extent.width * 0.72f, 680.0f * scale, 960.0f * scale));
    const float h = std::min(max_h, std::clamp(extent.height * 0.78f, 460.0f * scale, 650.0f * scale));
    const ImVec2 win_pos((extent.width - w) * 0.5f, (extent.height - h) * 0.5f);
    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);

    bool open = g_open.load(std::memory_order_relaxed);
    if (!ImGui::Begin("##echo_recomp_overlay", &open,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove)) {
        ImGui::End();
        if (!open) echo_menu_close();
        return;
    }

    const float sidebar_w = 188.0f * scale;
    const float footer_h = 52.0f * scale;
    const float body_h = h - footer_h;

    const char* tabs[] = {"Video", "Audio", "Gameplay", "Input", "Fixes", "Mods"};

    // Left navigation rail
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.048f, 0.058f, 0.088f, 0.99f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 20.0f * scale));
    ImGui::BeginChild("##sidebar", ImVec2(sidebar_w, body_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoNav);
    echo_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.06f);
    ImGui::TextColored(echo_ui::kAccent, "ECHO-RECOMP");
    ImGui::SetWindowFontScale(1.0f);
    echo_ui::pop_bold(g_fonts);
    ImGui::SetWindowFontScale(0.88f);
    ImGui::TextColored(echo_ui::kTextDim, "Settings  •  %s", ECHO_VERSION);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
    echo_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));

    constexpr int kNumTabs = 6;
    int next_tab = g_active_tab;
    int cooldown = g_bind_cooldown.load(std::memory_order_relaxed);
    if (cooldown > 0) g_bind_cooldown.store(cooldown - 1, std::memory_order_relaxed);
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
        g_bind_hotkey_idx.load(std::memory_order_relaxed) < 0 &&
        g_bind_input_act.load(std::memory_order_relaxed) < 0 &&
        cooldown == 0) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) {
            next_tab = (g_active_tab + kNumTabs - 1) % kNumTabs;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) {
            next_tab = (g_active_tab + 1) % kNumTabs;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !ImGui::IsAnyItemActive()) {
            open = false;
        }
    }
    const float btn_w = sidebar_w - 32.0f * scale;
    const float btn_h = 40.0f * scale;
    for (int i = 0; i < kNumTabs; ++i) {
        if (g_active_tab == i) echo_ui::push_bold(g_fonts);
        if (draw_nav_button(tabs[i], g_active_tab == i, btn_w, btn_h)) {
            next_tab = i;
        }
        if (g_active_tab == i) echo_ui::pop_bold(g_fonts);
        ImGui::Dummy(ImVec2(0, 2.0f * scale));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, 0.0f);

    // Subtle vertical divider between sidebar and content
    {
        ImVec2 sp = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(sp, ImVec2(sp.x, sp.y + body_h),
                                            IM_COL32(95, 110, 140, 58), 1.0f);
    }

    // Right content panel
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.065f, 0.078f, 0.112f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * scale, 20.0f * scale));
    ImGui::BeginChild("##content", ImVec2(w - sidebar_w, body_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    const bool force_focus = g_focus_content_pending.exchange(false, std::memory_order_acq_rel);
    bool focus_first_item = false;
    if (next_tab != g_active_tab) {
        g_active_tab = next_tab;
        ImGui::SetScrollY(0.0f);
        ImGui::SetWindowFocus();
        g_prev_content_nav_id = 0;
        g_last_content_nav_id = 0;
        g_last_content_nav_win = nullptr;
        g_down_wait = 0;
        focus_first_item = true;
    } else if (force_focus) {
        ImGui::SetScrollY(0.0f);
        ImGui::SetWindowFocus();
        g_prev_content_nav_id = 0;
        g_last_content_nav_id = 0;
        g_last_content_nav_win = nullptr;
        g_down_wait = 0;
        focus_first_item = true;
    }

    // Active tab header
    echo_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.36f);
    ImGui::TextColored(echo_ui::kText, "%s", tabs[g_active_tab]);
    ImGui::SetWindowFontScale(1.0f);
    echo_ui::pop_bold(g_fonts);
    ImGui::Dummy(ImVec2(0, 8.0f * scale));

    if (g_active_tab == 0) {
        // DISPLAY CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_display", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("DISPLAY", scale);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        Uint32 flags = win ? SDL_GetWindowFlags(win) : 0;
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (echo_ui::setting_toggle_row("##m_fs", "Fullscreen Borderless",
                                        "Switches between borderless desktop fullscreen and a resizable window (F11 / Alt+Enter).",
                                        &is_fs, false, g_fonts, scale)) {
            hle_vi_request_toggle_fullscreen();
        }

        // Window Resolution (disabled when fullscreen is active)
        {
            const float avail = ImGui::GetContentRegionAvail().x;
            const float combo_w = 215.0f * scale;
            const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
            char swap_info[128];
            if (is_fs) {
                snprintf(swap_info, sizeof(swap_info),
                         "Active swapchain: %ux%u. Applies in windowed mode only.",
                         extent.width, extent.height);
            } else {
                snprintf(swap_info, sizeof(swap_info), "Active swapchain: %ux%u.", extent.width, extent.height);
            }

            float row_y = ImGui::GetCursorPosY();
            ImGui::BeginDisabled(is_fs);
            echo_ui::draw_setting_label_col("Window Resolution", swap_info, false, g_fonts, left_w, scale);
            float end_y = ImGui::GetCursorPosY();

            int cur_w = g_win_width.load(std::memory_order_relaxed);
            int cur_h = g_win_height.load(std::memory_order_relaxed);
            int cur_idx = -1;
            for (int i = 0; i < kNumResolutionPresets; ++i) {
                if (kResolutionPresets[i].width == cur_w && kResolutionPresets[i].height == cur_h) {
                    cur_idx = i;
                    break;
                }
            }
            char custom_label[64];
            const char* preview = (cur_idx >= 0) ? kResolutionPresets[cur_idx].label : custom_label;
            if (cur_idx < 0) snprintf(custom_label, sizeof(custom_label), "%d x %d (Custom)", cur_w, cur_h);

            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + avail - combo_w,
                                       row_y + std::max(0.0f, ((end_y - row_y) - 34.0f * scale) * 0.5f)));
            ImGui::SetNextItemWidth(combo_w);
            if (ImGui::BeginCombo("##m_res", preview)) {
                for (int i = 0; i < kNumResolutionPresets; ++i) {
                    bool selected = (i == cur_idx);
                    if (ImGui::Selectable(kResolutionPresets[i].label, selected)) {
                        hle_vi_request_window_size(kResolutionPresets[i].width, kResolutionPresets[i].height);
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::SetCursorPosY(std::max(end_y, row_y + 38.0f * scale) + 2.0f * scale);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        ImGui::Dummy(ImVec2(0, 8.0f * scale));

        // PERFORMANCE & QUALITY CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_quality", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("PERFORMANCE & IMAGE QUALITY", scale);

        bool show_fps = !flag_exists("sin_fps");
        if (echo_ui::setting_toggle_row("##m_fps", "Performance Overlay",
                                        "Displays the top-right performance overlay (FPS, frametime, CPU, RAM, GPU, and VRAM).",
                                        &show_fps, false, g_fonts, scale)) {
            set_flag_file("sin_fps", !show_fps);
        }

        // FPS Limit combo (replaces the old redundant Unlock 60 FPS toggle)
        {
            const float avail = ImGui::GetContentRegionAvail().x;
            const float combo_w = 235.0f * scale;
            const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
            float row_y = ImGui::GetCursorPosY();
            echo_ui::draw_setting_label_col(
                "FPS Limit",
                "Controls frame rate limit and VSync mode. Values above 60 FPS (90/120/Unlimited) are experimental.",
                false, g_fonts, left_w, scale);
            float row_end_y = ImGui::GetCursorPosY();
            ImGui::SameLine(0.0f, 16.0f * scale);
            ImGui::SetCursorPosY(row_y + 2.0f * scale);
            ImGui::SetNextItemWidth(combo_w);
            int cur_cap = g_fps_cap.load(std::memory_order_relaxed);
            int cur_idx = 0;
            for (int i = 0; i < kNumFpsCapPresets; i++) {
                if (kFpsCapPresets[i].fps == cur_cap) {
                    cur_idx = i;
                    break;
                }
            }
            if (ImGui::BeginCombo("##m_fps_cap", kFpsCapPresets[cur_idx].label)) {
                for (int i = 0; i < kNumFpsCapPresets; i++) {
                    bool selected = (i == cur_idx);
                    if (ImGui::Selectable(kFpsCapPresets[i].label, selected)) {
                        int new_cap = kFpsCapPresets[i].fps;
                        g_fps_cap.store(new_cap, std::memory_order_release);
                        set_flag_file("60fps", new_cap == 60 || new_cap > 60 || new_cap < 0);
                        save_settings();
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetCursorPosY(std::max(row_end_y, ImGui::GetCursorPosY()) + 4.0f * scale);
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0, 4.0f * scale));
        }

        bool fsr_always = flag_exists("fsr_siempre");
        if (echo_ui::setting_toggle_row("##m_fsr", "Force Full FSR 1 (EASU + RCAS)",
                                        "Disables automatic mobile-style FSR downgrade so full upscaling stays active on desktop GPUs.",
                                        &fsr_always, false, g_fonts, scale)) {
            set_flag_file("fsr_siempre", fsr_always);
        }

        float sharp_pct = (1.0f - std::clamp(g_fsr_sharpness.load(std::memory_order_relaxed), 0.0f, 1.0f)) * 100.0f;
        bool sharp_changed = false;
        draw_slider_float_row("##m_sharp", "FSR Sharpness",
                              "AMD RCAS sharpening intensity (default 75%). Higher values are crisper but may add halos.",
                              &sharp_pct, 0.0f, 100.0f, "%.0f%%", false, scale, &sharp_changed);
        if (sharp_changed) {
            float stops = std::clamp(1.0f - (sharp_pct / 100.0f), 0.0f, 1.0f);
            g_fsr_sharpness.store(stops, std::memory_order_release);
            save_settings();
        }

        // Internal Resolution combo
        {
            const float avail = ImGui::GetContentRegionAvail().x;
            const float combo_w = 235.0f * scale;
            const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
            float row_y = ImGui::GetCursorPosY();
            echo_ui::draw_setting_label_col(
                "Internal Resolution",
                "Overrides UE5 ScreenPercentage (133% = 2300x1296 supersampling, 200% = 3456x1944).",
                true, g_fonts, left_w, scale);
            float end_y = ImGui::GetCursorPosY();

            int cur_scale = g_render_scale.load(std::memory_order_relaxed);
            int scale_idx = 0;
            for (int i = 0; i < kNumRenderScalePresets; ++i) {
                if (kRenderScalePresets[i].percent == cur_scale) {
                    scale_idx = i;
                    break;
                }
            }
            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + avail - combo_w,
                                       row_y + std::max(0.0f, ((end_y - row_y) - 34.0f * scale) * 0.5f)));
            ImGui::SetNextItemWidth(combo_w);
            if (ImGui::BeginCombo("##m_iscale", kRenderScalePresets[scale_idx].label)) {
                for (int i = 0; i < kNumRenderScalePresets; ++i) {
                    bool selected = (i == scale_idx);
                    if (ImGui::Selectable(kRenderScalePresets[i].label, selected)) {
                        g_render_scale.store(kRenderScalePresets[i].percent, std::memory_order_release);
                        save_settings();
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetCursorPosY(std::max(end_y, row_y + 38.0f * scale) + 6.0f * scale);
            echo_ui::draw_row_divider();
            ImGui::Dummy(ImVec2(0, 6.0f * scale));
        }

        // Console Mode combo
        {
            const float avail = ImGui::GetContentRegionAvail().x;
            const float combo_w = 235.0f * scale;
            const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
            float row_y = ImGui::GetCursorPosY();
            echo_ui::draw_setting_label_col(
                "Console Mode",
                "Selects the Switch operation profile reported to the game.",
                true, g_fonts, left_w, scale);
            float end_y = ImGui::GetCursorPosY();

            int op_mode = g_op_mode.load(std::memory_order_relaxed);
            const char* modes[] = {"Handheld (720p profile)", "Docked (1080p profile)"};
            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + avail - combo_w,
                                       row_y + std::max(0.0f, ((end_y - row_y) - 34.0f * scale) * 0.5f)));
            ImGui::SetNextItemWidth(combo_w);
            if (ImGui::Combo("##m_mode", &op_mode, modes, 2)) {
                g_op_mode.store(op_mode, std::memory_order_release);
                save_settings();
            }
            ImGui::SetCursorPosY(std::max(end_y, row_y + 38.0f * scale) + 2.0f * scale);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 1) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_audio", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("AUDIO OUTPUT", scale);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        float vol_pct = g_volume.load(std::memory_order_relaxed) * 100.0f;
        bool vol_changed = false;
        draw_slider_float_row("##m_vol", "Master Volume",
                              "Controls the SDL2 stereo downmix output volume in real time.",
                              &vol_pct, 0.0f, 100.0f, "%.0f%%", false, scale, &vol_changed);
        if (vol_changed) {
            g_volume.store(std::clamp(vol_pct / 100.0f, 0.0f, 1.0f), std::memory_order_release);
            save_settings();
        }

        bool mute = g_mute.load(std::memory_order_relaxed);
        if (echo_ui::setting_toggle_row("##m_mute", "Mute Audio",
                                        "Silences all game audio immediately without losing your volume level.",
                                        &mute, false, g_fonts, scale, false)) {
            g_mute.store(mute, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 2) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_gameplay", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("QUALITY OF LIFE", scale);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        int rate = g_encounter_rate.load(std::memory_order_relaxed);
        int step = std::clamp((rate + 12) / 25, 0, 12);
        char rate_fmt[32];
        snprintf(rate_fmt, sizeof(rate_fmt), step == 0 ? "0%% (Off)" : "%d%%", step * 25);
        bool ch_enc = false;
        draw_slider_int_row("##m_enc", "Random Encounter Rate",
                            "Scales random field encounter accumulation from 0% (disabled) to 300% in 25% steps. Story and boss battles are unaffected.",
                            &step, 0, 12, rate_fmt, false, scale, &ch_enc);
        if (ch_enc) {
            g_encounter_rate.store(step * 25, std::memory_order_release);
            save_settings();
        }

        bool cursor_mem = g_cursor_memory.load(std::memory_order_relaxed);
        if (echo_ui::setting_toggle_row("##m_cmem", "Battle Cursor Memory (Experimental)",
                                        "Remembers your previously selected skill or command across battle menus.",
                                        &cursor_mem, false, g_fonts, scale)) {
            g_cursor_memory.store(cursor_mem, std::memory_order_release);
            save_settings();
        }

        int exp_rate = g_exp_rate.load(std::memory_order_relaxed);
        int exp_step = std::clamp((exp_rate + 12) / 25, 0, 12);
        char exp_fmt[32];
        snprintf(exp_fmt, sizeof(exp_fmt), exp_step == 0 ? "0%% (Off)" : "%d%%", exp_step * 25);
        bool ch_exp = false;
        draw_slider_int_row("##m_exp", "EXP Rate",
                            "Multiplies battle EXP gained on top of the current difficulty setting.",
                            &exp_step, 0, 12, exp_fmt, false, scale, &ch_exp);
        if (ch_exp) {
            g_exp_rate.store(exp_step * 25, std::memory_order_release);
            save_settings();
        }

        int gil_rate = g_gil_rate.load(std::memory_order_relaxed);
        int gil_step = std::clamp((gil_rate + 12) / 25, 0, 12);
        char gil_fmt[32];
        snprintf(gil_fmt, sizeof(gil_fmt), gil_step == 0 ? "0%% (Off)" : "%d%%", gil_step * 25);
        bool ch_gil = false;
        draw_slider_int_row("##m_gil", "Gil Rate",
                            "Multiplies battle Gil gained on top of the current difficulty setting.",
                            &gil_step, 0, 12, gil_fmt, false, scale, &ch_gil);
        if (ch_gil) {
            g_gil_rate.store(gil_step * 25, std::memory_order_release);
            save_settings();
        }

        int vxp_rate = g_vision_xp_rate.load(std::memory_order_relaxed);
        int vxp_step = std::clamp((vxp_rate + 12) / 25, 0, 12);
        char vxp_fmt[32];
        snprintf(vxp_fmt, sizeof(vxp_fmt), vxp_step == 0 ? "0%% (Off)" : "%d%%", vxp_step * 25);
        bool ch_vxp = false;
        draw_slider_int_row("##m_vxp", "Vision XP Rate",
                            "Multiplies Vision Synchro / MR Point EXP gained on top of the current difficulty setting.",
                            &vxp_step, 0, 12, vxp_fmt, false, scale, &ch_vxp, false);
        if (ch_vxp) {
            g_vision_xp_rate.store(vxp_step * 25, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 3) {
        // Input tab: Controller Type + remappable keyboard/controller bindings
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_controller", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("CONTROLLER", scale, true);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }
        {
            const float avail = ImGui::GetContentRegionAvail().x;
            const float combo_w = 235.0f * scale;
            const float left_w = std::max(120.0f * scale, avail - combo_w - 16.0f * scale);
            float row_y = ImGui::GetCursorPosY();
            echo_ui::draw_setting_label_col(
                "Controller Type",
                "Overrides button pictures and A/B mapping for connected gamepads. Auto detects Nintendo, PlayStation "
                "and Xbox/PC controllers. On PlayStation and Xbox/PC the bottom button confirms.",
                false, g_fonts, left_w, scale);
            float style_end_y = ImGui::GetCursorPosY();
            ImGui::SameLine(0.0f, 16.0f * scale);
            ImGui::SetCursorPosY(row_y + 2.0f * scale);
            ImGui::SetNextItemWidth(combo_w);
            int cur_style = std::clamp(g_pad_style.load(std::memory_order_relaxed), 0, kNumPadStyles - 1);
            if (ImGui::BeginCombo("##m_pad_style", kPadStyleLabels[cur_style])) {
                for (int i = 0; i < kNumPadStyles; i++) {
                    bool selected = (i == cur_style);
                    if (ImGui::Selectable(kPadStyleLabels[i], selected)) {
                        g_pad_style.store(i, std::memory_order_release);
                        save_settings();
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetCursorPosY(std::max(style_end_y, ImGui::GetCursorPosY()));
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        ImGui::Dummy(ImVec2(0, 12.0f * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_input_bindings", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("CONTROLLER & KEYBOARD BINDINGS", scale, true);
        const int cur_pad_choice = std::clamp(g_pad_style.load(std::memory_order_relaxed), 0, kNumPadStyles - 1);
        PadStyle active_pad_style = PAD_STYLE_NINTENDO;
        bool active_pad_swap = false;
        pad_style_get_wanted(&active_pad_style, &active_pad_swap);
        const int shown_pad_style = (cur_pad_choice == 0) ? static_cast<int>(active_pad_style) : (cur_pad_choice - 1);
        const int bind_act = g_bind_input_act.load(std::memory_order_relaxed);
        const int bind_kind = g_bind_input_kind.load(std::memory_order_relaxed);
        const float avail_b = ImGui::GetContentRegionAvail().x;
        const float col_w = 155.0f * scale;
        const float label_w = std::max(120.0f * scale, avail_b - col_w * 2.0f - 20.0f * scale);

        ImGui::SetWindowFontScale(0.84f);
        ImGui::TextColored(echo_ui::kTextDim, "Action");
        ImGui::SameLine(label_w + 10.0f * scale);
        ImGui::TextColored(echo_ui::kTextDim, "Keyboard");
        ImGui::SameLine(label_w + col_w + 20.0f * scale);
        ImGui::TextColored(echo_ui::kTextDim, "Controller");
        ImGui::SetWindowFontScale(1.0f);
        echo_ui::draw_row_divider(0.20f);
        ImGui::Dummy(ImVec2(0, 4.0f * scale));

        for (int a = 0; a < INPUT_ACT_COUNT; ++a) {
            InputAction act = static_cast<InputAction>(a);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(echo_ui::kText, "%s", input_map_action_label(act));

            // Keyboard column
            ImGui::SameLine(label_w + 10.0f * scale);
            const bool wait_key = (bind_act == a && bind_kind == 0);
            char kb_lbl[64];
            if (wait_key) {
                snprintf(kb_lbl, sizeof(kb_lbl), "Press key...##ik_%d", a);
                ImGui::PushStyleColor(ImGuiCol_Button, echo_ui::kAccent);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
            } else {
                snprintf(kb_lbl, sizeof(kb_lbl), "%s##ik_%d", input_map_key_name(input_map_get_key(act)), a);
            }
            if (ImGui::Button(kb_lbl, ImVec2(col_w, 28.0f * scale))) {
                g_bind_hotkey_idx.store(-1, std::memory_order_release);
                if (wait_key) {
                    g_bind_input_act.store(-1, std::memory_order_release);
                } else {
                    g_bind_input_kind.store(0, std::memory_order_release);
                    g_bind_input_act.store(a, std::memory_order_release);
                }
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                input_map_set_key(act, 0);
                if (wait_key) g_bind_input_act.store(-1, std::memory_order_release);
            }
            if (wait_key) ImGui::PopStyleColor(2);

            // Controller column (skip WASD keyboard-only rows)
            ImGui::SameLine(label_w + col_w + 20.0f * scale);
            if (a >= INPUT_ACT_MOVE_UP) {
                ImGui::TextColored(echo_ui::kTextDim, "Left Stick");
            } else {
                const bool wait_pad = (bind_act == a && bind_kind == 1);
                char pb_lbl[64];
                if (wait_pad) {
                    snprintf(pb_lbl, sizeof(pb_lbl), "Press button...##ip_%d", a);
                    ImGui::PushStyleColor(ImGuiCol_Button, echo_ui::kAccent);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
                } else {
                    snprintf(pb_lbl, sizeof(pb_lbl), "%s##ip_%d",
                             input_map_pad_name_for_style(input_map_get_pad(act), shown_pad_style), a);
                }
                if (ImGui::Button(pb_lbl, ImVec2(col_w, 28.0f * scale))) {
                    g_bind_hotkey_idx.store(-1, std::memory_order_release);
                    if (wait_pad) {
                        g_bind_input_act.store(-1, std::memory_order_release);
                    } else {
                        g_bind_input_kind.store(1, std::memory_order_release);
                        g_bind_input_act.store(a, std::memory_order_release);
                    }
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    input_map_set_pad(act, INPUT_PAD_UNBOUND);
                    if (wait_pad) g_bind_input_act.store(-1, std::memory_order_release);
                }
                if (wait_pad) ImGui::PopStyleColor(2);
            }
            ImGui::Dummy(ImVec2(0, 2.0f * scale));
        }

        ImGui::Spacing();
        if (ImGui::Button("Reset Defaults##input_reset", ImVec2(150.0f * scale, 30.0f * scale))) {
            input_map_reset_defaults();
            g_bind_input_act.store(-1, std::memory_order_release);
        }
        ImGui::SameLine(0.0f, 12.0f * scale);
        ImGui::SetWindowFontScale(0.84f);
        ImGui::TextColored(echo_ui::kTextDim, "Click to rebind  •  Right-click to clear  •  Esc cancels");
        ImGui::SetWindowFontScale(1.0f);
        if (!input_map_face_buttons_default()) {
            ImGui::Spacing();
            draw_desc("Custom A/B/X/Y controller bindings override automatic Nintendo/Xbox face-button swap.");
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 4) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_fixes", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("GRAPHICS COMPATIBILITY FIXES", scale, true);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        bool fragdepth_fix = !flag_exists("sin_bias_fragdepth");
        if (echo_ui::setting_toggle_row("##m_fd", "FragDepth Prepass Match Fix",
                                        "Fixes black horizontal stripes and flickering on characters, guards, and Bahamut by simplifying (pdo*w)*(1/w) -> pdo in DepthReplacing shaders.",
                                        &fragdepth_fix, false, g_fonts, scale)) {
            set_flag_file("sin_bias_fragdepth", !fragdepth_fix);
        }

        bool fire_lod_fix = !flag_exists("sin_fix_fuego_lod");
        if (echo_ui::setting_toggle_row("##m_flod", "Fire Explicit LOD 0.0 Fix",
                                        "Replaces implicit LOD sampling on fire shaders with explicit LOD 0.0 to eliminate blocky maze-like cracks. Applies on shader compile.",
                                        &fire_lod_fix, false, g_fonts, scale, false)) {
            set_flag_file("sin_fix_fuego_lod", !fire_lod_fix);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 5) {
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }
        // Header row with folder path, Open Folder, and Refresh buttons
        {
            const float start_x = ImGui::GetCursorPosX();
            const float avail = std::max(200.0f * scale, ImGui::GetContentRegionAvail().x);
            const float open_w = 112.0f * scale;
            const float ref_w = 96.0f * scale;
            const float gap = 8.0f * scale;
            const float btns_w = open_w + gap + ref_w;
            ImGui::SetWindowFontScale(0.88f);
            ImGui::TextColored(echo_ui::kTextMuted, "Folder: %s", echo_fs_mods_dir());
            ImGui::SetWindowFontScale(1.0f);
            ImGui::SameLine();
            if (avail > btns_w + 40.0f * scale) {
                ImGui::SetCursorPosX(start_x + avail - btns_w);
            }
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 5.0f * scale);
            if (echo_ui::secondary_button("Open Folder", ImVec2(open_w, 30.0f * scale))) {
                open_host_folder(echo_fs_mods_dir());
            }
            ImGui::SameLine(0.0f, gap);
            if (echo_ui::secondary_button("Refresh", ImVec2(ref_w, 30.0f * scale))) {
                echo_fs_reload_mods();
            }
            ImGui::Dummy(ImVec2(0, 6.0f * scale));
        }

        const int count = echo_fs_mod_count();
        std::vector<int> layered_idx;
        std::vector<int> ue4ss_idx;
        std::vector<int> moghub_idx;
        for (int i = 0; i < count; i++) {
            int kind = echo_fs_mod_kind(i);
            if (kind == 1 || kind == 2) {
                ue4ss_idx.push_back(i);
            } else if (kind == 3) {
                moghub_idx.push_back(i);
            } else {
                layered_idx.push_back(i);
            }
        }

        // LayeredFS Mods card
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_mods_layered", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        char lfs_title[64];
        snprintf(lfs_title, sizeof(lfs_title), "LAYEREDFS MODS (%zu)", layered_idx.size());
        draw_section_label(lfs_title, scale, true);
        if (layered_idx.empty()) {
            draw_desc("No LayeredFS mods found. Place asset/romfs mods as <mod_name>/romfs/<path> or <mod_name>/<path>.");
        } else {
            for (size_t k = 0; k < layered_idx.size(); ++k) {
                int i = layered_idx[k];
                bool en = echo_fs_mod_enabled(i);
                char id[32];
                snprintf(id, sizeof(id), "##mod_%d", i);
                if (echo_ui::setting_toggle_row(id, echo_fs_mod_name(i), "File replacement (LayeredFS)",
                                                &en, false, g_fonts, scale, k + 1 < layered_idx.size())) {
                    echo_fs_mod_set_enabled(i, en);
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        ImGui::Dummy(ImVec2(0, 8.0f * scale));

        // UE4SS (Lua) Mods card
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_mods_ue4ss", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        char ue4ss_title[64];
        snprintf(ue4ss_title, sizeof(ue4ss_title), "UE4SS (LUA) MODS (%zu)", ue4ss_idx.size());
        draw_section_label(ue4ss_title, scale, true);
        if (ue4ss_idx.empty()) {
            draw_desc("No UE4SS Lua mods found. Place script mods with <mod_name>/Scripts/main.lua inside the mods folder.");
        } else {
            for (size_t k = 0; k < ue4ss_idx.size(); ++k) {
                int i = ue4ss_idx[k];
                bool en = echo_fs_mod_enabled(i);
                int kind = echo_fs_mod_kind(i);
                char id[32];
                snprintf(id, sizeof(id), "##mod_%d", i);
                const char* sub = (kind == 2) ? "UE4SS Lua script + LayeredFS assets" : "UE4SS Lua script";
                if (echo_ui::setting_toggle_row(id, echo_fs_mod_name(i), sub,
                                                &en, false, g_fonts, scale, k + 1 < ue4ss_idx.size())) {
                    echo_fs_mod_set_enabled(i, en);
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        // MogHub Plugins card (synced directly with MogHub/config.ini [Plugins])
        if (!moghub_idx.empty()) {
            ImGui::Dummy(ImVec2(0, 12.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_mods_moghub", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
            char mh_title[64];
            snprintf(mh_title, sizeof(mh_title), "MOGHUB PLUGINS (%zu)", moghub_idx.size());
            draw_section_label(mh_title, scale, true);
            for (size_t k = 0; k < moghub_idx.size(); ++k) {
                int i = moghub_idx[k];
                bool en = echo_fs_mod_enabled(i);
                char id[32];
                snprintf(id, sizeof(id), "##mod_%d", i);
                if (echo_ui::setting_toggle_row(id, echo_fs_mod_name(i), "MogHub plugin (MogHub/config.ini)",
                                                &en, false, g_fonts, scale, k + 1 < moghub_idx.size())) {
                    echo_fs_mod_set_enabled(i, en);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }

        // MogHub plugin hotkeys card (auto-discovered *Key entries from <mod>/config.ini)
        const int hk_count = echo_fs_hotkey_count();
        if (hk_count > 0) {
            ImGui::Dummy(ImVec2(0, 12.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_mods_hotkeys", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
            char hk_title[80];
            snprintf(hk_title, sizeof(hk_title), "MOD HOTKEYS (%d)", hk_count);
            draw_section_label(hk_title, scale, true);
            const int active_bind = g_bind_hotkey_idx.load(std::memory_order_relaxed);
            std::string prev_mod;
            for (int hi = 0; hi < hk_count; ++hi) {
                const char* mod_name = echo_fs_hotkey_mod(hi);
                const char* raw_key = echo_fs_hotkey_key(hi);
                const char* cur_val = echo_fs_hotkey_value(hi);
                if (prev_mod != mod_name) {
                    if (!prev_mod.empty()) ImGui::Dummy(ImVec2(0, 4.0f * scale));
                    ImGui::SetWindowFontScale(0.84f);
                    ImGui::TextColored(echo_ui::kAccent, "%s", mod_name);
                    ImGui::SetWindowFontScale(1.0f);
                    prev_mod = mod_name;
                }
                // Format key name: strip trailing "Key" and split camelCase (e.g. AutoBattlePadKey -> Auto Battle Pad)
                std::string label;
                size_t rlen = strlen(raw_key);
                if (rlen > 3) rlen -= 3;
                for (size_t ci = 0; ci < rlen; ++ci) {
                    char ch = raw_key[ci];
                    if (ci > 0 && std::isupper(static_cast<unsigned char>(ch)) &&
                        (std::islower(static_cast<unsigned char>(raw_key[ci - 1])) ||
                         (ci + 1 < rlen && std::islower(static_cast<unsigned char>(raw_key[ci + 1]))))) {
                        label.push_back(' ');
                    }
                    label.push_back(ch);
                }

                const bool is_listening = (active_bind == hi);
                const bool is_conflict = (cur_val && (strcasecmp(cur_val, "PAD_SELECT+PAD_START") == 0 ||
                                                      strcasecmp(cur_val, "PAD_START+PAD_SELECT") == 0));
                const float avail = ImGui::GetContentRegionAvail().x;
                const float clear_w = 64.0f * scale;
                const float bind_w = is_listening ? 190.0f * scale : 150.0f * scale;
                const float left_w = std::max(120.0f * scale, avail - bind_w - clear_w - 16.0f * scale);
                float row_y = ImGui::GetCursorPosY();
                std::string desc = is_conflict
                    ? "Conflicts with F1 menu toggle (Select+Start)."
                    : "Applies after restarting the game.";
                echo_ui::draw_setting_label_col(label.c_str(), desc.c_str(), hi == 0, g_fonts, left_w, scale);
                float row_end_y = ImGui::GetCursorPosY();

                ImGui::SameLine(0.0f, 8.0f * scale);
                ImGui::SetCursorPosY(row_y + 2.0f * scale);
                char btn_label[96];
                if (is_listening) {
                    if (!g_bind_pad_seq.empty()) {
                        std::string live;
                        for (size_t si = 0; si < g_bind_pad_seq.size(); ++si) {
                            if (si > 0) live += '+';
                            live += g_bind_pad_seq[si];
                        }
                        snprintf(btn_label, sizeof(btn_label), "%s...##hk_b_%d", live.c_str(), hi);
                    } else {
                        snprintf(btn_label, sizeof(btn_label), "Press key/pad...##hk_b_%d", hi);
                    }
                    ImGui::PushStyleColor(ImGuiCol_Button, echo_ui::kAccent);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
                } else {
                    const char* shown = (cur_val && cur_val[0]) ? cur_val : "NONE";
                    snprintf(btn_label, sizeof(btn_label), "%s##hk_b_%d", shown, hi);
                }
                if (ImGui::Button(btn_label, ImVec2(bind_w, 30.0f * scale))) {
                    if (is_listening) {
                        g_bind_hotkey_idx.store(-1, std::memory_order_release);
                        g_bind_pad_seq.clear();
                        g_bind_pad_held_mask = 0;
                    } else {
                        g_bind_hotkey_idx.store(hi, std::memory_order_release);
                        g_bind_pad_seq.clear();
                        g_bind_pad_held_mask = 0;
                    }
                }
                if (is_listening) ImGui::PopStyleColor(2);

                ImGui::SameLine(0.0f, 8.0f * scale);
                char clr_id[32];
                snprintf(clr_id, sizeof(clr_id), "Clear##hk_c_%d", hi);
                if (ImGui::Button(clr_id, ImVec2(clear_w, 30.0f * scale))) {
                    echo_fs_hotkey_set(hi, "NONE");
                    if (is_listening) {
                        g_bind_hotkey_idx.store(-1, std::memory_order_release);
                        g_bind_pad_seq.clear();
                        g_bind_pad_held_mask = 0;
                    }
                }
                ImGui::SetCursorPosY(std::max(row_end_y, ImGui::GetCursorPosY()));
                if (hi + 1 < hk_count && prev_mod == echo_fs_hotkey_mod(hi + 1)) {
                    ImGui::Spacing();
                }
            }
            if (active_bind >= 0) {
                ImGui::Spacing();
                draw_desc("Press a keyboard key (with optional Ctrl/Shift/Alt) or hold+press a controller combo, then release. Press Esc to cancel.");
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }

        if (count > 0) {
            ImGui::Spacing();
            draw_desc("Mods load in alphabetical order (later mods override earlier ones on file conflicts). Restart the game to apply changes.");
        }

        const int patch_count = patch_loader_count();
        if (patch_count > 0) {
            ImGui::Dummy(ImVec2(0, 12.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_mods_patches", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
            char pt_title[64];
            snprintf(pt_title, sizeof(pt_title), "PATCHES (%d)", patch_count);
            draw_section_label(pt_title, scale, true);
            for (int pi = 0; pi < patch_count; ++pi) {
                bool en = patch_loader_enabled(pi);
                int st = patch_loader_status(pi);
                const char* st_text = "Applied";
                if (st == ECHO_PATCH_DISABLED) st_text = "Disabled (restart to apply)";
                else if (st == ECHO_PATCH_MISMATCH) st_text = "Skipped: original bytes mismatch";
                else if (st == ECHO_PATCH_UNMAPPED) st_text = "Skipped: unmapped address";
                else if (st == ECHO_PATCH_INVALID) st_text = "Skipped: invalid patch entry";
                char desc_buf[320];
                snprintf(desc_buf, sizeof(desc_buf), "%s/%s  •  %s",
                         patch_loader_mod_name(pi), patch_loader_file_name(pi), st_text);
                char pid[32];
                snprintf(pid, sizeof(pid), "##patch_%d", pi);
                if (echo_ui::setting_toggle_row(pid, patch_loader_name(pi), desc_buf,
                                                &en, false, g_fonts, scale, pi + 1 < patch_count)) {
                    patch_loader_set_enabled(pi, en);
                }
            }
            ImGui::Spacing();
            draw_desc("Changes to individual patches take effect after restarting the game. Disable globally with ECHO_PATCHES=0.");
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }

        const int pcount = plugin_loader_count();
        if (pcount > 0) {
            ImGui::Dummy(ImVec2(0, 12.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_mods_native", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
            char np_title[64];
            snprintf(np_title, sizeof(np_title), "NATIVE PLUGINS (%d)", pcount);
            draw_section_label(np_title, scale, true);
            for (int i = 0; i < pcount; ++i) {
                ImGui::TextColored(echo_ui::kText, "%s  v%s", plugin_loader_name(i), plugin_loader_version(i));
                ImGui::SameLine(0.0f, 10.0f * scale);
                ImGui::SetWindowFontScale(0.84f);
                ImGui::TextColored(echo_ui::kTextMuted, "(%s)", plugin_loader_mod_name(i));
                ImGui::SetWindowFontScale(1.0f);

                const int opt_count = plugin_loader_option_count();
                for (int oi = 0; oi < opt_count; ++oi) {
                    const EchoPluginOption* opt = plugin_loader_option_get(oi);
                    if (!opt || opt->plugin_index != i || !opt->value) continue;
                    char oid[48];
                    snprintf(oid, sizeof(oid), "##popt_%d_%d", i, oi);
                    if (opt->kind == ECHO_OPT_TOGGLE) {
                        bool b = (*opt->value != 0);
                        if (echo_ui::setting_toggle_row(oid, opt->label, opt->desc, &b, false, g_fonts, scale)) {
                            *opt->value = b ? 1 : 0;
                            if (opt->on_change) opt->on_change(*opt->value);
                        }
                    } else if (opt->kind == ECHO_OPT_SLIDER_INT) {
                        int v = std::clamp(*opt->value, opt->min_val, opt->max_val);
                        bool ch = false;
                        draw_slider_int_row(oid, opt->label, opt->desc, &v, opt->min_val, opt->max_val,
                                            "%d", false, scale, &ch);
                        if (ch) {
                            *opt->value = v;
                            if (opt->on_change) opt->on_change(v);
                        }
                    }
                }
            }
            ImGui::Spacing();
            ImGui::SetWindowFontScale(0.84f);
            ImGui::TextColored(echo_ui::kWarning, "Warning: Native plugins execute arbitrary compiled C/C++ code with full system access.");
            ImGui::SetWindowFontScale(1.0f);
            draw_desc("Only install plugins from sources you trust. Disable globally with ECHO_PLUGINS=0.");
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
    }

    // Bottom breathing room inside scroll container
    ImGui::Dummy(ImVec2(0, 14.0f * scale));

    const bool content_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    const bool no_modal = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) && !ImGui::IsAnyItemActive();
    if (g_restore_content_nav_pending) {
        g_restore_content_nav_pending = false;
        if (g_last_content_nav_id != 0 && g_last_content_nav_win != nullptr) {
            ImGui::FocusWindow(g_last_content_nav_win);
            ImGui::SetFocusID(g_last_content_nav_id, g_last_content_nav_win);
            if (GImGui) {
                GImGui->NavCursorVisible = true;
                GImGui->NavHighlightItemUnderNav = true;
            }
        } else {
            ImGui::SetWindowFocus();
        }
        g_down_wait = 0;
    } else if (content_focused && no_modal) {
        const ImGuiID cur_nav = GImGui ? GImGui->NavId : 0;
        if (cur_nav != 0 && GImGui && GImGui->NavWindow) {
            g_last_content_nav_id = cur_nav;
            g_last_content_nav_win = GImGui->NavWindow;
        }
        if (g_down_wait > 0) {
            g_down_wait--;
            if (g_down_wait == 0 && cur_nav != 0 && cur_nav == g_prev_content_nav_id) {
                g_focus_footer_pending = true;
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, false)) {
            g_prev_content_nav_id = cur_nav;
            g_down_wait = 2;
        }
    } else {
        g_down_wait = 0;
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Footer bar with keycap hints and aligned action buttons
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y + body_h),
        ImVec2(ImGui::GetWindowPos().x + w, ImGui::GetWindowPos().y + body_h),
        IM_COL32(95, 110, 140, 62), 1.0f);

    const float hint_y = body_h + (footer_h - 22.0f * scale) * 0.5f;
    ImGui::SetCursorPos(ImVec2(20.0f * scale, hint_y));
    echo_ui::draw_keycap_hint("F1", "Toggle", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    echo_ui::draw_keycap_hint("Esc", "Close", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    echo_ui::draw_keycap_hint("F11", "Fullscreen", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    echo_ui::draw_keycap_hint("L/R", "Tabs", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    echo_ui::draw_keycap_hint("B", "Close", scale);

    const float btn_y = body_h + (footer_h - 34.0f * scale) * 0.5f;
    ImGui::SetCursorPos(ImVec2(w - 236.0f * scale, btn_y));
    if (g_focus_footer_pending) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        g_focus_footer_pending = false;
    }
    if (echo_ui::secondary_button("Restart", ImVec2(108.0f * scale, 34.0f * scale))) {
        if (g_launch_argv && g_launch_argv[0]) {
            fflush(NULL);
            plat_restart(g_launch_argv);
        }
    }
    const bool restart_focused = ImGui::IsItemFocused();
    ImGui::SetCursorPos(ImVec2(w - 118.0f * scale, btn_y));
    echo_ui::push_bold(g_fonts);
    if (echo_ui::primary_button("Close", ImVec2(98.0f * scale, 34.0f * scale))) {
        open = false;
    }
    const bool close_focused = ImGui::IsItemFocused();
    echo_ui::pop_bold(g_fonts);
    if ((restart_focused || close_focused) &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false) ||
         ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, false))) {
        g_restore_content_nav_pending = true;
    }

    ImGui::End();

    // Draw crisp outer frame border over child panels so sidebar/footer never mask rounded corners.
    {
        ImDrawList* fdl = ImGui::GetForegroundDrawList();
        const float rounding = 14.0f * scale;
        const ImVec2 p0 = win_pos;
        const ImVec2 p1(win_pos.x + w, win_pos.y + h);
        fdl->AddRect(ImVec2(p0.x - 1.0f, p0.y - 1.0f), ImVec2(p1.x + 1.0f, p1.y + 1.0f),
                     IM_COL32(0, 0, 0, 120), rounding + 1.0f, 0, 2.0f);
        fdl->AddRect(p0, p1, IM_COL32(118, 134, 168, 135), rounding, 0, 1.5f);
    }

    if (!open) echo_menu_close();
}

}  // namespace

extern "C" {

bool echo_menu_is_open(void) {
    return g_open.load(std::memory_order_acquire);
}

void echo_menu_toggle(void) {
    load_settings_once();
    bool prev = g_open.load(std::memory_order_relaxed);
    bool next = !prev;
    g_open.store(next, std::memory_order_release);
    if (next) {
        g_active_tab = 0;
        g_focus_content_pending.store(true, std::memory_order_release);
    }
    if (SDL_Window* win = hle_vi_get_window()) {
        Uint32 flags = SDL_GetWindowFlags(win);
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (next) {
            SDL_ShowCursor(SDL_ENABLE);
        } else if (is_fs) {
            SDL_ShowCursor(SDL_DISABLE);
        }
    }
    NVN_LOG("[menu] %s\n", next ? "opened" : "closed");
}

void echo_menu_close(void) {
    if (!g_open.exchange(false, std::memory_order_acq_rel)) return;
    if (SDL_Window* win = hle_vi_get_window()) {
        Uint32 flags = SDL_GetWindowFlags(win);
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (is_fs) SDL_ShowCursor(SDL_DISABLE);
    }
    NVN_LOG("[menu] closed\n");
}

void echo_menu_push_event(const void* sdl_event) {
    if (!sdl_event) return;
    std::lock_guard lock(g_event_mu);
    if (g_pending_events.size() < 256) {
        g_pending_events.push_back(*static_cast<const SDL_Event*>(sdl_event));
    }
}

bool echo_menu_is_binding(void) {
    return g_bind_hotkey_idx.load(std::memory_order_relaxed) >= 0 ||
           g_bind_input_act.load(std::memory_order_relaxed) >= 0;
}

float echo_menu_master_volume(void) {
    load_settings_once();
    if (g_mute.load(std::memory_order_relaxed)) return 0.0f;
    return g_volume.load(std::memory_order_relaxed);
}

int echo_menu_operation_mode(void) {
    load_settings_once();
    return g_op_mode.load(std::memory_order_relaxed);
}

bool echo_menu_fullscreen(void) {
    load_settings_once();
    return g_fullscreen.load(std::memory_order_relaxed);
}

void echo_menu_set_fullscreen(bool fullscreen) {
    load_settings_once();
    g_fullscreen.store(fullscreen, std::memory_order_release);
    save_settings();
}

int echo_menu_window_width(void) {
    load_settings_once();
    return g_win_width.load(std::memory_order_relaxed);
}

int echo_menu_window_height(void) {
    load_settings_once();
    return g_win_height.load(std::memory_order_relaxed);
}

void echo_menu_set_window_size(int width, int height) {
    if (width < 320 || width > 7680 || height < 240 || height > 4320) return;
    load_settings_once();
    g_win_width.store(width, std::memory_order_release);
    g_win_height.store(height, std::memory_order_release);
    save_settings();
}

int echo_menu_render_scale(void) {
    load_settings_once();
    return g_render_scale.load(std::memory_order_relaxed);
}

float echo_menu_fsr_sharpness(void) {
    load_settings_once();
    return g_fsr_sharpness.load(std::memory_order_relaxed);
}

int echo_menu_encounter_rate(void) {
    load_settings_once();
    return g_encounter_rate.load(std::memory_order_relaxed);
}

bool echo_menu_cursor_memory(void) {
    load_settings_once();
    return g_cursor_memory.load(std::memory_order_relaxed);
}

int echo_menu_exp_rate(void) {
    load_settings_once();
    return g_exp_rate.load(std::memory_order_relaxed);
}

int echo_menu_gil_rate(void) {
    load_settings_once();
    return g_gil_rate.load(std::memory_order_relaxed);
}

int echo_menu_vision_xp_rate(void) {
    load_settings_once();
    return g_vision_xp_rate.load(std::memory_order_relaxed);
}

int echo_menu_fps_cap(void) {
    load_settings_once();
    return g_fps_cap.load(std::memory_order_relaxed);
}

int echo_menu_pad_style(void) {
    load_settings_once();
    return g_pad_style.load(std::memory_order_relaxed);
}


}  // extern "C"

namespace nvn::menu {

// Lightweight process/system metrics sampler for the top-right performance overlay (updated every 500 ms).
struct PerfStats {
    int fps = 0;
    float frametime_ms = 0.0f;
    float cpu_pct = 0.0f;
    float ram_mb = 0.0f;
    int gpu_pct = -1;          // -1 = unavailable
    float vram_used_mb = -1.0f;
    float vram_total_mb = -1.0f;
    std::string gpu_name;
};

#ifdef _WIN32
struct WinGpuMonitor {
    bool initialized = false;
    HMODULE nvml = nullptr;
    void* nvml_dev = nullptr;
    int (*nvml_util)(void*, void*) = nullptr;
    int (*nvml_mem)(void*, void*) = nullptr;

    void init() {
        if (initialized) return;
        initialized = true;

        // NVIDIA NVML via LoadLibraryA (no link-time dependency).
        nvml = LoadLibraryA("nvml.dll");
        if (!nvml) {
            nvml = LoadLibraryA("C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
        }
        if (!nvml) return;
        auto nvml_init = reinterpret_cast<int (*)()>(GetProcAddress(nvml, "nvmlInit_v2"));
        auto nvml_get_handle =
            reinterpret_cast<int (*)(unsigned int, void**)>(GetProcAddress(nvml, "nvmlDeviceGetHandleByIndex_v2"));
        nvml_util = reinterpret_cast<int (*)(void*, void*)>(GetProcAddress(nvml, "nvmlDeviceGetUtilizationRates"));
        nvml_mem = reinterpret_cast<int (*)(void*, void*)>(GetProcAddress(nvml, "nvmlDeviceGetMemoryInfo"));
        if (!nvml_init || !nvml_get_handle || !nvml_util || !nvml_mem || nvml_init() != 0 ||
            nvml_get_handle(0, &nvml_dev) != 0) {
            FreeLibrary(nvml);
            nvml = nullptr;
            nvml_dev = nullptr;
            nvml_util = nullptr;
            nvml_mem = nullptr;
        }
    }

    void sample(PerfStats& stats) {
        init();
        if (nvml_dev && nvml_util && nvml_mem) {
            struct { unsigned int gpu, memory; } util{};
            struct { unsigned long long total, free, used; } mem{};
            if (nvml_util(nvml_dev, &util) == 0) {
                stats.gpu_pct = static_cast<int>(std::min<unsigned int>(util.gpu, 100));
            }
            if (nvml_mem(nvml_dev, &mem) == 0 && mem.total > 0) {
                stats.vram_used_mb = static_cast<float>(mem.used) / (1024.0f * 1024.0f);
                stats.vram_total_mb = static_cast<float>(mem.total) / (1024.0f * 1024.0f);
            }
        }
    }
};
#else
bool read_sysfs_u64(const std::string& path, unsigned long long* out) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    bool ok = (fscanf(f, "%llu", out) == 1);
    fclose(f);
    return ok;
}

struct LinuxGpuMonitor {
    bool initialized = false;
    std::string amd_dir;  // /sys/class/drm/cardN/device
    void* nvml = nullptr;
    void* nvml_dev = nullptr;
    int (*nvml_util)(void*, void*) = nullptr;
    int (*nvml_mem)(void*, void*) = nullptr;

    void init() {
        if (initialized) return;
        initialized = true;

        // 1. Check AMD amdgpu sysfs (zero overhead)
        if (DIR* d = opendir("/sys/class/drm")) {
            while (dirent* ent = readdir(d)) {
                if (strncmp(ent->d_name, "card", 4) != 0) continue;
                if (strchr(ent->d_name, '-') != nullptr) continue;  // skip card0-DP-1 etc.
                std::string dev = std::string("/sys/class/drm/") + ent->d_name + "/device";
                if (access((dev + "/gpu_busy_percent").c_str(), R_OK) == 0) {
                    amd_dir = dev;
                    break;
                }
            }
            closedir(d);
        }
        if (!amd_dir.empty()) return;

        // 2. Optional NVIDIA NVML via dlopen (no link-time dependency)
        nvml = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!nvml) return;
        auto nvml_init = reinterpret_cast<int (*)()>(dlsym(nvml, "nvmlInit_v2"));
        auto nvml_get_handle = reinterpret_cast<int (*)(unsigned int, void**)>(dlsym(nvml, "nvmlDeviceGetHandleByIndex_v2"));
        nvml_util = reinterpret_cast<int (*)(void*, void*)>(dlsym(nvml, "nvmlDeviceGetUtilizationRates"));
        nvml_mem = reinterpret_cast<int (*)(void*, void*)>(dlsym(nvml, "nvmlDeviceGetMemoryInfo"));
        if (!nvml_init || !nvml_get_handle || !nvml_util || !nvml_mem || nvml_init() != 0 ||
            nvml_get_handle(0, &nvml_dev) != 0) {
            dlclose(nvml);
            nvml = nullptr;
            nvml_dev = nullptr;
            nvml_util = nullptr;
            nvml_mem = nullptr;
        }
    }

    void sample(PerfStats& stats) {
        init();
        if (!amd_dir.empty()) {
            unsigned long long busy = 0, used = 0, total = 0;
            if (read_sysfs_u64(amd_dir + "/gpu_busy_percent", &busy)) {
                stats.gpu_pct = static_cast<int>(std::min<unsigned long long>(busy, 100));
            }
            if (read_sysfs_u64(amd_dir + "/mem_info_vram_used", &used) &&
                read_sysfs_u64(amd_dir + "/mem_info_vram_total", &total) && total > 0) {
                stats.vram_used_mb = static_cast<float>(used) / (1024.0f * 1024.0f);
                stats.vram_total_mb = static_cast<float>(total) / (1024.0f * 1024.0f);
            }
            return;
        }
        if (nvml_dev && nvml_util && nvml_mem) {
            struct { unsigned int gpu, memory; } util{};
            struct { unsigned long long total, free, used; } mem{};
            if (nvml_util(nvml_dev, &util) == 0) {
                stats.gpu_pct = static_cast<int>(std::min<unsigned int>(util.gpu, 100));
            }
            if (nvml_mem(nvml_dev, &mem) == 0 && mem.total > 0) {
                stats.vram_used_mb = static_cast<float>(mem.used) / (1024.0f * 1024.0f);
                stats.vram_total_mb = static_cast<float>(mem.total) / (1024.0f * 1024.0f);
            }
        }
    }
};
#endif

std::string shorten_gpu_name(const char* raw) {
    if (!raw || !raw[0]) return "Unknown GPU";
    std::string s(raw);
    const char* prefixes[] = {"NVIDIA GeForce ", "AMD Radeon ", "Intel(R) ", "Intel "};
    for (const char* p : prefixes) {
        size_t len = strlen(p);
        if (s.rfind(p, 0) == 0) {
            s.erase(0, len);
            break;
        }
    }
    size_t paren = s.find(" (RADV");
    if (paren != std::string::npos) s.resize(paren);
    if (s.size() > 24) s.resize(24);
    return s;
}

const PerfStats& sample_perf_stats(VkContext* vk_ctx) {
    static PerfStats stats{};
    static int64_t last_sample_ms = 0;
    static int64_t last_fps_ms = 0;
#ifdef _WIN32
    static uint64_t prev_sys = 0, prev_proc = 0;
    static WinGpuMonitor gpu_mon{};
#else
    static uint64_t prev_total = 0, prev_proc = 0;
    static LinuxGpuMonitor gpu_mon{};
#endif

    if (stats.gpu_name.empty() && vk_ctx && vk_ctx->props.deviceName[0]) {
        stats.gpu_name = shorten_gpu_name(vk_ctx->props.deviceName);
    }

    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    if (now_ms - last_fps_ms >= 200 || last_fps_ms == 0) {
        last_fps_ms = now_ms;
        stats.fps = nvn::hud::fps();
        stats.frametime_ms = nvn::hud::frametime_ms();
    }

    if (now_ms - last_sample_ms >= 500 || last_sample_ms == 0) {
        last_sample_ms = now_ms;
#ifdef _WIN32
        FILETIME ft_idle{}, ft_kern{}, ft_user{};
        FILETIME pt_create{}, pt_exit{}, pt_kern{}, pt_user{};
        if (GetSystemTimes(&ft_idle, &ft_kern, &ft_user) &&
            GetProcessTimes(GetCurrentProcess(), &pt_create, &pt_exit, &pt_kern, &pt_user)) {
            auto to_u64 = [](const FILETIME& ft) {
                return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
            };
            uint64_t sys = to_u64(ft_kern) + to_u64(ft_user);
            uint64_t proc = to_u64(pt_kern) + to_u64(pt_user);
            if (prev_sys > 0 && sys > prev_sys) {
                stats.cpu_pct = std::clamp(100.0f * static_cast<float>(proc - prev_proc) /
                                               static_cast<float>(sys - prev_sys),
                                           0.0f, 100.0f);
            }
            prev_sys = sys;
            prev_proc = proc;
        }
        PROCESS_MEMORY_COUNTERS pmc{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            stats.ram_mb = static_cast<float>(pmc.WorkingSetSize) / (1024.0f * 1024.0f);
        }
        gpu_mon.sample(stats);
#else
        uint64_t total = 0;
        if (FILE* f = fopen("/proc/stat", "r")) {
            unsigned long long u = 0, n = 0, s = 0, id = 0, io = 0, ir = 0, si = 0, st = 0;
            if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &id, &io, &ir, &si, &st) >= 4) {
                total = static_cast<uint64_t>(u + n + s + id + io + ir + si + st);
            }
            fclose(f);
        }
        uint64_t proc = 0;
        if (FILE* f = fopen("/proc/self/stat", "r")) {
            char buf[512];
            if (fgets(buf, sizeof(buf), f)) {
                char* rp = strrchr(buf, ')');
                if (rp) {
                    unsigned long long ut = 0, st = 0;
                    int matched = sscanf(rp + 2,
                                         "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu",
                                         &ut, &st);
                    if (matched == 2) proc = static_cast<uint64_t>(ut + st);
                }
            }
            fclose(f);
        }
        if (prev_total > 0 && total > prev_total) {
            stats.cpu_pct = std::clamp(100.0f * static_cast<float>(proc - prev_proc) /
                                           static_cast<float>(total - prev_total),
                                       0.0f, 100.0f);
        }
        prev_total = total;
        prev_proc = proc;

        if (FILE* f = fopen("/proc/self/status", "r")) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                unsigned long long kb = 0;
                if (sscanf(line, "VmRSS: %llu kB", &kb) == 1) {
                    stats.ram_mb = static_cast<float>(kb) / 1024.0f;
                    break;
                }
            }
            fclose(f);
        }
        gpu_mon.sample(stats);
#endif
    }
    return stats;
}

void draw_perf_overlay(VkContext* vk_ctx, VkExtent2D extent) {
    const PerfStats& st = sample_perf_stats(vk_ctx);
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float margin = 14.0f * scale;

    ImGui::SetNextWindowPos(ImVec2(static_cast<float>(extent.width) - margin, margin),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 8.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.067f, 0.098f, 0.84f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.36f, 0.43f, 0.58f, 0.42f));

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;

    if (ImGui::Begin("##echo_perf_hud", nullptr, kFlags)) {
        const ImVec4 fps_col = st.fps >= 55 ? ImVec4(0.34f, 0.88f, 0.48f, 1.0f)
                             : st.fps >= 29 ? ImVec4(0.95f, 0.78f, 0.28f, 1.0f)
                                            : ImVec4(0.95f, 0.34f, 0.30f, 1.0f);

        // Top line: big FPS + "FPS" + frametime ms
        if (g_fonts.bold) ImGui::PushFont(g_fonts.bold);
        ImGui::SetWindowFontScale(1.22f);
        ImGui::TextColored(fps_col, "%d", st.fps);
        ImGui::SetWindowFontScale(1.0f);
        if (g_fonts.bold) ImGui::PopFont();

        ImGui::SameLine(0.0f, 5.0f * scale);
        ImGui::SetWindowFontScale(0.84f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3.0f * scale);
        ImGui::TextColored(echo_ui::kTextMuted, "FPS");
        ImGui::SameLine(0.0f, 12.0f * scale);
        ImGui::TextColored(echo_ui::kText, "%.1f ms", st.frametime_ms);
        ImGui::SetWindowFontScale(1.0f);

        // Compact live frametime sparkline (last 60 frames)
        float ft[60] = {};
        const int n = nvn::hud::copy_frametimes(ft, 60);
        if (n > 1) {
            ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.09f, 0.11f, 0.16f, 0.70f));
            ImGui::PushStyleColor(ImGuiCol_PlotLines, fps_col);
            ImGui::PlotLines("##ft_plot", ft, n, 0, nullptr, 0.0f, 50.0f, ImVec2(196.0f * scale, 22.0f * scale));
            ImGui::PopStyleColor(2);
        }

        // Metrics rows: CPU / RAM, GPU % / VRAM, GPU name
        ImGui::SetWindowFontScale(0.80f);
        ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
        ImGui::TextColored(echo_ui::kTextMuted, "CPU");
        ImGui::SameLine(0.0f, 4.0f * scale);
        ImGui::TextColored(echo_ui::kText, "%.0f%%", st.cpu_pct);
        ImGui::SameLine(0.0f, 12.0f * scale);
        ImGui::TextColored(echo_ui::kTextMuted, "RAM");
        ImGui::SameLine(0.0f, 4.0f * scale);
        if (st.ram_mb >= 1024.0f) {
            ImGui::TextColored(echo_ui::kText, "%.1f GB", st.ram_mb / 1024.0f);
        } else {
            ImGui::TextColored(echo_ui::kText, "%.0f MB", st.ram_mb);
        }

        ImGui::TextColored(echo_ui::kTextMuted, "GPU");
        ImGui::SameLine(0.0f, 4.0f * scale);
        if (st.gpu_pct >= 0) {
            ImGui::TextColored(echo_ui::kText, "%d%%", st.gpu_pct);
        } else {
            ImGui::TextColored(echo_ui::kTextMuted, "N/A");
        }
        ImGui::SameLine(0.0f, 12.0f * scale);
        ImGui::TextColored(echo_ui::kTextMuted, "VRAM");
        ImGui::SameLine(0.0f, 4.0f * scale);
        if (st.vram_used_mb >= 0.0f && st.vram_total_mb > 0.0f) {
            if (st.vram_total_mb >= 1024.0f) {
                ImGui::TextColored(echo_ui::kText, "%.1f/%.1f GB",
                                   st.vram_used_mb / 1024.0f, st.vram_total_mb / 1024.0f);
            } else {
                ImGui::TextColored(echo_ui::kText, "%.0f/%.0f MB", st.vram_used_mb, st.vram_total_mb);
            }
        } else {
            ImGui::TextColored(echo_ui::kTextMuted, "N/A");
        }

        ImGui::TextColored(echo_ui::kTextMuted, "%s", st.gpu_name.c_str());
        ImGui::SetWindowFontScale(1.0f);
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

static const char* sdl_pad_btn_to_moghub(int button) {
    switch (button) {
    case SDL_CONTROLLER_BUTTON_A:             return "PAD_A";
    case SDL_CONTROLLER_BUTTON_B:             return "PAD_B";
    case SDL_CONTROLLER_BUTTON_X:             return "PAD_X";
    case SDL_CONTROLLER_BUTTON_Y:             return "PAD_Y";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  return "PAD_LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "PAD_RB";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK:     return "PAD_L3";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK:    return "PAD_R3";
    case SDL_CONTROLLER_BUTTON_BACK:          return "PAD_SELECT";
    case SDL_CONTROLLER_BUTTON_START:         return "PAD_START";
    case SDL_CONTROLLER_BUTTON_DPAD_UP:       return "PAD_UP";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     return "PAD_DOWN";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     return "PAD_LEFT";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    return "PAD_RIGHT";
    default: return nullptr;
    }
}

static bool sdl_key_to_moghub(const SDL_Keysym& ks, char* out, size_t cap) {
    SDL_Scancode sc = ks.scancode;
    if (sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL ||
        sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT ||
        sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT ||
        sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI) {
        return false;
    }
    char key[16] = "";
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        snprintf(key, sizeof(key), "%c", 'A' + (sc - SDL_SCANCODE_A));
    } else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        snprintf(key, sizeof(key), "%c", '1' + (sc - SDL_SCANCODE_1));
    } else if (sc == SDL_SCANCODE_0) {
        snprintf(key, sizeof(key), "0");
    } else if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) {
        snprintf(key, sizeof(key), "F%d", 1 + (sc - SDL_SCANCODE_F1));
    } else {
        return false;
    }
    std::string spec;
    if (ks.mod & KMOD_CTRL)  spec += "CTRL+";
    if (ks.mod & KMOD_SHIFT) spec += "SHIFT+";
    if (ks.mod & KMOD_ALT)   spec += "ALT+";
    spec += key;
    snprintf(out, cap, "%s", spec.c_str());
    return true;
}

static void handle_bind_event(const SDL_Event& ev) {
    int in_act = g_bind_input_act.load(std::memory_order_relaxed);
    if (in_act >= 0) {
        int kind = g_bind_input_kind.load(std::memory_order_relaxed);
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
            if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                g_bind_input_act.store(-1, std::memory_order_release);
                g_bind_cooldown.store(4, std::memory_order_release);
                return;
            }
            if (kind == 0) {
                input_map_set_key(static_cast<InputAction>(in_act), static_cast<int>(ev.key.keysym.scancode));
                g_bind_input_act.store(-1, std::memory_order_release);
                g_bind_cooldown.store(4, std::memory_order_release);
            }
        } else if (kind == 1 && ev.type == SDL_CONTROLLERBUTTONDOWN) {
            input_map_set_pad(static_cast<InputAction>(in_act), static_cast<int>(ev.cbutton.button));
            g_bind_input_act.store(-1, std::memory_order_release);
            g_bind_cooldown.store(4, std::memory_order_release);
        } else if (kind == 1 && ev.type == SDL_CONTROLLERAXISMOTION && ev.caxis.value > 20000) {
            if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
                input_map_set_pad(static_cast<InputAction>(in_act), INPUT_PAD_LT);
                g_bind_input_act.store(-1, std::memory_order_release);
                g_bind_cooldown.store(4, std::memory_order_release);
            } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                input_map_set_pad(static_cast<InputAction>(in_act), INPUT_PAD_RT);
                g_bind_input_act.store(-1, std::memory_order_release);
                g_bind_cooldown.store(4, std::memory_order_release);
            }
        }
        return;
    }

    int idx = g_bind_hotkey_idx.load(std::memory_order_relaxed);
    if (idx < 0) return;

    if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
        if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_bind_hotkey_idx.store(-1, std::memory_order_release);
            g_bind_pad_seq.clear();
            g_bind_pad_held_mask = 0;
            return;
        }
        char spec[64];
        if (sdl_key_to_moghub(ev.key.keysym, spec, sizeof(spec))) {
            echo_fs_hotkey_set(idx, spec);
            g_bind_hotkey_idx.store(-1, std::memory_order_release);
            g_bind_pad_seq.clear();
            g_bind_pad_held_mask = 0;
        }
    } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
        const char* tok = sdl_pad_btn_to_moghub(ev.cbutton.button);
        if (tok && ev.cbutton.button < 32) {
            uint64_t bit = 1ull << ev.cbutton.button;
            if (!(g_bind_pad_held_mask & bit)) {
                g_bind_pad_held_mask |= bit;
                if (g_bind_pad_seq.size() < 4) {
                    g_bind_pad_seq.emplace_back(tok);
                }
            }
        }
    } else if (ev.type == SDL_CONTROLLERBUTTONUP) {
        if (ev.cbutton.button < 32) {
            g_bind_pad_held_mask &= ~(1ull << ev.cbutton.button);
        }
        if (g_bind_pad_held_mask == 0 && !g_bind_pad_seq.empty()) {
            std::string spec;
            for (size_t i = 0; i < g_bind_pad_seq.size(); ++i) {
                if (i > 0) spec += '+';
                spec += g_bind_pad_seq[i];
            }
            echo_fs_hotkey_set(idx, spec.c_str());
            g_bind_hotkey_idx.store(-1, std::memory_order_release);
            g_bind_pad_seq.clear();
        }
    } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
            int bit_idx = (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) ? 40 : 41;
            const char* tok = (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) ? "PAD_LT" : "PAD_RT";
            uint64_t bit = 1ull << bit_idx;
            if (ev.caxis.value > 16000 && !(g_bind_pad_held_mask & bit)) {
                g_bind_pad_held_mask |= bit;
                if (g_bind_pad_seq.size() < 4) {
                    g_bind_pad_seq.emplace_back(tok);
                }
            } else if (ev.caxis.value < 8000 && (g_bind_pad_held_mask & bit)) {
                g_bind_pad_held_mask &= ~bit;
                if (g_bind_pad_held_mask == 0 && !g_bind_pad_seq.empty()) {
                    std::string spec;
                    for (size_t i = 0; i < g_bind_pad_seq.size(); ++i) {
                        if (i > 0) spec += '+';
                        spec += g_bind_pad_seq[i];
                    }
                    echo_fs_hotkey_set(idx, spec.c_str());
                    g_bind_hotkey_idx.store(-1, std::memory_order_release);
                    g_bind_pad_seq.clear();
                }
            }
        }
    }
}

void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format) {
    const bool menu_open = g_open.load(std::memory_order_acquire);
    const bool show_hud = !flag_exists("sin_fps");
    if (!menu_open) {
        // Keep queue empty while closed
        std::lock_guard lock(g_event_mu);
        g_pending_events.clear();
    }
    if (!menu_open && !show_hud) return;

    load_settings_once();
    VkContext* c = vk();
    SDL_Window* win = hle_vi_get_window();
    if (!c || !win || !image || extent.width == 0 || extent.height == 0) return;

    std::lock_guard vk_lock(g_vk_mu);
    if (!ensure_imgui_locked(c, win, format, 3)) return;

    ImageTarget* target = get_target_locked(c->device, image, extent, format);
    if (!target) return;

    if (menu_open) {
        // Drain queued SDL events on the render thread
        std::vector<SDL_Event> events;
        {
            std::lock_guard lock(g_event_mu);
            events.swap(g_pending_events);
        }
        for (const SDL_Event& ev : events) {
            if ((g_bind_hotkey_idx.load(std::memory_order_relaxed) >= 0 ||
                 g_bind_input_act.load(std::memory_order_relaxed) >= 0) &&
                (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP ||
                 ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP ||
                 ev.type == SDL_CONTROLLERAXISMOTION)) {
                handle_bind_event(ev);
                continue;
            }
            ImGui_ImplSDL2_ProcessEvent(&ev);
        }
    }

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    if (std::fabs(scale - g_last_scale) > 0.05f) {
        apply_style(scale);
        g_last_scale = scale;
    }

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    if (show_hud) {
        draw_perf_overlay(c, extent);
    }
    if (menu_open) {
        draw_menu_ui(win, extent);
    }

    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();
    if (!draw_data || draw_data->CmdListsCount == 0) return;

    image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = g_render_pass;
    rpbi.framebuffer = target->fb;
    rpbi.renderArea = {{0, 0}, extent};
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    ImGui_ImplVulkan_RenderDrawData(draw_data, cmd);

    vkCmdEndRenderPass(cmd);
}

void reset() {
    std::lock_guard vk_lock(g_vk_mu);
    VkContext* c = vk();
    if (!c) return;
    destroy_targets_locked(c->device);
    g_fb_extent = {};
}

void shutdown() {
    std::lock_guard vk_lock(g_vk_mu);
    VkContext* c = vk();
    if (c) {
        destroy_targets_locked(c->device);
    }
    if (g_imgui_init) {
        if (c) {
            std::lock_guard queue_lock(vk_queue_mutex());
            vkQueueWaitIdle(c->queue);
        }
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        g_imgui_init = false;
    }
    if (c && g_render_pass) {
        vkDestroyRenderPass(c->device, g_render_pass, nullptr);
        g_render_pass = VK_NULL_HANDLE;
    }
    g_rp_format = VK_FORMAT_UNDEFINED;
    g_fb_extent = {};
}

}  // namespace nvn::menu
