#pragma once
#include "clicker_config.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

class ConfigFile {
public:
    // A profile is a plain file name inside the config directory, and the Settings tab passes
    // through exactly what was typed there. Anything that could climb out of that directory is
    // refused, so a name like "../../.bashrc" cannot overwrite a file somewhere else.
    static bool valid_name(const std::string& n) {
        if (n.empty() || n.size() > 64) return false;
        if (n[0] == '.') return false;
        return n.find('/') == std::string::npos && n.find('\\') == std::string::npos;
    }

    // Overrides where the config lives, for when HOME is not the user's home: as root the app
    // redirects HOME to /tmp so GTK cannot trip over an unreadable icon theme, and the config
    // must not follow it into a world-writable directory. `owner` is chowned onto everything
    // written, because sudo writes as root but the files belong to the login user.
    static void use_dir(const std::string& dir, uid_t owner = static_cast<uid_t>(-1),
                        gid_t group = static_cast<gid_t>(-1)) {
        dir_override() = dir;
        owner_uid() = owner;
        owner_gid() = group;
    }

    static std::string path() {
        if (!dir_override().empty()) return dir_override();
        // Resolved once per run. AeroClicker used to be called Ghast Clicker, so if the new
        // directory does not exist yet but the old one does, seed it from the old directory:
        // existing profiles, keybinds and macros survive the rename.
        static const std::string dir = [] {
            const char* home = getenv("HOME");
            if (!home) home = "/tmp";
            const std::string base = std::string(home) + "/.config";
            const std::string current = base + "/aeroclicker";
            const std::string legacy = base + "/ghast-clicker";

            struct stat st;
            if (stat(current.c_str(), &st) != 0 && stat(legacy.c_str(), &st) == 0) {
                std::error_code ec;
                std::filesystem::copy(legacy, current,
                    std::filesystem::copy_options::recursive |
                    std::filesystem::copy_options::copy_symlinks, ec);
            }
            return current;
        }();
        return dir;
    }

private:
    static std::string& dir_override() { static std::string d; return d; }
    static uid_t& owner_uid() { static uid_t u = static_cast<uid_t>(-1); return u; }
    static gid_t& owner_gid() { static gid_t g = static_cast<gid_t>(-1); return g; }

public:
    static void write_profile(FILE* f, const char* prefix, const ClickerProfile& p) {
        fprintf(f, "%s.cps_mean %g\n", prefix, p.cps_mean);
        fprintf(f, "%s.cps_stddev %g\n", prefix, p.cps_stddev);
        fprintf(f, "%s.cps_min %g\n", prefix, p.cps_min);
        fprintf(f, "%s.cps_max %g\n", prefix, p.cps_max);
        fprintf(f, "%s.cps_minmax_fallout %g\n", prefix, p.cps_minmax_fallout);
        fprintf(f, "%s.spike_chance %g\n", prefix, p.spike_chance);
        fprintf(f, "%s.spike_min %g\n", prefix, p.spike_min);
        fprintf(f, "%s.spike_max %g\n", prefix, p.spike_max);
        fprintf(f, "%s.stutter_chance %g\n", prefix, p.stutter_chance);
        fprintf(f, "%s.stutter_min %g\n", prefix, p.stutter_min);
        fprintf(f, "%s.stutter_max %g\n", prefix, p.stutter_max);
        fprintf(f, "%s.hold_ms_mean %g\n", prefix, p.hold_ms_mean);
        fprintf(f, "%s.hold_ms_stddev %g\n", prefix, p.hold_ms_stddev);
        fprintf(f, "%s.hold_ms_min %g\n", prefix, p.hold_ms_min);
        fprintf(f, "%s.hold_ms_max %g\n", prefix, p.hold_ms_max);
        fprintf(f, "%s.hold_ms_heavy_chance %g\n", prefix, p.hold_ms_heavy_chance);
        fprintf(f, "%s.hold_ms_heavy_min %g\n", prefix, p.hold_ms_heavy_min);
        fprintf(f, "%s.hold_ms_heavy_max %g\n", prefix, p.hold_ms_heavy_max);
        fprintf(f, "%s.rhythm_volatility %g\n", prefix, p.rhythm_volatility);
        fprintf(f, "%s.rhythm_tension %g\n", prefix, p.rhythm_tension);
        fprintf(f, "%s.start_delay_ms %g\n", prefix, p.start_delay_ms);
        fprintf(f, "%s.double_click_chance %g\n", prefix, p.double_click_chance);
        fprintf(f, "%s.double_click_delay_min %g\n", prefix, p.double_click_delay_min);
        fprintf(f, "%s.double_click_delay_max %g\n", prefix, p.double_click_delay_max);
        fprintf(f, "%s.breaks_enabled %d\n", prefix, p.breaks_enabled ? 1 : 0);
        fprintf(f, "%s.break_interval_min %g\n", prefix, p.break_interval_min);
        fprintf(f, "%s.break_interval_max %g\n", prefix, p.break_interval_max);
        fprintf(f, "%s.break_duration_min %g\n", prefix, p.break_duration_min);
        fprintf(f, "%s.break_duration_max %g\n", prefix, p.break_duration_max);
        fprintf(f, "%s.distribution %d\n", prefix, static_cast<int>(p.distribution));
        fprintf(f, "%s.hold_drift_ms %g\n", prefix, p.hold_drift_ms);
        fprintf(f, "%s.hold_drift_tension %g\n", prefix, p.hold_drift_tension);
    }

