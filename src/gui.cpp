#include "gui.hpp"
#include "gui_theme.hpp"
#include "gui_widgets.hpp"
#include "audio.hpp"
#include "combat.hpp"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>
#include <cstdio>
#include <ctime>
#include <chrono>
#include <cstring>
#include <cmath>
#include <cstdlib>

// Left and Right used to be two tabs distinguished only by an arrow. Their controls are now two
// dropdowns inside Advanced, which frees the row and gives the icon a meaning of its own.
static const char* TAB_NAMES[] = { "Home", "Mod", "Settings", "Advanced", "Macros", "Analytics" };
static const OxIcon TAB_ICONS[] = { OxIcon::Home, OxIcon::Globe, OxIcon::Sliders,
                                    OxIcon::Terminal, OxIcon::List, OxIcon::Chart };
static const int TAB_COUNT = 6;

static char s_font_path[256]   = "";
static float s_font_scale      = 0.0f;

// Status/progress text was a pale mint that only reads on the dark theme.
static ImVec4 ok_text_color() {
    return ox_is_light() ? ImVec4(0.09f, 0.42f, 0.19f, 1.0f) : ImVec4(0.55f, 0.90f, 0.65f, 1.0f);
}

static bool same_profile(const ClickerProfile& a, const ClickerProfile& b) {
    // Presets are not stored by index (the config only stores values), so "active" means the
    // current profile still equals the preset. Editing any humanization value selects Custom.
    auto eq = [](double x, double y) { const double d = x - y; return d < 5e-4 && d > -5e-4; };
    return eq(a.cps_mean, b.cps_mean) && eq(a.cps_stddev, b.cps_stddev) &&
           eq(a.cps_min, b.cps_min) && eq(a.cps_max, b.cps_max) &&
           eq(a.cps_minmax_fallout, b.cps_minmax_fallout) &&
           eq(a.spike_chance, b.spike_chance) && eq(a.spike_min, b.spike_min) && eq(a.spike_max, b.spike_max) &&
           eq(a.stutter_chance, b.stutter_chance) && eq(a.stutter_min, b.stutter_min) && eq(a.stutter_max, b.stutter_max) &&
           eq(a.hold_ms_mean, b.hold_ms_mean) && eq(a.hold_ms_stddev, b.hold_ms_stddev) &&
           eq(a.hold_ms_min, b.hold_ms_min) && eq(a.hold_ms_max, b.hold_ms_max) &&
           eq(a.hold_ms_heavy_chance, b.hold_ms_heavy_chance) &&
           eq(a.hold_ms_heavy_min, b.hold_ms_heavy_min) && eq(a.hold_ms_heavy_max, b.hold_ms_heavy_max) &&
           eq(a.rhythm_volatility, b.rhythm_volatility) && eq(a.rhythm_tension, b.rhythm_tension) &&
           eq(a.start_delay_ms, b.start_delay_ms) &&
           eq(a.double_click_chance, b.double_click_chance) &&
           eq(a.double_click_delay_min, b.double_click_delay_min) &&
           eq(a.double_click_delay_max, b.double_click_delay_max) &&
           a.breaks_enabled == b.breaks_enabled &&
           eq(a.break_interval_min, b.break_interval_min) && eq(a.break_interval_max, b.break_interval_max) &&
           eq(a.break_duration_min, b.break_duration_min) && eq(a.break_duration_max, b.break_duration_max) &&
           eq(a.hold_drift_ms, b.hold_drift_ms) && eq(a.hold_drift_tension, b.hold_drift_tension) &&
           a.distribution == b.distribution;
}

static int clicker_match_index(const ClickerPreset* presets, const ClickerProfile& p) {
    for (int i = 0; i < PRESET_COUNT; i++)
        if (same_profile(p, presets[i].profile)) return i;
    return -1;
}

static bool clicker_matches_any(const ClickerPreset* presets, const ClickerProfile& p) {
    return clicker_match_index(presets, p) >= 0;
}

// "Butterfly (16-22 CPS)" -> "Butterfly" over "16-22 CPS".
static void preset_split_name(const char* name, char* title, size_t title_n,
                              char* range, size_t range_n) {
    const char* open = strstr(name, " (");
    if (open) {
        size_t n = (size_t)(open - name);
        if (n >= title_n) n = title_n - 1;
        memcpy(title, name, n);
        title[n] = 0;
        snprintf(range, range_n, "%s", open + 2);
        if (char* close = strrchr(range, ')')) *close = 0;
    } else {
        snprintf(title, title_n, "%s", name);
        if (range_n > 0) range[0] = 0;
    }
}

static void clicker_preset_items(const ClickerPreset* presets, char* items, size_t n) {
    size_t pos = 0;
    for (int i = 0; i < PRESET_COUNT; i++) {
        char title[48], range[32];
        preset_split_name(presets[i].name, title, sizeof(title), range, sizeof(range));
        const size_t len = strlen(title);
        if (pos + len + 2 > n) break;
        memcpy(items + pos, title, len + 1);
        pos += len + 1;
    }
    if (pos < n) items[pos] = 0;
}

// Presets are a fixed grid of equal cells that fill the card's inner width. Three columns fit
// the six tiles (five presets plus Custom) on two rows at the default window size; a narrow
// window drops back to two columns so the labels keep their room. The last cell is the
// automatic Custom preset: editing any timing or humanization value makes it the selected tile.
static void preset_grid(const ClickerPreset* presets, ClickerProfile& profile, float inner_w) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const float sp = st.ItemSpacing.x;
    const float gap = st.ItemSpacing.y;
    const int cols = inner_w >= 280.0f ? 3 : 2;
    const int slots = PRESET_COUNT + 1;   // built-ins plus Custom
    const int rows = (slots + cols - 1) / cols;
    const float tile_w = (inner_w - sp * (float)(cols - 1)) / (float)cols;
    // Two lines of text (name + range) inside a normal-height button.
    const float tile_h = ImGui::GetFrameHeight() + 16.0f;
    const float x0 = ImGui::GetCursorPosX();

    ImGui::TextDisabled("Speed preset");
    const float grid_y = ImGui::GetCursorPosY();

    static ClickerProfile s_custom[2];
    static bool s_have_custom[2] = {false, false};
    const int which = (presets == LEFT_PRESETS) ? 0 : 1;
    if (!clicker_matches_any(presets, profile)) {
        s_custom[which] = profile;
        s_have_custom[which] = true;
    }

    for (int i = 0; i < PRESET_COUNT; i++) {
        ImGui::SetCursorPos(ImVec2(x0 + (float)(i % cols) * (tile_w + sp),
                                   grid_y + (float)(i / cols) * (tile_h + gap)));
        char title[48], range[32];
        preset_split_name(presets[i].name, title, sizeof(title), range, sizeof(range));
        char id[32];
        snprintf(id, sizeof(id), "##preset%d", i);
        if (ox_preset_tile(id, title, range, ImVec2(tile_w, tile_h),
                           same_profile(profile, presets[i].profile))) {
            const int saved = profile.mouse_button;
            profile = presets[i].profile;
            profile.mouse_button = saved;
        }
    }

    const bool custom_active = !clicker_matches_any(presets, profile);
    if (custom_active) {
        s_custom[which] = profile;
        s_have_custom[which] = true;
    }
    ImGui::SetCursorPos(ImVec2(x0 + (float)(PRESET_COUNT % cols) * (tile_w + sp),
                               grid_y + (float)(PRESET_COUNT / cols) * (tile_h + gap)));
    char sub[32];
    if (s_have_custom[which])
        snprintf(sub, sizeof(sub), "%.1f CPS", s_custom[which].cps_mean);
    else
        snprintf(sub, sizeof(sub), "not set");
    if (ox_preset_tile("##preset_custom", "Custom", sub, ImVec2(tile_w, tile_h), custom_active)
        && !custom_active && s_have_custom[which]) {
        const int saved = profile.mouse_button;
        profile = s_custom[which];
        profile.mouse_button = saved;
    }
    ImGui::SetCursorPos(ImVec2(x0, grid_y + (float)rows * tile_h + (float)(rows - 1) * gap));
}

// A jump reset preset is active when the timing values still equal it; editing any timing
// slider makes the automatic Custom tile active instead.
static bool jump_matches_preset(const JumpResetProfile& p, const JumpResetPreset& q) {
    auto eq = [](double x, double y) { const double d = x - y; return d < 5e-4 && d > -5e-4; };
    return eq(p.chance, q.chance) && eq(p.delay_ms_mean, q.delay_ms_mean) &&
           eq(p.delay_ms_stddev, q.delay_ms_stddev) && eq(p.delay_ms_min, q.delay_ms_min) &&
           eq(p.delay_ms_max, q.delay_ms_max) && eq(p.hold_ms_mean, q.hold_ms_mean) &&
           eq(p.hold_ms_stddev, q.hold_ms_stddev) && eq(p.hold_ms_min, q.hold_ms_min) &&
           eq(p.hold_ms_max, q.hold_ms_max) && eq(p.cooldown_ms, q.cooldown_ms);
}

static int jump_match_index(const JumpResetProfile& p) {
    for (int i = 0; i < JUMP_RESET_PRESET_COUNT; i++)
        if (jump_matches_preset(p, JUMP_RESET_PRESETS[i])) return i;
    return -1;
}

static bool jump_matches_any(const JumpResetProfile& p) {
    return jump_match_index(p) >= 0;
}

static void jump_apply_preset(JumpResetProfile& p, const JumpResetPreset& q) {
    p.chance = q.chance;
    p.delay_ms_mean = q.delay_ms_mean;
    p.delay_ms_stddev = q.delay_ms_stddev;
    p.delay_ms_min = q.delay_ms_min;
    p.delay_ms_max = q.delay_ms_max;
    p.hold_ms_mean = q.hold_ms_mean;
    p.hold_ms_stddev = q.hold_ms_stddev;
    p.hold_ms_min = q.hold_ms_min;
    p.hold_ms_max = q.hold_ms_max;
    p.cooldown_ms = q.cooldown_ms;
}

static void jump_copy_timing(JumpResetProfile& dst, const JumpResetProfile& src) {
    dst.chance = src.chance;
    dst.delay_ms_mean = src.delay_ms_mean;
    dst.delay_ms_stddev = src.delay_ms_stddev;
    dst.delay_ms_min = src.delay_ms_min;
    dst.delay_ms_max = src.delay_ms_max;
    dst.hold_ms_mean = src.hold_ms_mean;
    dst.hold_ms_stddev = src.hold_ms_stddev;
    dst.hold_ms_min = src.hold_ms_min;
    dst.hold_ms_max = src.hold_ms_max;
    dst.cooldown_ms = src.cooldown_ms;
}