    static void read_profile_key(const char* key, double val, const char* prefix, ClickerProfile& p) {
        char buf[96];
        auto match = [&](const char* field) {
            snprintf(buf, sizeof(buf), "%s.%s", prefix, field);
            return strcmp(key, buf) == 0;
        };
        if (match("cps_mean")) p.cps_mean = val;
        else if (match("cps_stddev")) p.cps_stddev = val;
        else if (match("cps_min")) p.cps_min = val;
        else if (match("cps_max")) p.cps_max = val;
        else if (match("cps_minmax_fallout")) p.cps_minmax_fallout = val;
        else if (match("spike_chance")) p.spike_chance = val;
        else if (match("spike_min")) p.spike_min = val;
        else if (match("spike_max")) p.spike_max = val;
        else if (match("stutter_chance")) p.stutter_chance = val;
        else if (match("stutter_min")) p.stutter_min = val;
        else if (match("stutter_max")) p.stutter_max = val;
        else if (match("hold_ms_mean")) p.hold_ms_mean = val;
        else if (match("hold_ms_stddev")) p.hold_ms_stddev = val;
        else if (match("hold_ms_min")) p.hold_ms_min = val;
        else if (match("hold_ms_max")) p.hold_ms_max = val;
        else if (match("hold_ms_heavy_chance")) p.hold_ms_heavy_chance = val;
        else if (match("hold_ms_heavy_min")) p.hold_ms_heavy_min = val;
        else if (match("hold_ms_heavy_max")) p.hold_ms_heavy_max = val;
        else if (match("rhythm_volatility")) p.rhythm_volatility = val;
        else if (match("rhythm_tension")) p.rhythm_tension = val;
        else if (match("start_delay_ms")) p.start_delay_ms = val;
        else if (match("double_click_chance")) p.double_click_chance = val;
        else if (match("double_click_delay_min")) p.double_click_delay_min = val;
        else if (match("double_click_delay_max")) p.double_click_delay_max = val;
        else if (match("breaks_enabled")) p.breaks_enabled = (int)val != 0;
        else if (match("break_interval_min")) p.break_interval_min = val;
        else if (match("break_interval_max")) p.break_interval_max = val;
        else if (match("break_duration_min")) p.break_duration_min = val;
        else if (match("break_duration_max")) p.break_duration_max = val;
        else if (match("distribution")) {
            // 2 is UNIFORM, 0 is GAUSSIAN. 1 was POISSON, which no longer exists: a profile
            // saved with it comes back as Gaussian instead of silently becoming uniform.
            p.distribution = static_cast<int>(val) == 2 ? DistributionType::UNIFORM
                                                        : DistributionType::GAUSSIAN;
        }
        else if (match("hold_drift_ms")) p.hold_drift_ms = val;
        else if (match("hold_drift_tension")) p.hold_drift_tension = val;
    }