// The presets run tame to blatant and all names are short, so one row reads as a scale from
// left to right; the Custom tile closes the row and lights up when values are edited.
static void jump_preset_grid(JumpResetProfile& p, float inner_w) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const float sp = st.ItemSpacing.x;
    const int cols = JUMP_RESET_PRESET_COUNT + 1;   // built-ins plus Custom
    const float tile_w = (inner_w - sp * (float)(cols - 1)) / (float)cols;
    const float tile_h = ImGui::GetFrameHeight() + 16.0f;
    const float x0 = ImGui::GetCursorPosX();

    ImGui::TextDisabled("Reaction preset");
    const float grid_y = ImGui::GetCursorPosY();

    static JumpResetProfile s_custom;
    static bool s_have_custom = false;
    if (!jump_matches_any(p)) {
        jump_copy_timing(s_custom, p);
        s_have_custom = true;
    }
    for (int i = 0; i < JUMP_RESET_PRESET_COUNT; i++) {
        ImGui::SetCursorPos(ImVec2(x0 + (float)i * (tile_w + sp), grid_y));
        char id[32];
        snprintf(id, sizeof(id), "##jump_preset%d", i);
        if (ox_preset_tile(id, JUMP_RESET_PRESETS[i].name, JUMP_RESET_PRESETS[i].note,
                           ImVec2(tile_w, tile_h), jump_matches_preset(p, JUMP_RESET_PRESETS[i])))
            jump_apply_preset(p, JUMP_RESET_PRESETS[i]);
    }
    const bool custom_active = !jump_matches_any(p);
    if (custom_active) {
        jump_copy_timing(s_custom, p);
        s_have_custom = true;
    }
    {
        const int i = JUMP_RESET_PRESET_COUNT;
        ImGui::SetCursorPos(ImVec2(x0 + (float)i * (tile_w + sp), grid_y));
        char note[32];
        if (s_have_custom)
            snprintf(note, sizeof(note), "%.0f-%.0f ms", s_custom.delay_ms_min, s_custom.delay_ms_max);
        else
            snprintf(note, sizeof(note), "not set");
        if (ox_preset_tile("##jump_preset_custom", "Custom", note,
                           ImVec2(tile_w, tile_h), custom_active)
            && !custom_active && s_have_custom)
            jump_copy_timing(p, s_custom);
    }
    // The tiles are placed at a fixed position, so the next row would otherwise start right on
    // their bottom edge. Leave the same gap the "Reaction preset" label has above them.
    ImGui::SetCursorPos(ImVec2(x0, grid_y + tile_h + st.ItemSpacing.y));
}

static void jump_reset_row(JumpResetProfile& p) {
    static int s_choice = 1;   // Balanced
    static int s_last_match = -1;
    const int match = jump_match_index(p);
    if (match != s_last_match) {
        s_last_match = match;
        if (match >= 0) s_choice = match;
    }
    char items[160];
    size_t pos = 0;
    for (int i = 0; i < JUMP_RESET_PRESET_COUNT; i++) {
        const size_t len = strlen(JUMP_RESET_PRESETS[i].name);
        if (pos + len + 2 > sizeof(items)) break;
        memcpy(items + pos, JUMP_RESET_PRESETS[i].name, len + 1);
        pos += len + 1;
    }
    items[pos] = 0;
    if (row_combo_button("Reset to", &s_choice, items, "Reset", OxIcon::Refresh)) {
        if (s_choice >= 0 && s_choice < JUMP_RESET_PRESET_COUNT)
            jump_apply_preset(p, JUMP_RESET_PRESETS[s_choice]);
    }
}

// Sprint reset presets mirror the jump reset ones: timing and chance only, with an automatic
// Custom tile when any of those values is edited.
static bool sprint_matches_preset(const SprintResetProfile& p, const SprintResetPreset& q) {
    auto eq = [](double x, double y) { const double d = x - y; return d < 5e-4 && d > -5e-4; };
    return eq(p.chance, q.chance) && eq(p.delay_ms_min, q.delay_ms_min) &&
           eq(p.delay_ms_max, q.delay_ms_max) &&
           eq(p.duration_ticks_mean, q.duration_ticks_mean) &&
           eq(p.duration_ticks_stddev, q.duration_ticks_stddev) &&
           eq(p.duration_ticks_min, q.duration_ticks_min) &&
           eq(p.duration_ticks_max, q.duration_ticks_max) &&
           eq(p.tap_jitter_ms, q.tap_jitter_ms) && eq(p.cooldown_ms, q.cooldown_ms);
}

static int sprint_match_index(const SprintResetProfile& p) {
    for (int i = 0; i < SPRINT_RESET_PRESET_COUNT; i++)
        if (sprint_matches_preset(p, SPRINT_RESET_PRESETS[i])) return i;
    return -1;
}

static bool sprint_matches_any(const SprintResetProfile& p) {
    return sprint_match_index(p) >= 0;
}

static void sprint_apply_preset(SprintResetProfile& p, const SprintResetPreset& q) {
    p.chance = q.chance;
    p.delay_ms_min = q.delay_ms_min;
    p.delay_ms_max = q.delay_ms_max;
    p.duration_ticks_mean = q.duration_ticks_mean;
    p.duration_ticks_stddev = q.duration_ticks_stddev;
    p.duration_ticks_min = q.duration_ticks_min;
    p.duration_ticks_max = q.duration_ticks_max;
    p.tap_jitter_ms = q.tap_jitter_ms;
    p.cooldown_ms = q.cooldown_ms;
}

static void sprint_copy_timing(SprintResetProfile& dst, const SprintResetProfile& src) {
    dst.chance = src.chance;
    dst.delay_ms_min = src.delay_ms_min;
    dst.delay_ms_max = src.delay_ms_max;
    dst.duration_ticks_mean = src.duration_ticks_mean;
    dst.duration_ticks_stddev = src.duration_ticks_stddev;
    dst.duration_ticks_min = src.duration_ticks_min;
    dst.duration_ticks_max = src.duration_ticks_max;
    dst.tap_jitter_ms = src.tap_jitter_ms;
    dst.cooldown_ms = src.cooldown_ms;
}

static void sprint_preset_grid(SprintResetProfile& p, float inner_w) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const float sp = st.ItemSpacing.x;
    const int cols = SPRINT_RESET_PRESET_COUNT + 1;   // built-ins plus Custom
    const float tile_w = (inner_w - sp * (float)(cols - 1)) / (float)cols;
    const float tile_h = ImGui::GetFrameHeight() + 16.0f;
    const float x0 = ImGui::GetCursorPosX();

    ImGui::TextDisabled("Tap preset");
    const float grid_y = ImGui::GetCursorPosY();

    static SprintResetProfile s_custom;
    static bool s_have_custom = false;
    if (!sprint_matches_any(p)) {
        sprint_copy_timing(s_custom, p);
        s_have_custom = true;
    }
    for (int i = 0; i < SPRINT_RESET_PRESET_COUNT; i++) {
        ImGui::SetCursorPos(ImVec2(x0 + (float)i * (tile_w + sp), grid_y));
        char id[32];
        snprintf(id, sizeof(id), "##sprint_preset%d", i);
        if (ox_preset_tile(id, SPRINT_RESET_PRESETS[i].name, SPRINT_RESET_PRESETS[i].note,
                           ImVec2(tile_w, tile_h), sprint_matches_preset(p, SPRINT_RESET_PRESETS[i])))
            sprint_apply_preset(p, SPRINT_RESET_PRESETS[i]);
    }
    const bool custom_active = !sprint_matches_any(p);
    if (custom_active) {
        sprint_copy_timing(s_custom, p);
        s_have_custom = true;
    }
    {
        const int i = SPRINT_RESET_PRESET_COUNT;
        ImGui::SetCursorPos(ImVec2(x0 + (float)i * (tile_w + sp), grid_y));
        char note[32];
        if (s_have_custom)
            snprintf(note, sizeof(note), "%.0f-%.0f ms", s_custom.delay_ms_min, s_custom.delay_ms_max);
        else
            snprintf(note, sizeof(note), "not set");
        if (ox_preset_tile("##sprint_preset_custom", "Custom", note,
                           ImVec2(tile_w, tile_h), custom_active)
            && !custom_active && s_have_custom)
            sprint_copy_timing(p, s_custom);
    }
    ImGui::SetCursorPos(ImVec2(x0, grid_y + tile_h + st.ItemSpacing.y));
}

static void sprint_reset_row(SprintResetProfile& p) {
    static int s_choice = 1;   // Balanced
    static int s_last_match = -1;
    const int match = sprint_match_index(p);
    if (match != s_last_match) {
        s_last_match = match;
        if (match >= 0) s_choice = match;
    }
    char items[160];
    size_t pos = 0;
    for (int i = 0; i < SPRINT_RESET_PRESET_COUNT; i++) {
        const size_t len = strlen(SPRINT_RESET_PRESETS[i].name);
        if (pos + len + 2 > sizeof(items)) break;
        memcpy(items + pos, SPRINT_RESET_PRESETS[i].name, len + 1);
        pos += len + 1;
    }
    items[pos] = 0;
    if (row_combo_button("Reset to", &s_choice, items, "Reset", OxIcon::Refresh)) {
        if (s_choice >= 0 && s_choice < SPRINT_RESET_PRESET_COUNT)
            sprint_apply_preset(p, SPRINT_RESET_PRESETS[s_choice]);
    }
}

static void clicker_reset_row(ClickerProfile& p, const ClickerPreset* presets) {
    static int s_choice[2] = {1, 1};   // Jitter
    static int s_last_match[2] = {-1, -1};
    const int which = (presets == LEFT_PRESETS) ? 0 : 1;
    const int match = clicker_match_index(presets, p);
    if (match != s_last_match[which]) {
        s_last_match[which] = match;
        if (match >= 0) s_choice[which] = match;
    }
    char items[256];
    clicker_preset_items(presets, items, sizeof(items));
    if (row_combo_button("Reset to", &s_choice[which], items, "Reset", OxIcon::Refresh)) {
        const int choice = s_choice[which];
        if (choice >= 0 && choice < PRESET_COUNT) {
            const int saved = p.mouse_button;
            p = presets[choice].profile;
            p.mouse_button = saved;
        }
    }
}

static int mode_to_idx(ActivationMode m) { return m == ActivationMode::TOGGLE ? 0 : (m == ActivationMode::HOLD ? 1 : 2); }
static ActivationMode idx_to_mode(int i) { return i == 0 ? ActivationMode::TOGGLE : (i == 1 ? ActivationMode::HOLD : ActivationMode::MOUSE); }

// ---------------- Home ----------------

// Why a switched-on clicker is not clicking, most specific cause first.
static const char* pause_reason_text(uint32_t mask) {
    if (mask & Clicker::PAUSE_INVENTORY) return "menu is open";
    if (mask & Clicker::PAUSE_POINTER)   return "cursor over app";
    if (mask & Clicker::PAUSE_OTHER_WINDOW) return "Minecraft is not focused";
    if (mask & Clicker::PAUSE_HELD_BED)  return "holding a bed";
    if (mask & Clicker::PAUSE_HELD_ITEM) return "held item is not a block";
    if (mask & Clicker::PAUSE_NO_BLOCK)  return "crosshair is not on a block";
    if (mask & Clicker::PAUSE_INTERACTIVE) return "block is interactive";
    if (mask & Clicker::PAUSE_NO_TARGET) return "no target in crosshair";
    if (mask & Clicker::PAUSE_NO_SWORD)  return "no sword in hand";
    return "paused";
}