    static bool read_combat_key(const char* key, double val, Config& cfg) {
        JumpResetProfile& j = cfg.jump_reset;
        SprintResetProfile& s = cfg.sprint_reset;
        if (!strcmp(key, "jump_reset.chance")) j.chance = val;
        else if (!strcmp(key, "jump_reset.delay_ms_mean")) j.delay_ms_mean = val;
        else if (!strcmp(key, "jump_reset.delay_ms_stddev")) j.delay_ms_stddev = val;
        else if (!strcmp(key, "jump_reset.delay_ms_min")) j.delay_ms_min = val;
        else if (!strcmp(key, "jump_reset.delay_ms_max")) j.delay_ms_max = val;
        else if (!strcmp(key, "jump_reset.hold_ms_mean")) j.hold_ms_mean = val;
        else if (!strcmp(key, "jump_reset.hold_ms_stddev")) j.hold_ms_stddev = val;
        else if (!strcmp(key, "jump_reset.hold_ms_min")) j.hold_ms_min = val;
        else if (!strcmp(key, "jump_reset.hold_ms_max")) j.hold_ms_max = val;
        else if (!strcmp(key, "jump_reset.cooldown_ms")) j.cooldown_ms = val;
        else if (!strcmp(key, "jump_reset.forward_only")) j.forward_only = (int)val != 0;
        else if (!strcmp(key, "jump_reset.moving_only")) j.moving_only = (int)val != 0;
        else if (!strcmp(key, "jump_reset.allow_in_menu")) j.allow_in_menu = (int)val != 0;
        else if (!strcmp(key, "jump_reset.use_slot_filter")) j.use_slot_filter = (int)val != 0;
        else if (!strcmp(key, "jump_reset.disable_in_water")) j.disable_in_water = (int)val != 0;
        else if (!strcmp(key, "jump_reset.require_on_ground")) j.require_on_ground = (int)val != 0;
        else if (!strcmp(key, "jump_reset.ground_grace_ms")) j.ground_grace_ms = val;
        else if (!strcmp(key, "sprint_reset.mode")) s.mode = static_cast<SprintResetMode>((int)val);
        else if (!strcmp(key, "sprint_reset.chance")) s.chance = val;
        else if (!strcmp(key, "sprint_reset.delay_ms_min")) s.delay_ms_min = val;
        else if (!strcmp(key, "sprint_reset.delay_ms_max")) s.delay_ms_max = val;
        else if (!strcmp(key, "sprint_reset.duration_ticks_mean")) s.duration_ticks_mean = val;
        else if (!strcmp(key, "sprint_reset.duration_ticks_stddev")) s.duration_ticks_stddev = val;
        else if (!strcmp(key, "sprint_reset.duration_ticks_min")) s.duration_ticks_min = val;
        else if (!strcmp(key, "sprint_reset.duration_ticks_max")) s.duration_ticks_max = val;
        else if (!strcmp(key, "sprint_reset.tap_jitter_ms")) s.tap_jitter_ms = val;
        else if (!strcmp(key, "sprint_reset.cooldown_ms")) s.cooldown_ms = val;
        else if (!strcmp(key, "sprint_reset.forward_only")) s.forward_only = (int)val != 0;
        else if (!strcmp(key, "sprint_reset.use_slot_filter")) s.use_slot_filter = (int)val != 0;
        else return false;
        return true;
    }