// The L/R pills in the top bar are live switches: clicking one toggles that clicker just like
// its bound key would. Mouse mode only arms/disarms, because it clicks while the real button
// is held and has no independent on/off state. A clicker held back by a pause is still
// switched off by its pill; the pause itself is left to the menu, so an open screen stays safe.
static void toggle_clicker_pill(GuiState& state, bool left_side) {
    Clicker& clicker = left_side ? state.left : state.right;
    const ActivationMode mode = left_side ? state.config.left_mode : state.config.right_mode;
    std::atomic<bool>& armed = left_side ? state.left_armed : state.right_armed;
    // The pill shows the master on/off state. In MOUSE mode that is the armed flag (the
    // clicker only runs while the physical button is held), so beep on arming rather than
    // on the transient enabled flag.
    const bool was = (mode == ActivationMode::MOUSE) ? armed.load() : clicker.is_enabled();
    if (mode == ActivationMode::MOUSE) {
        armed = !armed;
        if (!armed) clicker.set_enabled(false);
    } else {
        clicker.toggle();
    }
    const bool now = (mode == ActivationMode::MOUSE) ? armed.load() : clicker.is_enabled();
    if (state.config.audio_enabled && now != was) {
        if (now) Audio::beep_on();
        else Audio::beep_off();
    }
}

// The Home combat pills are live switches like L/R: they toggle the reset and mirror the state
// into the config so the Settings checkbox and the hotkey agree.
static void toggle_combat_pill(GuiState& state, bool jump_reset) {
    if (!state.combat) return;
    bool& flag = jump_reset ? state.config.jump_reset_enabled : state.config.sprint_reset_enabled;
    flag = !flag;
    if (jump_reset) state.combat->jump.set_enabled(flag);
    else            state.combat->sprint.set_enabled(flag);
    if (state.config.audio_enabled) {
        if (flag) Audio::beep_on();
        else Audio::beep_off();
    }
}

// Top bar: the tab row with the L/R indicators inline, flush right. It is drawn on top of the
// tab body (see gui_run) and anchored to the window's top edge, so scrolling keeps it in
// place while the body slides underneath it.
static void draw_top_bar(GuiState& state, int& current_tab, bool l_on, bool r_on,
                         ImVec2 origin, float right) {
    ImGui::SetCursorScreenPos(origin);
    ImVec2 szL = click_indicator_size("L");
    ImVec2 szR = click_indicator_size("R");
    const float pill_gap = 6.0f;
    const float pills_w = szL.x + pill_gap + szR.x;
    // The tab row only gets what the pills leave, so resizing the window narrow can never draw
    // the L/R switches on top of the last tabs (the bar tightens, then clips itself instead).
    segmented_tabs(TAB_NAMES, TAB_COUNT, current_tab, TAB_ICONS,
                   right - origin.x - pills_w - 8.0f);
    ImVec2 after_tabs = ImGui::GetCursorScreenPos();
    float x = right - pills_w;
    if (x < origin.x) x = origin.x;
    float y = origin.y + (ImGui::GetFrameHeight() - szL.y) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (click_indicator("L", l_on, state.left.pause_mask() != 0)) toggle_clicker_pill(state, true);
    ImGui::SameLine(0, pill_gap);
    if (click_indicator("R", r_on, state.right.pause_mask() != 0)) toggle_clicker_pill(state, false);
    ImGui::SetCursorScreenPos(after_tabs);
    // ImGui 1.93+: the last call must be an item, not a bare SetCursorPos().
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

static void draw_clicker_card(const char* title, ClickerProfile& profile, ActivationMode& mode,
                              Clicker& clicker, int& key, const ClickerPreset* presets,
                              float card_w, bool on, bool armed, OxIcon icon) {
    // A switched-on clicker that is not clicking says so, and says why: an open game screen or
    // the pointer sitting on this window pauses it without changing its on/off state, so the
    // readout has to name the pause instead of the state.
    const uint32_t pauses = clicker.pause_mask();
    const bool paused = on && pauses != 0;
    begin_panel(title, card_w, paused ? 2 : (on ? 1 : 0), icon);
    float inner = panel_inner();
    // Explain an empty readout instead of showing "0.0 CPS": paused for one of the reasons
    // above, or Mouse mode armed and waiting for the real button.
    const char* note = nullptr;
    if (paused) note = pause_reason_text(pauses);
    else if (on && mode == ActivationMode::MOUSE && armed && !clicker.is_enabled())
        note = "hold the mouse button";
    stat_readout(on, clicker.tracker().avg_cps(), clicker.click_count(), inner, note);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
    stacked_keybind("Toggle key", key, inner);
    int idx = mode_to_idx(mode);
    if (stacked_combo("Activation", &idx, "Toggle\0Hold\0Mouse\0", inner)) mode = idx_to_mode(idx);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
    preset_grid(presets, profile, inner);
    end_panel();
                              }

// Home-page slot activation readout: the hotbar slot the game has selected, which slots are
// mapped, and what the current one does. Shown only while slot activation is on, so the home
// page stays exactly as it was for anyone not using the bridge mod.
static void draw_slot_indicator(GuiState& state, float width) {
    const bool live = state.mc_linked.load();
    const int  slot = state.active_slot.load();
    begin_panel("Hotbar", width, -1, OxIcon::Grid);
    const float inner = panel_inner();

    // 1-9 chips: tinted while mapped, ringed on the slot the game has selected. Read-only,
    // because the mapping itself lives in Settings.
    const float gap = 4.0f;
    const float chip_h = ImGui::GetFrameHeight();
    const float chip_w = (inner - gap * 8.0f) / 9.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 9; i++) {
        const ImVec2 a(p.x + (chip_w + gap) * (float)i, p.y);
        const ImVec2 b(a.x + chip_w, a.y + chip_h);
        const int sides = (state.config.left_slots[i] ? 1 : 0) |
                          (state.config.right_slots[i] ? 2 : 0);
        const bool current = live && i == slot;
        char n[4]; snprintf(n, sizeof(n), "%d", i + 1);
        oxygen_slot_chip(a, b, n, sides, current);
    }
    ImGui::Dummy(ImVec2(inner, chip_h));

    if (!live) {
        ImGui::TextDisabled("Waiting for the Minecraft link - install the bridge mod (see README)");
    } else {
        const bool l = slot >= 0 && state.config.left_slots[slot];
        const bool r = slot >= 0 && state.config.right_slots[slot];
        if (l || r) {
            ImGui::Text("Slot %d - %s on", slot + 1,
                        l && r ? "left and right clickers" : (l ? "left clicker" : "right clicker"));
        } else {
            ImGui::TextDisabled("Slot %d - no clicker on this slot", slot + 1);
        }
    }
    end_panel();
}

// A Home card for one combat module, in the same panel language as the clicker cards above
// it: title, state dot, a live on/off switch, a one-line summary of what it reacts to, and
// its toggle key. The full timing controls stay on the Mod tab; this is the at-a-glance card
// plus the one setting people change most often.
static void draw_combat_card(GuiState& state, bool jump_reset, float card_w) {
    // Unique per module: the pill and the panel height are cached by ID in this window, and
    // the Mod tab draws panels with these same titles.
    ImGui::PushID(jump_reset ? "home_jump" : "home_sprint");
    const bool present = state.combat != nullptr;
    const bool on = present && (jump_reset ? state.combat->jump.is_enabled()
                                           : state.combat->sprint.is_enabled());
    begin_panel(jump_reset ? "Jump reset" : "Sprint reset", card_w, on ? 1 : 0,
                jump_reset ? OxIcon::Pulse : OxIcon::Keyboard);
    const float inner = panel_inner();

    // Without a virtual keyboard the switch would flip a checkbox that nothing reads, so it
    // is drawn disabled rather than lying about being usable.
    ImGui::BeginDisabled(!present);
    if (click_indicator("Enabled", on)) toggle_combat_pill(state, jump_reset);
    ImGui::EndDisabled();

    // One compact line instead of a sentence plus a timing summary: the full controls live on
    // the Mod tab, so the card only needs what the module reacts to and how it is paced.
    if (jump_reset) {
        const JumpResetProfile& j = state.config.jump_reset;
        ImGui::TextDisabled("Space on hit - %.0f%% - %.0f ms", j.chance * 100.0,
                            j.delay_ms_mean);
    } else {
        const SprintResetProfile& s = state.config.sprint_reset;
        static const char* const MODES[] = { "W-Tap", "S-Tap", "Shift-Tap" };
        const int mode = (int)s.mode;
        ImGui::TextDisabled("%s on hit - %.0f%% - %.0f-%.0f ms",
                            MODES[mode >= 0 && mode < 3 ? mode : 0], s.chance * 100.0,
                            s.delay_ms_min, s.delay_ms_max);
    }

    if (!present)
        ImGui::TextDisabled("No virtual keyboard available");
    else if (!state.mc_linked.load())
        ImGui::TextDisabled("Waiting for the bridge mod");
    else
        ImGui::Text("%u presses", (unsigned)(jump_reset ? state.combat->jump.fire_count()
                                                        : state.combat->sprint.fire_count()));

    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
    stacked_keybind("Toggle key", jump_reset ? state.config.key_jump_reset
                                             : state.config.key_sprint_reset, inner);
    end_panel();
    ImGui::PopID();
}

static void draw_home_tab(GuiState& state) {
    ImGui::Spacing();
    const float gap = 12.0f;
    float card_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    ImVec2 c0 = ImGui::GetCursorScreenPos();
    bool l_on = state.left.is_enabled() || state.left_armed;
    bool r_on = state.right.is_enabled() || state.right_armed;
    draw_clicker_card("Left clicker", state.config.left, state.config.left_mode,
                      state.left, state.config.key_left, LEFT_PRESETS, card_w, l_on, state.left_armed,
                      OxIcon::MouseLeft);
    float y_left = ImGui::GetCursorScreenPos().y;
    ImGui::SetCursorScreenPos(ImVec2(c0.x + card_w + gap, c0.y));
    draw_clicker_card("Right clicker", state.config.right, state.config.right_mode,
                      state.right, state.config.key_right, RIGHT_PRESETS, card_w, r_on, state.right_armed,
                      OxIcon::MouseRight);
    float y_right = ImGui::GetCursorScreenPos().y;

    // fresh full-width row below BOTH cards, tip centered
    float y = y_left > y_right ? y_left : y_right;
    const float full_w = card_w * 2.0f + gap;
    if (state.config.slot_auto_enabled) {
        ImGui::SetCursorScreenPos(ImVec2(c0.x, y));
        draw_slot_indicator(state, full_w);
        y = ImGui::GetCursorScreenPos().y;
    }

    // Combat resets get their own row of cards, matching the clickers. They are driven by the
    // bridge mod's hurt and attack events, so the whole row is hidden until the link is live:
    // without it the cards could only ever say "waiting" and could not fire.
    if (state.mc_linked.load()) {
        ImGui::SetCursorScreenPos(ImVec2(c0.x, y));
        draw_combat_card(state, true, card_w);
        float y_jump = ImGui::GetCursorScreenPos().y;
        ImGui::SetCursorScreenPos(ImVec2(c0.x + card_w + gap, y));
        draw_combat_card(state, false, card_w);
        float y_sprint = ImGui::GetCursorScreenPos().y;
        y = y_jump > y_sprint ? y_jump : y_sprint;
    }

    const char* tip = "Tip: press the toggle key anywhere in-game to start or stop clicking.";
    ImVec2 ts = ImGui::CalcTextSize(tip, nullptr, true);
    float x = c0.x + (full_w - ts.x) * 0.5f;
    if (x < c0.x) x = c0.x;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::TextDisabled("%s", tip);
}

// ---------------- Advanced ----------------

// One clicker's full timing controls. Drawn inside the Advanced tab's Left/Right dropdowns.
static void draw_side_controls(ClickerProfile& p, const ClickerPreset* presets, ActivationMode mode) {
    ImGui::Spacing();
    begin_panel("Preset", -1.0f, -1, OxIcon::Refresh);
    clicker_reset_row(p, presets);
    end_panel();

    begin_panel("Rate", -1.0f, -1, OxIcon::Gauge);
    row_slider("Speed (CPS)", &p.cps_mean, CPS_MEAN_LO, CPS_MEAN_HI, "%.1f");
    row_slider("CPS Variation", &p.cps_stddev, 0.0, 5.0, "%.2f");
    row_slider("Min CPS", &p.cps_min, CPS_MEAN_LO, CPS_MIN_HI, "%.1f");
    row_slider("Max CPS", &p.cps_max, 5.0, CPS_MAX_HI, "%.1f");
    int d = p.distribution == DistributionType::UNIFORM ? 1 : 0;
    if (row_combo("Distribution", &d, "Gaussian\0Uniform\0"))
        p.distribution = d == 1 ? DistributionType::UNIFORM : DistributionType::GAUSSIAN;
    // Start delay is a MOUSE-mode gate: hold the button this long before the train begins.
    // Toggle and hold starts are immediate, so the control is disabled there instead of
    // pretending to do something.
    ImGui::BeginDisabled(mode != ActivationMode::MOUSE);
    row_slider("Start Delay (ms)", &p.start_delay_ms, 0.0, 500.0, "%.0f");
    ImGui::EndDisabled();
    if (mode != ActivationMode::MOUSE)
        ImGui::TextDisabled("Only applies in MOUSE mode");
    end_panel();

    begin_panel("Humanization", -1.0f, -1, OxIcon::Person);
    row_slider("Spike Chance", &p.spike_chance, 0.0, 0.2, "%.3f");
    if (p.spike_chance > 0) { row_slider("Spike Min (CPS)", &p.spike_min, 0.0, 5.0, "%.1f"); row_slider("Spike Max (CPS)", &p.spike_max, 0.0, 8.0, "%.1f"); }
    row_slider("Stutter Chance", &p.stutter_chance, 0.0, 0.2, "%.3f");
    if (p.stutter_chance > 0) { row_slider("Stutter Min (CPS)", &p.stutter_min, 0.0, 8.0, "%.1f"); row_slider("Stutter Max (CPS)", &p.stutter_max, 0.0, 10.0, "%.1f"); }
    row_slider("Rhythm Vol. (CPS)", &p.rhythm_volatility, 0.0, 2.0, "%.2f");
    row_slider("Rhythm Tension", &p.rhythm_tension, 0.0, 0.2, "%.3f");
    row_slider("CPS Fallout", &p.cps_minmax_fallout, 0.0, 3.0, "%.2f");
    end_panel();

    begin_panel("Hold timing", -1.0f, -1, OxIcon::Clock);
    row_slider("Hold Mean (ms)", &p.hold_ms_mean, 10.0, 100.0, "%.1f");
    row_slider("Hold StdDev (ms)", &p.hold_ms_stddev, 0.0, 20.0, "%.1f");
    row_slider("Hold Min (ms)", &p.hold_ms_min, 5.0, 50.0, "%.1f");
    row_slider("Hold Max (ms)", &p.hold_ms_max, 20.0, 150.0, "%.1f");
    row_slider("Heavy Hold Chance", &p.hold_ms_heavy_chance, 0.0, 0.1, "%.3f");
    if (p.hold_ms_heavy_chance > 0) { row_slider("Heavy Min (ms)", &p.hold_ms_heavy_min, 5.0, 50.0, "%.1f"); row_slider("Heavy Max (ms)", &p.hold_ms_heavy_max, 10.0, 80.0, "%.1f"); }
    row_slider("Hold Drift (ms)", &p.hold_drift_ms, 0.0, 10.0, "%.1f");
    if (p.hold_drift_ms > 0) row_slider("Drift Tension", &p.hold_drift_tension, 0.0, 0.2, "%.3f");
    end_panel();

    begin_panel("Double click", -1.0f, -1, OxIcon::Click);
    row_slider("Chance", &p.double_click_chance, 0.0, 0.3, "%.3f");
    if (p.double_click_chance > 0) {
        row_slider("Delay Min (ms)", &p.double_click_delay_min, 5.0, 80.0, "%.0f");
        row_slider("Delay Max (ms)", &p.double_click_delay_max, 10.0, 120.0, "%.0f");
    }
    end_panel();

    begin_panel("Fatigue breaks", -1.0f, -1, OxIcon::Pause);
    row_check("Enable Breaks", &p.breaks_enabled);
    if (p.breaks_enabled) {
        row_slider("Interval Min (s)", &p.break_interval_min, 5.0, 120.0, "%.1f");
        row_slider("Interval Max (s)", &p.break_interval_max, 5.0, 120.0, "%.1f");
        row_slider("Duration Min (s)", &p.break_duration_min, 0.1, 5.0, "%.1f");
        row_slider("Duration Max (s)", &p.break_duration_max, 0.1, 5.0, "%.1f");
    }
    end_panel();
}

static void draw_advanced_tab(GuiState& state) {
    ImGui::Spacing();
    // Separate scope: these disclosures and their panels reuse labels from other tabs, and the
    // panel-height cache is keyed by title.
    ImGui::PushID("advanced_tab");
    // One dropdown per clicker instead of one tab each. The two sets of controls are
    // identical, so the old tabs differed only by their icon. Each side gets its own ID
    // scope: the cards share titles, and their cached heights must not follow each other
    // when both dropdowns are open and only one side has, say, fatigue breaks enabled.
    if (oxygen_disclosure("Left clicker##advanced_left", true)) {
        ImGui::PushID("advanced_left");
        draw_side_controls(state.config.left, LEFT_PRESETS, state.config.left_mode);
        ImGui::PopID();
    }
    if (oxygen_disclosure("Right clicker##advanced_right", false)) {
        ImGui::PushID("advanced_right");
        draw_side_controls(state.config.right, RIGHT_PRESETS, state.config.right_mode);
        ImGui::PopID();
    }
    ImGui::PopID();
}

// ---------------- Macros ----------------

static void draw_macros_tab(GuiState& state) {
    ImGui::Spacing();
    begin_panel("Global", -1.0f, -1, OxIcon::Globe);
    oxygen_checkbox("Enable macros", &state.config.macros_enabled, false);
    ImGui::TextDisabled("Master switch for all macro keybinds and playback");
    end_panel();

    begin_panel("Sequence", -1.0f, -1, OxIcon::List);
    for (int m = 0; m < MAX_MACROS; m++) {
        if (m > 0) ImGui::SameLine();
        char mlabel[16]; snprintf(mlabel, sizeof(mlabel), "%d##mtab", m + 1);
        bool active = (state.selected_macro == m);
        if (oxygen_button(mlabel, ImVec2(40, 0), 0, 0, active))
            state.selected_macro = m;
    }
    auto& mac = state.config.macros[state.selected_macro];
    ox_input_text("##macname", mac.name, sizeof(mac.name), "Macro name...", panel_inner() * 0.5f);
    field_gloss_last_item();  // Add slider-style sheen
    ImGui::SameLine();
    oxygen_checkbox("Loop", &mac.loop, false);
    keybind_row("Macro Key", mac.key_bind);
    end_panel();

    begin_panel("Steps", -1.0f, -1, OxIcon::Checklist);
    ImGui::TextDisabled("%d / %d steps", mac.step_count, MAX_MACRO_STEPS);
    int remove_idx = -1;
    for (int s = 0; s < mac.step_count; s++) {
        ImGui::PushID(s);
        auto& step = mac.steps[s];
        int action_idx = static_cast<int>(step.action);
        ImGui::SetNextItemWidth(120);
        if (combo_framed("##action", &action_idx, "Left Click\0Right Click\0Delay\0Switch Slot\0"))
            step.action = static_cast<MacroAction>(action_idx);
        ImGui::SameLine();
        switch (step.action) {
            case MacroAction::LEFT_CLICK: case MacroAction::RIGHT_CLICK:
                ox_input_int("##cnt", &step.count, 0, 0, 60); if (step.count < 1) step.count = 1;
                ImGui::SameLine(); ox_input_double("ms##intv", &step.delay_ms, 0, 0, "%.0f", 80); if (step.delay_ms < 1) step.delay_ms = 1;
                break;
            case MacroAction::DELAY:
                ox_input_double("ms##del", &step.delay_ms, 0, 0, "%.0f", 100); if (step.delay_ms < 1) step.delay_ms = 1;
                break;
            case MacroAction::SWITCH_SLOT:
                ox_input_int("Slot##sw", &step.slot, 0, 0, 60); if (step.slot < 1) step.slot = 1; if (step.slot > 9) step.slot = 9;
                break;
        }
        ImGui::SameLine();
        if (oxygen_button("##del", ImVec2(26, 0), 0, 0, false, OxIcon::Close)) remove_idx = s;
        ImGui::PopID();
    }
    if (remove_idx >= 0) {
        for (int s = remove_idx; s < mac.step_count - 1; s++) mac.steps[s] = mac.steps[s + 1];
        mac.step_count--;
    }
    if (mac.step_count < MAX_MACRO_STEPS) {
        if (oxygen_button("Add Step", ImVec2(0, 0), 0, 0, false, OxIcon::Plus)) mac.steps[mac.step_count++] = MacroStep{};
    }
    end_panel();

    begin_panel("Playback", -1.0f, -1, OxIcon::Play);
    ImGui::BeginDisabled(!state.config.macros_enabled);
    if (state.macro_runner.is_running()) {
        ImGui::TextColored(ok_text_color(), "Running (step %d/%d, loop %d)",
                           state.macro_runner.current_step() + 1, mac.step_count, state.macro_runner.loop_count());
        if (oxygen_button("Stop", ImVec2(100, 0), 0, 0, false, OxIcon::Stop)) state.macro_runner.stop();
    } else {
        ImGui::TextDisabled("Idle");
        if (mac.step_count > 0) {
            if (oxygen_button("Run", ImVec2(100, 0), 0, 0, false, OxIcon::Play)) state.macro_runner.start(mac, &state.active_slot);
        }
    }
    ImGui::EndDisabled();
    end_panel();
}

// ---------------- Settings ----------------