    // Values from disk and from the command line are untrusted. A hand-edited profile could
    // hold a negative stddev (undefined for std::normal_distribution), a break window that
    // never ends, or a key code outside the keyboard; clamp everything that reaches the model.
    static void sanitize(Config& cfg) {
        auto clamp = [](double v, double lo, double hi) {
            return v < lo ? lo : (v > hi ? hi : v);
        };
        auto clean = [&](ClickerProfile& p) {
            p.cps_mean = clamp(p.cps_mean, CPS_MEAN_LO, CPS_MEAN_HI);
            p.cps_stddev = clamp(p.cps_stddev, 0.0, 10.0);
            p.cps_min = clamp(p.cps_min, 0.5, CPS_MIN_HI);
            p.cps_max = clamp(p.cps_max, p.cps_min, CPS_MAX_HI);
            p.cps_minmax_fallout = clamp(p.cps_minmax_fallout, 0.0, 10.0);
            p.spike_chance = clamp(p.spike_chance, 0.0, 1.0);
            p.spike_min = clamp(p.spike_min, 0.0, 40.0);
            p.spike_max = clamp(p.spike_max, p.spike_min, 40.0);
            p.stutter_chance = clamp(p.stutter_chance, 0.0, 1.0);
            p.stutter_min = clamp(p.stutter_min, 0.0, 40.0);
            p.stutter_max = clamp(p.stutter_max, p.stutter_min, 40.0);
            p.hold_ms_mean = clamp(p.hold_ms_mean, 1.0, 400.0);
            p.hold_ms_stddev = clamp(p.hold_ms_stddev, 0.0, 100.0);
            p.hold_ms_min = clamp(p.hold_ms_min, 0.5, 400.0);
            p.hold_ms_max = clamp(p.hold_ms_max, p.hold_ms_min, 400.0);
            p.hold_ms_heavy_chance = clamp(p.hold_ms_heavy_chance, 0.0, 1.0);
            p.hold_ms_heavy_min = clamp(p.hold_ms_heavy_min, 0.0, 400.0);
            p.hold_ms_heavy_max = clamp(p.hold_ms_heavy_max, p.hold_ms_heavy_min, 400.0);
            p.rhythm_volatility = clamp(p.rhythm_volatility, 0.0, 10.0);
            p.rhythm_tension = clamp(p.rhythm_tension, 0.0, 1.0);
            p.start_delay_ms = clamp(p.start_delay_ms, 0.0, 10000.0);
            p.double_click_chance = clamp(p.double_click_chance, 0.0, 1.0);
            p.double_click_delay_min = clamp(p.double_click_delay_min, 0.0, 1000.0);
            p.double_click_delay_max = clamp(p.double_click_delay_max, p.double_click_delay_min, 1000.0);
            p.break_interval_min = clamp(p.break_interval_min, 1.0, 3600.0);
            p.break_interval_max = clamp(p.break_interval_max, p.break_interval_min, 3600.0);
            p.break_duration_min = clamp(p.break_duration_min, 0.0, 60.0);
            p.break_duration_max = clamp(p.break_duration_max, p.break_duration_min, 60.0);
            p.hold_drift_ms = clamp(p.hold_drift_ms, 0.0, 50.0);
            p.hold_drift_tension = clamp(p.hold_drift_tension, 0.0, 1.0);
        };
        clean(cfg.left);
        clean(cfg.right);

        // Left, right and middle mouse are game inputs (mining, placing, pick block), so a
        // global hotkey on them fires every time the game uses that button. Old configs that
        // bound one are moved back to the default instead of toggling modules mid-fight.
        auto key = [](int& k, int fallback) {
            if (k < 0 || k > KEY_MAX ||
                k == BTN_LEFT || k == BTN_RIGHT || k == BTN_MIDDLE)
                k = fallback;
        };
        key(cfg.key_left, KEY_F6);
        key(cfg.key_right, KEY_F7);
        key(cfg.key_jump_reset, KEY_F9);
        key(cfg.key_sprint_reset, KEY_F10);

        JumpResetProfile& j = cfg.jump_reset;
        j.chance = clamp(j.chance, 0.0, 1.0);
        j.delay_ms_mean = clamp(j.delay_ms_mean, 0.0, 5000.0);
        j.delay_ms_stddev = clamp(j.delay_ms_stddev, 0.0, 5000.0);
        j.delay_ms_min = clamp(j.delay_ms_min, 0.0, 5000.0);
        j.delay_ms_max = clamp(j.delay_ms_max, j.delay_ms_min, 5000.0);
        j.hold_ms_mean = clamp(j.hold_ms_mean, 0.0, 5000.0);
        j.hold_ms_stddev = clamp(j.hold_ms_stddev, 0.0, 5000.0);
        j.hold_ms_min = clamp(j.hold_ms_min, 0.0, 5000.0);
        j.hold_ms_max = clamp(j.hold_ms_max, j.hold_ms_min, 5000.0);
        j.cooldown_ms = clamp(j.cooldown_ms, 0.0, 60000.0);
        j.ground_grace_ms = clamp(j.ground_grace_ms, 0.0, 500.0);
        // "Forward only" is the narrower of the two movement filters and already implies
        // "moving"; a config that somehow holds both behaves as forward-only, so store that.
        if (j.forward_only) j.moving_only = false;

        SprintResetProfile& s = cfg.sprint_reset;
        s.chance = clamp(s.chance, 0.0, 1.0);
        s.delay_ms_min = clamp(s.delay_ms_min, 0.0, 5000.0);
        s.delay_ms_max = clamp(s.delay_ms_max, s.delay_ms_min, 5000.0);
        s.duration_ticks_mean = clamp(s.duration_ticks_mean, 1.0, 10.0);
        s.duration_ticks_stddev = clamp(s.duration_ticks_stddev, 0.0, 10.0);
        s.duration_ticks_min = clamp(s.duration_ticks_min, 1.0, 10.0);
        s.duration_ticks_max = clamp(s.duration_ticks_max, s.duration_ticks_min, 10.0);
        s.cooldown_ms = clamp(s.cooldown_ms, 0.0, 60000.0);
        s.tap_jitter_ms = clamp(s.tap_jitter_ms, 0.0, 40.0);

        if (cfg.left_gate < 0) cfg.left_gate = 0;
        if (cfg.left_gate > 3) cfg.left_gate = 3;
        if (cfg.accent_preset < 0 || cfg.accent_preset > 6) cfg.accent_preset = 0;
        cfg.accent_r = static_cast<float>(clamp(cfg.accent_r, 0.0, 1.0));
        cfg.accent_g = static_cast<float>(clamp(cfg.accent_g, 0.0, 1.0));
        cfg.accent_b = static_cast<float>(clamp(cfg.accent_b, 0.0, 1.0));

        for (Macro& m : cfg.macros) {
            key(m.key_bind, 0);   // 0 means unbound
            m.step_count = std::max(0, std::min(m.step_count, MAX_MACRO_STEPS));
            for (int i = 0; i < m.step_count; i++) {
                MacroStep& st = m.steps[i];
                if (static_cast<int>(st.action) < 0 || static_cast<int>(st.action) > 3)
                    st.action = MacroAction::LEFT_CLICK;
                st.count = std::max(0, std::min(st.count, 1000));
                st.delay_ms = clamp(st.delay_ms, 0.0, 600000.0);
                if (st.slot < 0) st.slot = 0;
                if (st.slot > 8) st.slot = 8;
            }
        }
    }