// One clicker's row of 1-9 toggles, in its own inset so the two mappings read as a pair of
// blocks instead of running into the switches above them. The slot the game currently has
// selected is outlined, so the mapping can be set without counting boxes.
static void slot_row(const char* label, bool* slots, int active_slot, bool live, bool disabled) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const float pad = 9.0f;
    const float label_h = ImGui::GetTextLineHeight();
    const float gap = 6.0f;
    const float row_h = ImGui::GetFrameHeight();
    const float box_h = pad * 2.0f + label_h + gap + row_h;

    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 end(start.x + panel_inner(), start.y + box_h);
    field_background(ImGui::GetWindowDrawList(), start, end, 4.0f, true,
                     ox_is_light() ? 120 : 150);

    ImGui::SetCursorScreenPos(ImVec2(start.x + pad, start.y + pad));
    if (disabled) ImGui::TextDisabled("%s", label);
    else          ImGui::TextUnformatted(label);

    // Spread the nine boxes across the inset instead of leaving them bunched at the left,
    // which made each block look like an empty field with a stray row of controls.
    const float cb_h = ImGui::GetFrameHeight();
    float widths[9];
    float total_w = 0.0f;
    for (int i = 0; i < 9; i++) {
        char slabel[4]; snprintf(slabel, sizeof(slabel), "%d", i + 1);
        const float tw = ImGui::CalcTextSize(slabel).x;
        widths[i] = cb_h + (tw > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + tw : 0.0f);
        total_w += widths[i];
    }
    float spread = (panel_inner() - pad * 2.0f - total_w) / 8.0f;
    if (spread < st.ItemSpacing.x) spread = st.ItemSpacing.x;
    const float row_y = start.y + pad + label_h + gap;

    ImGui::PushID(label);
    float x = start.x + pad;
    for (int i = 0; i < 9; i++) {
        ImGui::SetCursorScreenPos(ImVec2(x, row_y));
        char slabel[4]; snprintf(slabel, sizeof(slabel), "%d", i + 1);
        if (live && i == active_slot) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 a(p.x - 3.0f, p.y - 2.0f);
            const ImVec2 b(p.x + widths[i] + 3.0f, p.y + cb_h + 2.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(a, b, OxCol(g_accent_color, 32), 4.0f);
            dl->AddRect(a, b, OxCol(g_accent_color, 190), 4.0f, 0, 1.0f);
        }
        oxygen_checkbox(slabel, &slots[i], true, disabled);
        x += widths[i] + spread;
    }
    ImGui::PopID();

    // Continue below the inset rather than inside it.
    ImGui::SetCursorScreenPos(ImVec2(start.x, end.y + st.ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

// The Mod tab holds everything driven by the bridge mod: the global toggles and slot rules,
// the per-clicker gates and the combat resets. Settings keeps only what works without the game.
static void draw_mod_tab(GuiState& state) {
    ImGui::Spacing();
    // The Macros tab also has a card titled "Global", and panel heights are cached by title; a
    // scope of its own keeps the two from showing each other's background after a tab switch.
    ImGui::PushID("mod_tab");
    // This card used to be called "Minecraft" and sat in Settings; it is the mod's global block
    // now that the whole tab is about the game.
    begin_panel("Global", -1.0f, -1, OxIcon::Globe);
    const int active_slot = state.active_slot.load();
    const bool live = state.mc_linked.load();
    // Outside a world the bridge reports -1 for every world field, so "unknown" there means
    // "nothing to report yet", not "this mod build cannot report it".
    const bool in_world = state.mc_in_world.load();
    if (live)
        ImGui::TextColored(ok_text_color(), "Bridge mod: live (slot %d)", active_slot + 1);
    else
        ImGui::TextDisabled("Bridge mod: not detected - install it to use this panel");

    row_check("Pause clicking while a game menu is open", &state.config.pause_in_menu);
    ImGui::TextDisabled("Covers the inventory, chat, chests and NPC menus");
    row_check("Only click inside the Minecraft window", &state.config.only_in_mc_window);
    if (!live)
        ImGui::TextDisabled("Needs the bridge mod; otherwise clicks go to the focused window");
    else if (!state.mc_focus_known.load())
        ImGui::TextDisabled("This mod build cannot report the window focus");
    else if (state.config.only_in_mc_window)
        ImGui::TextDisabled(state.mc_focused.load()
                                ? "Minecraft has focus: clicking stays on"
                                : "Another window has focus: clickers are paused");
    else
        ImGui::TextDisabled("Clickers keep running when you alt-tab away");
    end_panel();

    // The hotbar rules are their own card: they are the only part of the tab that follows the
    // selected slot, and keeping them out of Global makes that separation visible.
    begin_panel("Hotbar", -1.0f, -1, OxIcon::Grid);
    row_check("Switch clickers with the selected hotbar slot", &state.config.slot_auto_enabled);
    ImGui::TextDisabled("Turns a clicker on while one of its slots is selected");

    // The slot grid only means something while following is on. It uses the same muted style
    // as Skip beds rather than ImGui's stock disabled dimming, and keeps its stored mapping.
    const bool slots_disabled = !state.config.slot_auto_enabled;
    slot_row("Left clicker", state.config.left_slots, active_slot, live, slots_disabled);
    slot_row("Right clicker", state.config.right_slots, active_slot, live, slots_disabled);

    end_panel();

    // The gates used to be two rows inside the Minecraft panel, then a captioned section above
    // a card titled "Gate". Both sides now get one card titled with the clicker they belong to
    // and carrying its icon, which also keeps their cached panel heights apart: two cards with
    // the same title shared one height and the second drew the first one's background. The
    // PushID keeps these titles distinct from the Home tab's cards of the same name, so the
    // cached height can never leak across tabs either.
    ImGui::PushID("gate_cards");
    begin_panel("Left clicker", -1.0f, -1, OxIcon::MouseLeft);
    // GhostTap-style. The target-in-crosshair option also covers mining, because a block is in
    // the crosshair instead of a target, so the click is passed through. The check reaches a
    // little past vanilla reach and accepts a cursor just beside a player: an incoming target
    // starts the clicker early, and the first clicks may miss. Fireballs count too: a fireball
    // flying at you is worth clicking at just like a player.
    if (state.config.left_gate < 0) state.config.left_gate = 0;
    if (state.config.left_gate > 3) state.config.left_gate = 3;
    row_combo("Click when", &state.config.left_gate,
              "Always\0Holding a sword\0Target in crosshair\0Sword + target\0");
    static const char* const LEFT_GATE_HINTS[] = {
        "Runs without asking the game anything",
        "Only clicks while holding a sword",
        "Only clicks at a mob, player or fireball near the crosshair",
        "Only clicks at a near target while holding a sword",
    };
    const int gate = state.config.left_gate;
    const bool gate_known = (gate & 1 ? state.mc_sword_known.load() : true) &&
                            (gate & 2 ? state.mc_target_known.load() : true);
    if (in_world && gate != 0 && !gate_known)
        ImGui::TextDisabled("This mod build cannot report this gate");
    else
        ImGui::TextDisabled("%s", LEFT_GATE_HINTS[gate]);

    // A fireball only means something when the gate actually requires a target (values 2 and 3);
    // in the other modes the box is drawn muted instead of pretending it changes anything.
    const bool fireball_used = (gate & 2) != 0;
    row_check("Treat fireballs in the crosshair as targets", &state.config.left_gate_fireball, !fireball_used);
    if (!fireball_used)
        ImGui::TextDisabled("Only used when the gate requires a target");
    else if (!state.config.left_gate_fireball)
        ImGui::TextDisabled("Fireballs are ignored; only mobs and players count");
    else
        ImGui::TextDisabled("Fireballs in the crosshair count like players");
    end_panel();

    begin_panel("Right clicker", -1.0f, -1, OxIcon::MouseRight);
    row_check("Only right-click while holding a placeable block", &state.config.right_placeable_only);
    if (in_world && state.config.right_placeable_only && !state.mc_block_known.load())
        ImGui::TextDisabled("This mod build cannot report the held item");
    else
        ImGui::TextDisabled("Only right-clicks while holding a placeable block");

    // Dependent option: without the block gate there is nothing to skip, so the box keeps its
    // checked state but is drawn (and behaves) as disabled instead of switching itself off.
    row_check("Skip beds while one is held", &state.config.right_gate_no_bed, !state.config.right_placeable_only);
    if (!state.config.right_placeable_only)
        ImGui::TextDisabled("Beds are skipped only while the block gate is on");
    else if (in_world && state.config.right_gate_no_bed && !state.mc_bed_known.load())
        ImGui::TextDisabled("This mod build cannot report beds");
    else
        ImGui::TextDisabled("The right clicker stays off while a bed is held");

    row_check("Only right-click while looking at a block", &state.config.right_look_block);
    if (in_world && state.config.right_look_block && !state.mc_look_known.load())
        ImGui::TextDisabled("This mod build cannot report the crosshair");
    else
        ImGui::TextDisabled("Stops on air or an entity; starts half a block before a block is in reach");

    // A click on an interactive block opens a screen or toggles the block instead of placing
    // the held one, so the clicker stays off it. Sneaking bypasses the gate in the game too:
    // a sneak-use places the block, which is exactly what a bridging clicker wants.
    row_check("Pause on interactive blocks", &state.config.right_skip_interactive);
    if (in_world && state.config.right_skip_interactive && !state.mc_interactive_known.load())
        ImGui::TextDisabled("This mod build cannot report interactive blocks");
    else if (state.config.right_skip_interactive)
        ImGui::TextDisabled("Chests, doors, trapdoors, beds and similar; sneak to place on them");
    else
        ImGui::TextDisabled("A click on a chest, door or bed interacts with it");
    end_panel();
    ImGui::PopID();

    // Both resets read game events from the bridge mod, so they belong above the
    // "works without Minecraft" divider: with no game running there is nothing to react to.
    begin_panel("Jump reset", -1.0f, -1, OxIcon::Pulse);
    if (!state.combat)
        ImGui::TextDisabled("Unavailable: the virtual keyboard could not be created");
    else if (!live)
        ImGui::TextDisabled("Needs the bridge mod; fires when an entity hurts you");
    else
        ImGui::TextDisabled("Presses Space after a mob or player damages you");
    row_check("Enable jump reset", &state.config.jump_reset_enabled);
    keybind_row("Toggle key", state.config.key_jump_reset);
    // Why the last event did nothing is otherwise invisible: a filtered hit and a hit that
    // never arrived look identical.
    if (state.combat && state.config.jump_reset_enabled) {
        ImGui::TextDisabled("Last hit: %s", state.combat->jump.outcome_text());
        // Fired against events, not against raw damage: a hit from behind or fall damage never
        // gets here, so the ratio stays honest about what the module was asked to do.
        if (state.combat->jump.event_count() > 0) {
            ImGui::TextDisabled("Since enabled: %u fired of %lld hits",
                                state.combat->jump.fire_count(),
                                state.combat->jump.event_count());
            char skipped[192];
            state.combat->jump.skip_summary(skipped, sizeof skipped);
            if (skipped[0]) ImGui::TextDisabled("Skipped: %s", skipped);
        }
    }
    // The options are always visible: "Enable" is a switch for the module, not a gate on its
    // settings. Tuning something before turning it on is normal, and hiding it made the card
    // look empty whenever the module was off.
    JumpResetProfile& j = state.config.jump_reset;
    // Presets change only the reaction timing; the filters below stay independent, so picking
    // "Blatant" does not quietly enable jumps in water or with a game menu open.
    jump_preset_grid(j, panel_inner());
    // A movement filter is an alternative, not a layer: "forward" already implies moving,
    // so ticking one clears the other instead of leaving a redundant pair checked.
    if (row_check("Only while moving (WASD)", &j.moving_only) && j.moving_only)
        j.forward_only = false;
    if (row_check("Only while moving forward (W)", &j.forward_only) && j.forward_only)
        j.moving_only = false;
    row_check("Allow while a game menu is open", &j.allow_in_menu);
    row_check("Respect the slot filter", &j.use_slot_filter);
    row_check("Do not jump while in water", &j.disable_in_water);
    row_check("Only jump while on the ground", &j.require_on_ground);
    // The tuning numbers are the only part that belongs behind Advanced; the filters above
    // stay visible because they change what the module does, not just how it feels.
    if (oxygen_disclosure("Advanced##jump_reset")) {
        jump_reset_row(j);
        row_slider("Chance", &j.chance, 0.0, 1.0, "%.2f");
        row_slider("Delay Mean (ms)", &j.delay_ms_mean, 0.0, 300.0, "%.0f");
        row_slider("Delay StdDev (ms)", &j.delay_ms_stddev, 0.0, 80.0, "%.0f");
        row_slider("Delay Min (ms)", &j.delay_ms_min, 0.0, 200.0, "%.0f");
        row_slider("Delay Max (ms)", &j.delay_ms_max, 0.0, 400.0, "%.0f");
        row_slider("Hold Mean (ms)", &j.hold_ms_mean, 10.0, 200.0, "%.0f");
        row_slider("Hold StdDev (ms)", &j.hold_ms_stddev, 0.0, 50.0, "%.0f");
        row_slider("Hold Min (ms)", &j.hold_ms_min, 10.0, 150.0, "%.0f");
        row_slider("Hold Max (ms)", &j.hold_ms_max, 20.0, 300.0, "%.0f");
        row_slider("Cooldown (ms)", &j.cooldown_ms, 0.0, 2000.0, "%.0f");
        if (j.require_on_ground) {
            // The grace window only makes sense with the ground check, so it sits after a
            // rule rather than looking like another timing value in the same block.
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            row_slider("Jump Grace (ms)", &j.ground_grace_ms, 0.0, 300.0, "%.0f");
            ImGui::TextDisabled("Still counts a hit that lifted you off the floor this recently");
        }
    }
    if (in_world && !state.mc_water_known.load())
        ImGui::TextDisabled("This mod build cannot report water");
    else if (in_world && !state.mc_ground_known.load())
        ImGui::TextDisabled("This mod build cannot report the ground");
    end_panel();

    begin_panel("Sprint reset", -1.0f, -1, OxIcon::Keyboard);
    if (!state.combat)
        ImGui::TextDisabled("Unavailable: the virtual keyboard could not be created");
    else if (!live)
        ImGui::TextDisabled("Needs the bridge mod; fires when you hit a living entity");
    else
        ImGui::TextDisabled("Breaks sprint after the game reports a hit on a living entity");
    row_check("Enable sprint reset", &state.config.sprint_reset_enabled);
    keybind_row("Toggle key", state.config.key_sprint_reset);
    if (state.combat && state.config.sprint_reset_enabled) {
        ImGui::TextDisabled("Last hit: %s", state.combat->sprint.outcome_text());
        if (state.combat->sprint.event_count() > 0) {
            ImGui::TextDisabled("Since enabled: %u fired of %lld hits",
                                state.combat->sprint.fire_count(),
                                state.combat->sprint.event_count());
            char skipped[192];
            state.combat->sprint.skip_summary(skipped, sizeof skipped);
            if (skipped[0]) ImGui::TextDisabled("Skipped: %s", skipped);
        }
    }
    // Always visible, for the same reason as the Jump reset controls above.
    SprintResetProfile& s = state.config.sprint_reset;
    int sm = static_cast<int>(s.mode);
    if (row_combo("Mode", &sm, "W-Tap\0S-Tap\0Shift-Tap\0"))
        s.mode = static_cast<SprintResetMode>(sm);
    // W-Tap has to hide the W you keep holding, and it can only take the keyboard over at a
    // moment when nothing is down: a key held across the grab would never deliver its
    // release, so the game would keep it pressed. That is a property of the grab, not of the
    // trigger - the tap itself runs while W stays held. Say which state applies so the
    // module never looks like it is silently doing nothing.
    if (!state.combat) {
        // The lines above already say the module cannot run.
    } else if (s.mode != SprintResetMode::W_TAP) {
        ImGui::TextDisabled("S-Tap and Shift-Tap do not need the keyboard");
    } else if (state.combat->keyboard.forwarding()) {
        ImGui::TextDisabled("W-Tap is active: it releases W while you keep it held");
    } else {
        ImGui::TextDisabled("Release every key once so W-Tap can take over the keyboard");
    }
    if (state.combat && s.mode == SprintResetMode::W_TAP)
        ImGui::TextDisabled("Hits made in mid-air are skipped");
    // Tap presets change only the timing values; the mode and filters below keep their own
    // settings, just like the jump reset presets.
    sprint_preset_grid(s, panel_inner());
    row_check("Only while moving forward (W)", &s.forward_only);
    row_check("Respect the slot filter", &s.use_slot_filter);
    // Only the tap tuning is advanced; the filters above stay visible because they change
    // whether the reset applies at all.
    if (oxygen_disclosure("Advanced##sprint_reset")) {
        sprint_reset_row(s);
        row_slider("Chance", &s.chance, 0.0, 1.0, "%.2f");
        row_slider("Delay Min (ms)", &s.delay_ms_min, 0.0, 100.0, "%.0f");
        row_slider("Delay Max (ms)", &s.delay_ms_max, 0.0, 200.0, "%.0f");
        row_slider("Ticks Mean", &s.duration_ticks_mean, 1.0, 3.0, "%.2f");
        row_slider("Ticks StdDev", &s.duration_ticks_stddev, 0.0, 1.0, "%.2f");
        row_slider("Ticks Min", &s.duration_ticks_min, 1.0, 3.0, "%.0f");
        row_slider("Ticks Max", &s.duration_ticks_max, 1.0, 3.0, "%.0f");
        row_slider("Tap Jitter (ms)", &s.tap_jitter_ms, 0.0, 40.0, "%.0f");
        row_slider("Cooldown (ms)", &s.cooldown_ms, 0.0, 2000.0, "%.0f");
    }
    end_panel();
    ImGui::PopID();
}

// ---------------- Settings ----------------

// The built-in entry is not a file: it always lists first, cannot be deleted or overwritten,
// and loads the shipped defaults, so an empty profile directory still has a way back.
static const char* kDefaultProfileName = "Default";

static void refresh_profiles(std::vector<std::string>& profiles) {
    profiles = ConfigFile::list_profiles();
    for (size_t i = 0; i < profiles.size();) {
        if (profiles[i] == kDefaultProfileName) profiles.erase(profiles.begin() + i);
        else i++;
    }
    profiles.insert(profiles.begin(), kDefaultProfileName);
}

static void draw_settings_tab(GuiState& state, std::vector<std::string>& profiles, int& selected_profile,
                              char* profile_name_buf, char* status_msg, float& status_timer) {
    ImGui::Spacing();
    begin_panel("Audio", -1.0f, -1, OxIcon::Speaker);
    row_check("Toggle Sound", &state.config.audio_enabled);
    ImGui::TextDisabled("One chime per key press, even when it toggles several modules");
    end_panel();

    begin_panel("Profiles", -1.0f, -1, OxIcon::Folder);
    {
        ImVec2 lsz(panel_inner(), 100);
        ImVec2 lp0 = ImGui::GetCursorScreenPos();
        ImVec2 lp1(lp0.x + lsz.x, lp0.y + lsz.y);
        field_background(ImGui::GetWindowDrawList(), lp0, lp1, 4.0f, true);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5, 5));
        if (ImGui::BeginChild("##profiles", lsz)) {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
            for (int i = 0; i < (int)profiles.size(); i++) {
                char iid[32]; snprintf(iid, sizeof(iid), "p%d", i);
                bool more = (i + 1 < (int)profiles.size());
                if (oxygen_list_item(iid, profiles[i].c_str(), selected_profile == i, more)) selected_profile = i;
            }
            ImGui::PopStyleVar();
            oxygen_scrollbar();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }
    ImGui::TextDisabled("Profile name");
    ox_input_text("##profile_name", profile_name_buf, 64, "New profile name...", panel_inner() * 0.6f);
    field_gloss_last_item();  // Add slider-style sheen
    if (oxygen_button("Save", ImVec2(80, 0), 0, 0, false, OxIcon::Save)) {
        // A profile is a file next to the live config. An empty box used to fall back to the
        // name "config", which silently rewrote the live settings and could never appear in the
        // list (that name is the running config, not a profile). Trim the input and refuse the
        // empty and the reserved name instead.
        std::string name(profile_name_buf);
        const size_t first = name.find_first_not_of(" \t\r\n");
        const size_t last = name.find_last_not_of(" \t\r\n");
        name = (first == std::string::npos) ? std::string() : name.substr(first, last - first + 1);
        snprintf(profile_name_buf, 64, "%s", name.c_str());
        if (name.empty()) {
            snprintf(status_msg, 128, "Enter a profile name first"); status_timer = 3.0f;
        } else if (name == "config") {
            snprintf(status_msg, 128, "\"config\" is the live settings file"); status_timer = 3.0f;
        } else if (name == kDefaultProfileName) {
            snprintf(status_msg, 128, "\"%s\" is the built-in profile", kDefaultProfileName);
            status_timer = 3.0f;
        } else if (ConfigFile::save(state.config, name)) {
            snprintf(status_msg, 128, "Saved profile: %s", name.c_str()); status_timer = 3.0f;
            refresh_profiles(profiles);
            // Select what was just written so Load and Delete act on it right away.
            for (int i = 0; i < (int)profiles.size(); i++)
                if (profiles[i] == name) selected_profile = i;
        } else {
            // ConfigFile refuses names that could escape the config directory.
            snprintf(status_msg, 128, "Invalid name (no slashes or leading dots)"); status_timer = 3.0f;
        }
    }
    ImGui::SameLine();
    if (oxygen_button("Load", ImVec2(80, 0), 0, 0, false, OxIcon::Folder) && selected_profile >= 0 && selected_profile < (int)profiles.size()) {
        const std::string chosen = profiles[selected_profile];
        if (chosen == kDefaultProfileName) {
            state.config = Config();
            snprintf(status_msg, 128, "Loaded the built-in defaults"); status_timer = 3.0f;
        } else if (ConfigFile::load(state.config, chosen)) {
            snprintf(status_msg, 128, "Loaded: %s", chosen.c_str()); status_timer = 3.0f;
        }
    }
    ImGui::SameLine();
    if (oxygen_button("Delete", ImVec2(80, 0), 0, 0, false, OxIcon::Trash) && selected_profile >= 0 && selected_profile < (int)profiles.size()) {
        const std::string chosen = profiles[selected_profile];
        if (chosen == kDefaultProfileName) {
            snprintf(status_msg, 128, "\"%s\" is built in and cannot be deleted", kDefaultProfileName);
            status_timer = 3.0f;
        } else {
            ConfigFile::remove_profile(chosen);
            snprintf(status_msg, 128, "Deleted: %s", chosen.c_str()); status_timer = 3.0f;
            refresh_profiles(profiles); selected_profile = -1;
        }
    }
    ImGui::SameLine();
    if (oxygen_button("Reset", ImVec2(80, 0), 0, 0, false, OxIcon::Refresh)) {
        state.config = Config();
        snprintf(status_msg, 128, "Reset to defaults"); status_timer = 3.0f;
    }
    if (status_timer > 0) { ImGui::TextColored(ok_text_color(), "%s", status_msg); status_timer -= ImGui::GetIO().DeltaTime; }
    end_panel();

    begin_panel("Appearance", -1.0f, -1, OxIcon::Sun);
    bool theme_changed = false;
    if (row_combo("Accent Preset", &state.config.accent_preset, "Follow KDE\0Blue\0Red\0Green\0Purple\0Orange\0Custom\0")) theme_changed = true;
    if (state.config.accent_preset == 6) {
        if (row_color3("Custom Color", &state.config.accent_r)) theme_changed = true;
    }
    if (theme_changed) setup_oxygen_theme(state.config.accent_preset, state.config.accent_r, state.config.accent_g, state.config.accent_b);
    end_panel();

    begin_panel("Debug", -1.0f, -1, OxIcon::Terminal);
    row_check("Show the debug readout", &state.show_debug);
    if (state.show_debug) {
        ImGuiIO& io = ImGui::GetIO();
        // The raw per-frame figure changes every frame, which is impossible to read. Show a
        // smoothed value that refreshes twice a second instead.
        static float fps_ema = 0.0f;
        static float fps_shown = 0.0f;
        static float fps_acc = 0.0f;
        fps_ema = fps_ema <= 0.0f ? io.Framerate : fps_ema + (io.Framerate - fps_ema) * 0.1f;
        fps_acc += io.DeltaTime;
        if (fps_acc >= 0.5f || fps_shown <= 0.0f) { fps_shown = fps_ema; fps_acc = 0.0f; }
        ImGui::Text("FPS: %.1f (%.2f ms)", fps_shown, 1000.0f / fps_shown);
        ImGui::Text("Menu paused: %s", state.in_menu ? "On" : "Off");
        ImGui::Text("Left armed: %s", state.left_armed ? "On" : "Off");
        ImGui::Text("Right armed: %s", state.right_armed ? "On" : "Off");
        // The resets are modules of their own; without this line their live state was only
        // visible in the sections above, not in the debug readout.
        if (state.combat) {
            ImGui::Text("Jump reset: %s%s, last hit %s",
                        state.combat->jump.is_enabled() ? "On" : "Off",
                        state.combat->jump.busy() ? " (firing)" : "",
                        state.combat->jump.outcome_text());
            ImGui::Text("Sprint reset: %s%s", state.combat->sprint.is_enabled() ? "On" : "Off",
                        state.combat->sprint.busy() ? " (firing)" : "");
        } else {
            ImGui::TextDisabled("Jump/Sprint reset: unavailable (no virtual keyboard)");
        }
        // The bridge counters are the input to both resets. Seeing them rise while a reset
        // stays quiet points at the filters; seeing them flat points at the game or the mod.
        // A raw tick with no hurt step above it means the bridge saw damage but could not
        // name the attacker; a flat raw counter means the game never reported the hit.
        if (state.mc_linked)
            ImGui::Text("Bridge events: %lld hurt (%lld raw damage ticks), %lld hit",
                        (long long)state.mc_hurt.load(), (long long)state.mc_seen.load(),
                        (long long)state.mc_hit.load());
        else
            ImGui::TextDisabled("Bridge events: no live link");
        // Standing still must read "on the ground": if it does not, the mod cannot see the
        // player's posture and every hit is being skipped as mid-air.
        if (state.mc_linked) {
            const int g = state.mc_ground.load();
            const int w = state.mc_water.load();
            ImGui::Text("Posture now: %s | %s",
                        g == 1 ? "on the ground" : g == 0 ? "airborne" : "ground unknown",
                        w == 1 ? "in water" : w == 0 ? "dry" : "water unknown");
        }
    }
    end_panel();
}

// ---------------- Analytics ----------------

// The same three numbers for either reset: presses, the events they came from, and the reasons
// the rest did not fire. Read side by side they answer "is it working" without a fight log.
template <typename Module>
static void reset_stats_block(const char* name, const Module& m) {
    char skipped[192];
    m.skip_summary(skipped, sizeof skipped);
    ImGui::Text("%s: %s  |  %u fired of %lld events", name, m.is_enabled() ? "On" : "Off",
                (unsigned)m.fire_count(), m.event_count());
    // A small indent groups these under the module name; the old leading spaces rendered as a
    // 28 px gap and pushed the lines further right than the panel's own content.
    ImGui::Indent(6.0f);
    ImGui::TextDisabled("Last: %s", m.outcome_text());
    if (skipped[0]) ImGui::TextDisabled("Skipped: %s", skipped);
    ImGui::Unindent(6.0f);
}

static void draw_analytics_tab(GuiState& state, char* status_msg, float& status_timer) {
    ImGui::Spacing();
    begin_panel("Live", -1.0f, -1, OxIcon::Pulse);
    ImGui::TextDisabled("Left CPS");
    { const auto& t = state.left.tracker(); char ov[32]; snprintf(ov, sizeof(ov), "%.1f CPS", t.avg_cps());
      float g[Tracker::graph_size()]; int goff = 0; t.graph_copy(g, goff);
      ox_plot_lines("##lcps", g, Tracker::graph_size(), goff, ov, 0.0f, 35.0f, ImVec2(panel_inner(), 60)); }
    ImGui::TextDisabled("Right CPS");
    { const auto& t = state.right.tracker(); char ov[32]; snprintf(ov, sizeof(ov), "%.1f CPS", t.avg_cps());
      float g[Tracker::graph_size()]; int goff = 0; t.graph_copy(g, goff);
      ox_plot_lines("##rcps", g, Tracker::graph_size(), goff, ov, 0.0f, 35.0f, ImVec2(panel_inner(), 60)); }
    end_panel();

    begin_panel("Session", -1.0f, -1, OxIcon::Clock);
    {
        auto elapsed = std::chrono::steady_clock::now() - state.session_start;
        double session_secs = std::chrono::duration<double>(elapsed).count();
        int s_min = (int)session_secs / 60, s_sec = (int)session_secs % 60;
        int a_min = (int)state.active_time_s / 60, a_sec = (int)state.active_time_s % 60;
        double pct = session_secs > 0 ? state.active_time_s / session_secs * 100.0 : 0;
        uint64_t total = static_cast<uint64_t>(state.left.click_count()) +
                         static_cast<uint64_t>(state.right.click_count());
        double avg = state.active_time_s > 0 ? (double)total / state.active_time_s : 0;
        ImGui::Text("Duration: %dm %02ds", s_min, s_sec);
        ImGui::Text("Active: %dm %02ds (%.0f%%)", a_min, a_sec, pct);
        ImGui::Text("Total Clicks: %llu (L: %u | R: %u)",
                    (unsigned long long)total, state.left.click_count(), state.right.click_count());
        ImGui::Text("Session Avg CPS: %.1f", avg);
        ImGui::Text("Peak CPS - L: %.1f | R: %.1f", state.peak_cps_left, state.peak_cps_right);
        // The duration alone cannot say why it is small. These two stamps can: a fresh process
        // start or the Clear Data button are the only ways this block goes back to zero.
        auto clock_text = [](std::chrono::system_clock::time_point tp, char* out, size_t n) {
            const std::time_t t = std::chrono::system_clock::to_time_t(tp);
            std::tm tm{};
            localtime_r(&t, &tm);
            std::strftime(out, n, "%H:%M", &tm);
        };
        char started[16];
        clock_text(state.app_started_at, started, sizeof(started));
        if (state.session_cleared) {
            char cleared[16];
            clock_text(state.session_cleared_at, cleared, sizeof(cleared));
            ImGui::TextDisabled("App started %s - cleared %s with Clear Data", started, cleared);
        } else {
            ImGui::TextDisabled("App started %s - not cleared since", started);
        }
    }
    end_panel();

    begin_panel("Combat resets", -1.0f, -1, OxIcon::Keyboard);
    if (!state.combat) {
        ImGui::TextDisabled("Unavailable: the virtual keyboard could not be created");
    } else {
        reset_stats_block("Jump reset", state.combat->jump);
        ImGui::Spacing();
        reset_stats_block("Sprint reset", state.combat->sprint);
        ImGui::TextDisabled("Events are hits handed to the module; both are cleared with Clear Data");
    }
    end_panel();

    begin_panel("Recording & export", -1.0f, -1, OxIcon::Record);
    bool left_rec = state.left.tracker().is_recording();
    bool right_rec = state.right.tracker().is_recording();
    if (oxygen_checkbox("Record Left", &left_rec)) state.left.tracker().set_recording(left_rec);
    ImGui::SameLine();
    if (oxygen_checkbox("Record Right", &right_rec)) state.right.tracker().set_recording(right_rec);
    ImGui::TextDisabled("Left: %d samples  |  Right: %d samples",
                        state.left.tracker().history_size(), state.right.tracker().history_size());
    if (oxygen_button("Export CSV", ImVec2(120, 0), 0, 0, false, OxIcon::Export)) {
        std::string dir = ConfigFile::path();
        time_t now = time(nullptr); char ts[32]; strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", localtime(&now));
        bool any = false;
        if (state.left.tracker().history_size() > 0) { state.left.tracker().export_csv(dir + "/analytics_left_" + ts + ".csv"); any = true; }
        if (state.right.tracker().history_size() > 0) { state.right.tracker().export_csv(dir + "/analytics_right_" + ts + ".csv"); any = true; }
        if (any) { snprintf(status_msg, 128, "Exported to %s/", dir.c_str()); status_timer = 5.0f; }
        else { snprintf(status_msg, 128, "No data to export. Enable recording first."); status_timer = 3.0f; }
    }
    ImGui::SameLine();
    // Two-step, because this wipes the session clock, both click totals and both reset tallies
    // with no undo: a single stray click on this button used to look like the app losing its
    // analytics by itself.
    static double clear_confirm_until = 0.0;
    const double now_s = ImGui::GetTime();
    const bool confirm = now_s < clear_confirm_until;
    if (oxygen_button(confirm ? "Confirm clear" : "Clear Data", ImVec2(120, 0), 0, 0, false,
                      OxIcon::Trash)) {
        if (!confirm) {
            clear_confirm_until = now_s + 3.0;
            snprintf(status_msg, 128, "Click again to clear all analytics"); status_timer = 3.0f;
        } else {
            clear_confirm_until = 0.0;
            // Clear the live averages and graphs too, not just the CSV history: otherwise the
            // CPS cards keep their old numbers and the Session block keeps the old duration
            // and peak.
            state.left.tracker().reset();
            state.right.tracker().reset();
            state.left.reset_click_count();
            state.right.reset_click_count();
            state.session_start = std::chrono::steady_clock::now();
            state.active_time_s = 0.0;
            state.peak_cps_left = 0.0;
            state.peak_cps_right = 0.0;
            state.session_cleared = true;
            state.session_cleared_at = std::chrono::system_clock::now();
            if (state.combat) {
                state.combat->jump.clear_stats();
                state.combat->sprint.clear_stats();
            }
            snprintf(status_msg, 128, "Analytics data cleared"); status_timer = 3.0f;
        }
    }
    if (status_timer > 0) ImGui::TextColored(ok_text_color(), "%s", status_msg);
    end_panel();
}

// ---------------- main loop ----------------

void gui_run(GuiState& state) {
    setup_kde_cursor();
    {
        float r, g, b;
        if (read_kde_color("Colors:Window", "BackgroundNormal", r, g, b)) g_body_color = ImVec4(r, g, b, 1.0f);
        if (read_kde_color("Colors:Window", "ForegroundNormal", r, g, b)) g_text_color = ImVec4(r, g, b, 1.0f);
    }
    load_kde_titlebar_edges();
    if (!glfwInit()) { fprintf(stderr, "Failed to initialize GLFW\n"); return; }
    // A Wayland window has no icon of its own: the compositor resolves it by matching the
    // window's app_id against an installed desktop entry's Icon. GLFW only sets an app id when
    // it is given one, so without this the window has none and KWin draws a generic icon.
    // The same name goes to the X11 class, which is what the desktop entry's StartupWMClass
    // matches on an X11 session.
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "aeroclicker");
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "aeroclicker");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "aeroclicker");
#endif
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_DECORATED, GLFW_TRUE);
    // The home page stacks both clicker cards, the slot strip and both reset cards. The cards no
    // longer carry a speed slider, so a slightly narrower, shorter window still shows the whole
    // page, capped to the monitor's work area so a short screen cannot open taller than the
    // display.
    int launch_w = 700, launch_h = 720;
    if (GLFWmonitor* monitor = glfwGetPrimaryMonitor()) {
        int mx = 0, my = 0, mw = 0, mh = 0;
        glfwGetMonitorWorkarea(monitor, &mx, &my, &mw, &mh);
        // The workarea excludes the panel but not the window decoration, so leave room for
        // the titlebar as well. At 125 % scaling the old 820 px client area (plus decorations)
        // could land below the screen and hide the bottom of the Advanced tab.
        if (mh > 0) {
            const int room = mh - 72;
            if (launch_h > room) launch_h = room;
            if (launch_h < 520) launch_h = 520;
        }
    }
    GLFWwindow* window = glfwCreateWindow(launch_w, launch_h, "AeroClicker", nullptr, nullptr);
    if (GLFWcursor* cur = glfwCreateStandardCursor(GLFW_ARROW_CURSOR))
        glfwSetCursor(window, cur);
    if (!window) { fprintf(stderr, "Failed to create GLFW window\n"); glfwTerminate(); return; }
    glfwSetWindowSizeLimits(window, 560, 420, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    setup_key_callbacks(window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    {
        const char* candidates[] = {
            "/usr/share/fonts/inter/Inter-Regular.otf",
            "/usr/share/fonts/truetype/inter/Inter-Regular.otf",
            "/usr/share/fonts/roboto/Roboto-Regular.ttf",
            "/usr/share/fonts/truetype/roboto/Roboto-Regular.ttf",
            "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/ubuntu/Ubuntu-R.ttf",
            "/usr/share/fonts/cantarell/Cantarell-VF.otf",
            "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        };
        ImFont* font = nullptr;
        for (const char* p : candidates) {
            if (FILE* f = fopen(p, "rb")) { fclose(f); snprintf(s_font_path, sizeof(s_font_path), "%s", p); font = io.Fonts->AddFontFromFileTTF(p, 18.0f); break; }
        }
        if (!font) io.Fonts->AddFontDefault();
        set_big_font(s_font_path[0] ? io.Fonts->AddFontFromFileTTF(s_font_path, 30.0f) : nullptr);
    }
    setup_oxygen_theme(state.config.accent_preset, state.config.accent_r, state.config.accent_g, state.config.accent_b);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    static char profile_name_buf[64] = "";
    int selected_profile = -1;
    std::vector<std::string> profiles;
    refresh_profiles(profiles);
    char status_msg[128] = "";
    float status_timer = 0;
    int current_tab = 0;   // pin / always_on_top removed entirely

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();

        // ---- fractional scaling (Wayland wp-fractional-scale):
        int win_w = 1, win_h = 1, fb_w = 1, fb_h = 1;
        glfwGetWindowSize(window, &win_w, &win_h);
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        if (win_w < 1) win_w = 1;
        if (win_h < 1) win_h = 1;
        if (fb_w < 1) fb_w = win_w;
        if (fb_h < 1) fb_h = win_h;
        const float ui_scale = (float)fb_w / (float)win_w;
        io.DisplaySize = ImVec2((float)win_w, (float)win_h);
        io.DisplayFramebufferScale = ImVec2(ui_scale, ui_scale);

        if (s_font_scale != ui_scale) {
            s_font_scale = ui_scale;
            io.Fonts->Clear();
            ImFont* f = s_font_path[0] ? io.Fonts->AddFontFromFileTTF(s_font_path, 18.0f * ui_scale) : nullptr;
            if (!f) f = io.Fonts->AddFontDefault();
            f->Scale = 1.0f / ui_scale;
            ImFont* big = s_font_path[0] ? io.Fonts->AddFontFromFileTTF(s_font_path, 30.0f * ui_scale) : nullptr;
            if (big) big->Scale = 1.0f / ui_scale;
            set_big_font(big);
            ImGui_ImplOpenGL3_DestroyDeviceObjects();
            ImGui_ImplOpenGL3_CreateDeviceObjects();
        }

        ImGui::NewFrame();

        {
            ImDrawList* bgdl = ImGui::GetBackgroundDrawList();
            // Continue Oxygen's window background into the client area. The decoration paints
            // the titlebar half of that gradient itself; we paint the client half using the
            // same KDE maths and the same yShift the Oxygen widget style uses, so the two
            // halves join seamlessly without re-creating (or drawing over) the decoration.
            bgdl->AddRectFilled(ImVec2(0, 0), ImVec2((float)win_w, (float)win_h), OxCol(g_body_color));
            draw_oxygen_background(bgdl, (float)win_w, (float)win_h,
                                   glfwGetWindowAttrib(window, GLFW_FOCUSED) != 0);
            // A 1px line at y=0 would cut the surface exactly where the decoration hands over.
            if (!g_tb_edge_valid)
                bgdl->AddLineH(0.0f, (float)win_w, 0.0f,
                               ox_is_light() ? OxCol(ox_tint(g_body_color, -0.30f), 70)
                                             : OxCol(mulc(g_body_color, 2.20f), 70));
        }

        // Synthesized clicks must never land on AeroClicker's own window: while the clicker
        // runs they arrive faster than the user's press, ImGui keeps seeing the button
        // already held and every real click on the UI is swallowed. So pause whenever the
        // cursor is over the app (a synthesized click fires under the pointer, so our own
        // window is the only way one can reach us). Kept outside the Begin() block so a
        // hidden/minimized window (Begin returns false) still clears the pause.
        const bool over_app = glfwGetWindowAttrib(window, GLFW_HOVERED) || ui_pointer_over_window();
        state.left.set_paused(over_app);
        state.right.set_paused(over_app);
        // The input thread forwards physical clicks instead of using them to arm the clicker
        // while the pointer is over the app (see MOUSE activation mode).
        state.ui_hovered = over_app;

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2((float)win_w, (float)win_h));
        ImGuiWindowFlags wf = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoBackground;

        if (ImGui::Begin("AeroClicker", nullptr, wf)) {
            // global session accounting (runs every frame, independent of tab)
            {
                const auto& lt = state.left.tracker();
                const auto& rt = state.right.tracker();
                if (state.left.is_enabled() || state.right.is_enabled()) state.active_time_s += io.DeltaTime;
                if (state.left.is_enabled())  { double c = lt.avg_cps(); if (c > state.peak_cps_left)  state.peak_cps_left = c; }
                if (state.right.is_enabled()) { double c = rt.avg_cps(); if (c > state.peak_cps_right) state.peak_cps_right = c; }
                if (!state.config.macros_enabled && state.macro_runner.is_running())
                    state.macro_runner.stop();
            }

            // top bar: tab row with L/R indicators inline, flush right (pin removed).
            // Sticky: its space is reserved at the top of the scrolling content, but the bar
            // itself is drawn at the end of the frame, pinned to the window top, after the
            // content has been clipped at the bar's bottom edge.
            bool l_on = state.left.is_enabled() || state.left_armed;
            bool r_on = state.right.is_enabled() || state.right_armed;
            const ImGuiStyle& st = ImGui::GetStyle();
            // Fixed to the window's top edge: GetCursorScreenPos() already has the scroll
            // subtracted, so it cannot be used for a pinned bar.
            const ImVec2 header_pos(ImGui::GetWindowPos().x + st.WindowPadding.x,
                                    ImGui::GetWindowPos().y + st.WindowPadding.y);
            const float header_right = header_pos.x + ImGui::GetContentRegionAvail().x;  // shrinks when scrollbar is reserved
            // The bar and the gap below it. The tab draw functions add their own top Spacing,
            // exactly as they did when the bar was part of the flowing layout.
            const float header_h = ImGui::GetFrameHeight() + st.ItemSpacing.y;
            const float content_top = header_pos.y + header_h;
            ImGui::Dummy(ImVec2(0.0f, header_h));

            // Clip the scrolling body so it slides under the bar instead of over it; items
            // fully above the edge are culled, so they cannot be clicked through the bar.
            ImGui::PushClipRect(ImVec2(0.0f, content_top), ImVec2((float)win_w, (float)win_h), true);
            // Publish the edited profiles to the clicker threads, which read an immutable copy:
            // a slider drag can no longer race with the interval math.
            state.left.set_profile(state.config.left);
            state.right.set_profile(state.config.right);
            switch (current_tab) {
                case 0: draw_home_tab(state); break;
                case 1: draw_mod_tab(state); break;
                case 2: draw_settings_tab(state, profiles, selected_profile, profile_name_buf, status_msg, status_timer); break;
                case 3: draw_advanced_tab(state); break;
                case 4: draw_macros_tab(state); break;
                case 5: draw_analytics_tab(state, status_msg, status_timer); break;
            }
            ImGui::PopClipRect();
            oxygen_scrollbar(content_top);

            // A single crisp separator under the floating bar, but only while the page actually
            // scrolls: with no scrollbar there is nothing to separate the bar from, so the rule
            // would just be a stray line across the top of the content.
            if (ImGui::GetScrollMaxY() > 0.0f) {
                const float s = ImGui::GetIO().DisplayFramebufferScale.x;
                const float scale = s > 0.0f ? s : 1.0f;
                const float ly = floorf(content_top * scale) / scale;
                // Opaque on purpose: the scrollbar track is darker than the window body, so
                // a translucent rule blended into it and looked as if the line stopped at the
                // track. A solid hairline is identical over both surfaces.
                const ImU32 lc = ox_is_light()
                    ? OxCol(ox_tint(g_body_color, -0.25f))
                    : OxCol(mulc(g_body_color, 1.85f));
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const ImVec2 wp = ImGui::GetWindowPos();
                const ImVec2 ws = ImGui::GetWindowSize();
                dl->PushClipRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), false);
                dl->AddRectFilled(ImVec2(0.0f, ly), ImVec2((float)win_w, ly + 1.0f / scale), lc);
                dl->PopClipRect();
            }

            draw_top_bar(state, current_tab, l_on, r_on, header_pos, header_right);
        }
        ImGui::End();

        ImGui::Render();
        glViewport(0, 0, fb_w, fb_h);
        glClearColor(g_body_color.x, g_body_color.y, g_body_color.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    ConfigFile::save(state.config);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
}