    static bool load(Config& cfg, const std::string& filename = "config") {
        if (!valid_name(filename)) return false;
        std::string p = path() + "/" + filename;
        FILE* f = fopen(p.c_str(), "r");
        if (!f) return false;

        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char key[96];
            double val;
            if (sscanf(line, "%95s %lf", key, &val) != 2) continue;
            read_profile_key(key, val, "left", cfg.left);
            read_profile_key(key, val, "right", cfg.right);

            if (!strcmp(key, "key_left")) cfg.key_left = (int)val;
            else if (!strcmp(key, "key_right")) cfg.key_right = (int)val;
            else if (!strcmp(key, "accent_preset")) cfg.accent_preset = (int)val;
            else if (!strcmp(key, "accent_r")) cfg.accent_r = val;
            else if (!strcmp(key, "accent_g")) cfg.accent_g = val;
            else if (!strcmp(key, "accent_b")) cfg.accent_b = val;
            else if (!strcmp(key, "left_mode")) cfg.left_mode = (int)val == 0 ? ActivationMode::TOGGLE : ((int)val == 1 ? ActivationMode::HOLD : ActivationMode::MOUSE);
            else if (!strcmp(key, "right_mode")) cfg.right_mode = (int)val == 0 ? ActivationMode::TOGGLE : ((int)val == 1 ? ActivationMode::HOLD : ActivationMode::MOUSE);
            else if (!strcmp(key, "slot_auto_enabled")) cfg.slot_auto_enabled = (int)val != 0;
            else if (!strcmp(key, "pause_in_menu")) cfg.pause_in_menu = (int)val != 0;
            else if (!strcmp(key, "only_in_mc_window")) cfg.only_in_mc_window = (int)val != 0;
            else if (!strcmp(key, "right_placeable_only")) cfg.right_placeable_only = (int)val != 0;
            else if (!strcmp(key, "right_gate_no_bed")) cfg.right_gate_no_bed = (int)val != 0;
            else if (!strcmp(key, "right_look_block")) cfg.right_look_block = (int)val != 0;
            else if (!strcmp(key, "right_skip_interactive")) cfg.right_skip_interactive = (int)val != 0;
            else if (!strcmp(key, "key_jump_reset")) cfg.key_jump_reset = (int)val;
            else if (!strcmp(key, "key_sprint_reset")) cfg.key_sprint_reset = (int)val;
            else if (!strcmp(key, "jump_reset_enabled")) cfg.jump_reset_enabled = (int)val != 0;
            else if (!strcmp(key, "sprint_reset_enabled")) cfg.sprint_reset_enabled = (int)val != 0;
            else if (read_combat_key(key, val, cfg)) { }
            else if (!strcmp(key, "left_gate")) {
                cfg.left_gate = (int)val;
                if (cfg.left_gate < 0) cfg.left_gate = 0;
                if (cfg.left_gate > 3) cfg.left_gate = 3;
            }
            else if (!strcmp(key, "left_gate_fireball")) cfg.left_gate_fireball = (int)val != 0;
            else if (!strcmp(key, "audio_enabled")) cfg.audio_enabled = (int)val != 0;
            else if (!strcmp(key, "macro_count")) { /* counted implicitly */ }
            else {
                bool handled = false;
                for (int i = 0; i < 9 && !handled; i++) {
                    char sbuf[32];
                    snprintf(sbuf, sizeof(sbuf), "left_slot_%d", i);
                    if (!strcmp(key, sbuf)) { cfg.left_slots[i] = (int)val != 0; handled = true; }
                    snprintf(sbuf, sizeof(sbuf), "right_slot_%d", i);
                    if (!strcmp(key, sbuf)) { cfg.right_slots[i] = (int)val != 0; handled = true; }
                }
                for (int m = 0; m < MAX_MACROS && !handled; m++) {
                    char buf[64];
                    snprintf(buf, sizeof(buf), "macro_%d.name", m);
                    if (!strcmp(key, buf)) {
                        const char* name_start = strstr(line, buf);
                        if (name_start) {
                            name_start += strlen(buf);
                            while (*name_start == ' ') name_start++;
                            strncpy(cfg.macros[m].name, name_start, 31);
                            cfg.macros[m].name[31] = '\0';
                            char* nl = strchr(cfg.macros[m].name, '\n');
                            if (nl) *nl = '\0';
                        }
                        handled = true; break;
                    }
                    snprintf(buf, sizeof(buf), "macro_%d.loop", m);
                    if (!strcmp(key, buf)) { cfg.macros[m].loop = (int)val != 0; handled = true; break; }
                    snprintf(buf, sizeof(buf), "macro_%d.key_bind", m);
                    if (!strcmp(key, buf)) { cfg.macros[m].key_bind = (int)val; handled = true; break; }
                    snprintf(buf, sizeof(buf), "macro_%d.step_count", m);
                    if (!strcmp(key, buf)) { cfg.macros[m].step_count = std::min((int)val, MAX_MACRO_STEPS); handled = true; break; }
                    for (int s = 0; s < MAX_MACRO_STEPS && !handled; s++) {
                        snprintf(buf, sizeof(buf), "macro_%d.step_%d.action", m, s);
                        if (!strcmp(key, buf)) { cfg.macros[m].steps[s].action = static_cast<MacroAction>((int)val); handled = true; break; }
                        snprintf(buf, sizeof(buf), "macro_%d.step_%d.count", m, s);
                        if (!strcmp(key, buf)) { cfg.macros[m].steps[s].count = (int)val; handled = true; break; }
                        snprintf(buf, sizeof(buf), "macro_%d.step_%d.delay_ms", m, s);
                        if (!strcmp(key, buf)) { cfg.macros[m].steps[s].delay_ms = val; handled = true; break; }
                        snprintf(buf, sizeof(buf), "macro_%d.step_%d.slot", m, s);
                        if (!strcmp(key, buf)) { cfg.macros[m].steps[s].slot = (int)val; handled = true; break; }
                    }
                }
            }
        }
        if (cfg.accent_preset < 0 || cfg.accent_preset > 6) cfg.accent_preset = 0;
        // A hand-edited sprint mode must stay inside the enum.
        int sm = static_cast<int>(cfg.sprint_reset.mode);
        if (sm < 0 || sm > 2) sm = 0;
        cfg.sprint_reset.mode = static_cast<SprintResetMode>(sm);
        // The resets never come back enabled: the clickers start switched off after a restart
        // too, and a build that starts jumping the moment it launches is the surprise this
        // avoids. The toggle is a session choice, so the old keys are read and thrown away.
        cfg.jump_reset_enabled = false;
        cfg.sprint_reset_enabled = false;
        fclose(f);
        sanitize(cfg);
        return true;
    }

    static bool save(const Config& cfg, const std::string& filename = "config") {
        if (!valid_name(filename)) return false;
        std::string dir = path();
        mkdir(dir.c_str(), 0755);

        std::string p = dir + "/" + filename;
        // Written beside the target and renamed into place: truncating the live file first
        // means a crash or a full disk part-way through loses every setting.
        std::string tmp = p + ".tmp";
        FILE* f = fopen(tmp.c_str(), "w");
        if (!f) return false;

        write_profile(f, "left", cfg.left);
        write_profile(f, "right", cfg.right);

        fprintf(f, "key_left %d\n", cfg.key_left);
        fprintf(f, "key_right %d\n", cfg.key_right);
        fprintf(f, "key_jump_reset %d\n", cfg.key_jump_reset);
        fprintf(f, "key_sprint_reset %d\n", cfg.key_sprint_reset);
        fprintf(f, "accent_preset %d\n", cfg.accent_preset);
        fprintf(f, "accent_r %f\n", cfg.accent_r);
        fprintf(f, "accent_g %f\n", cfg.accent_g);
        fprintf(f, "accent_b %f\n", cfg.accent_b);
        fprintf(f, "left_mode %d\n", cfg.left_mode == ActivationMode::TOGGLE ? 0 : (cfg.left_mode == ActivationMode::HOLD ? 1 : 2));
        fprintf(f, "right_mode %d\n", cfg.right_mode == ActivationMode::TOGGLE ? 0 : (cfg.right_mode == ActivationMode::HOLD ? 1 : 2));
        fprintf(f, "slot_auto_enabled %d\n", cfg.slot_auto_enabled ? 1 : 0);
        fprintf(f, "pause_in_menu %d\n", cfg.pause_in_menu ? 1 : 0);
        fprintf(f, "only_in_mc_window %d\n", cfg.only_in_mc_window ? 1 : 0);
        fprintf(f, "right_placeable_only %d\n", cfg.right_placeable_only ? 1 : 0);
        fprintf(f, "right_gate_no_bed %d\n", cfg.right_gate_no_bed ? 1 : 0);
        fprintf(f, "right_look_block %d\n", cfg.right_look_block ? 1 : 0);
        fprintf(f, "right_skip_interactive %d\n", cfg.right_skip_interactive ? 1 : 0);
        fprintf(f, "left_gate %d\n", cfg.left_gate);
        fprintf(f, "left_gate_fireball %d\n", cfg.left_gate_fireball ? 1 : 0);

        const JumpResetProfile& j = cfg.jump_reset;
        fprintf(f, "jump_reset.chance %g\n", j.chance);
        fprintf(f, "jump_reset.delay_ms_mean %g\n", j.delay_ms_mean);
        fprintf(f, "jump_reset.delay_ms_stddev %g\n", j.delay_ms_stddev);
        fprintf(f, "jump_reset.delay_ms_min %g\n", j.delay_ms_min);
        fprintf(f, "jump_reset.delay_ms_max %g\n", j.delay_ms_max);
        fprintf(f, "jump_reset.hold_ms_mean %g\n", j.hold_ms_mean);
        fprintf(f, "jump_reset.hold_ms_stddev %g\n", j.hold_ms_stddev);
        fprintf(f, "jump_reset.hold_ms_min %g\n", j.hold_ms_min);
        fprintf(f, "jump_reset.hold_ms_max %g\n", j.hold_ms_max);
        fprintf(f, "jump_reset.cooldown_ms %g\n", j.cooldown_ms);
        fprintf(f, "jump_reset.forward_only %d\n", j.forward_only ? 1 : 0);
        fprintf(f, "jump_reset.moving_only %d\n", j.moving_only ? 1 : 0);
        fprintf(f, "jump_reset.allow_in_menu %d\n", j.allow_in_menu ? 1 : 0);
        fprintf(f, "jump_reset.use_slot_filter %d\n", j.use_slot_filter ? 1 : 0);
        fprintf(f, "jump_reset.disable_in_water %d\n", j.disable_in_water ? 1 : 0);
        fprintf(f, "jump_reset.require_on_ground %d\n", j.require_on_ground ? 1 : 0);
        fprintf(f, "jump_reset.ground_grace_ms %g\n", j.ground_grace_ms);
        const SprintResetProfile& s = cfg.sprint_reset;
        fprintf(f, "sprint_reset.mode %d\n", static_cast<int>(s.mode));
        fprintf(f, "sprint_reset.chance %g\n", s.chance);
        fprintf(f, "sprint_reset.delay_ms_min %g\n", s.delay_ms_min);
        fprintf(f, "sprint_reset.delay_ms_max %g\n", s.delay_ms_max);
        fprintf(f, "sprint_reset.duration_ticks_mean %g\n", s.duration_ticks_mean);
        fprintf(f, "sprint_reset.duration_ticks_stddev %g\n", s.duration_ticks_stddev);
        fprintf(f, "sprint_reset.duration_ticks_min %g\n", s.duration_ticks_min);
        fprintf(f, "sprint_reset.duration_ticks_max %g\n", s.duration_ticks_max);
        fprintf(f, "sprint_reset.tap_jitter_ms %g\n", s.tap_jitter_ms);
        fprintf(f, "sprint_reset.cooldown_ms %g\n", s.cooldown_ms);
        fprintf(f, "sprint_reset.forward_only %d\n", s.forward_only ? 1 : 0);
        fprintf(f, "sprint_reset.use_slot_filter %d\n", s.use_slot_filter ? 1 : 0);
        for (int i = 0; i < 9; i++)
            fprintf(f, "left_slot_%d %d\nright_slot_%d %d\n",
                    i, cfg.left_slots[i] ? 1 : 0, i, cfg.right_slots[i] ? 1 : 0);

        fprintf(f, "audio_enabled %d\n", cfg.audio_enabled ? 1 : 0);

        int macro_count = 0;
        for (int m = 0; m < MAX_MACROS; m++)
            if (cfg.macros[m].step_count > 0 || cfg.macros[m].name[0]) macro_count = m + 1;
        fprintf(f, "macro_count %d\n", macro_count);
        for (int m = 0; m < macro_count; m++) {
            const auto& mac = cfg.macros[m];
            fprintf(f, "macro_%d.name %s\n", m, mac.name[0] ? mac.name : "Untitled");
            fprintf(f, "macro_%d.loop %d\n", m, mac.loop ? 1 : 0);
            fprintf(f, "macro_%d.key_bind %d\n", m, mac.key_bind);
            fprintf(f, "macro_%d.step_count %d\n", m, mac.step_count);
            for (int s = 0; s < mac.step_count; s++) {
                const auto& step = mac.steps[s];
                fprintf(f, "macro_%d.step_%d.action %d\n", m, s, static_cast<int>(step.action));
                fprintf(f, "macro_%d.step_%d.count %d\n", m, s, step.count);
                fprintf(f, "macro_%d.step_%d.delay_ms %g\n", m, s, step.delay_ms);
                fprintf(f, "macro_%d.step_%d.slot %d\n", m, s, step.slot);
            }
        }

        if (fclose(f) != 0) { ::remove(tmp.c_str()); return false; }
        if (::rename(tmp.c_str(), p.c_str()) != 0) { ::remove(tmp.c_str()); return false; }
        if (owner_uid() != static_cast<uid_t>(-1)) {
            (void)chown(p.c_str(), owner_uid(), owner_gid());
            (void)chown(dir.c_str(), owner_uid(), owner_gid());
        }
        return true;
    }

    static std::vector<std::string> list_profiles() {
        std::vector<std::string> result;
        std::string dir = path();
        DIR* d = opendir(dir.c_str());
        if (!d) return result;

        struct dirent* entry;
        while ((entry = readdir(d))) {
            if (entry->d_name[0] == '.') continue;
            // The live config and a stray subdirectory are not profiles: listing them let
            // "Delete" remove the running config itself.
            if (!strcmp(entry->d_name, "config")) continue;
            struct stat st;
            std::string p = dir + "/" + entry->d_name;
            if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            result.push_back(entry->d_name);
        }
        closedir(d);
        return result;
    }

    static bool remove_profile(const std::string& filename) {
        // The live settings file lives in the same directory, and deleting it from the profile
        // list would wipe the running configuration.
        if (filename == "config") return false;
        if (!valid_name(filename)) return false;
        std::string p = path() + "/" + filename;
        return ::remove(p.c_str()) == 0;
    }
};
