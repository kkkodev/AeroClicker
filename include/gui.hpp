#pragma once
#include "clicker.hpp"
#include "clicker_config.hpp"
#include "config_file.hpp"
#include "macro.hpp"
#include <atomic>
#include <chrono>
#include <vector>
#include <string>

class Combat;

struct GuiState {
    Config& config;
    Clicker& left;
    Clicker& right;
    MacroRunner macro_runner;
    // Null when the virtual keyboard could not be created; the Combat panel then explains
    // that the reset modules are unavailable instead of pretending the toggles work.
    Combat* combat = nullptr;

    // Written by the input thread (bound keys, slot activation) and by the GUI (L/R pills),
    // read by both, so the mode flags are atomic too.
    std::atomic<bool> left_armed{false};
    std::atomic<bool> right_armed{false};
    // Written by the input thread (the bridge mod's screen flag) and by the GUI (the L/R
    // pills), read by both, so it is atomic.
    std::atomic<bool> in_menu{false};
    // Written by the input thread, read by the UI thread: keep it atomic so the label can
    // never keep showing a stale value.
    std::atomic<int> active_slot{0};
    // True while the bridge mod's state file is fresh (see include/mc_link.hpp). active_slot,
    // in_menu and slot activation all come from the game itself; there is no guessing.
    std::atomic<bool> mc_linked{false};
    // Which optional fields the live bridge build reports. A link without one is a slot/menu
    // only mod build, so the gate that needs it cannot work and the UI says so.
    std::atomic<bool> mc_block_known{false};
    // The link is live AND the player is in a world. The bridge reports -1 for every world
    // field outside a world, so without this the warnings would blame the mod build for a
    // state it simply has nothing to report yet.
    std::atomic<bool> mc_in_world{false};
    std::atomic<bool> mc_sword_known{false};
    std::atomic<bool> mc_target_known{false};
    std::atomic<bool> mc_bed_known{false};
    std::atomic<bool> mc_look_known{false};
    // The live bridge build reports whether the crosshair block reacts to a use. False means
    // the right clicker's interactive-block gate cannot run, and its card says so.
    std::atomic<bool> mc_interactive_known{false};
    std::atomic<bool> mc_water_known{false};
    std::atomic<bool> mc_ground_known{false};
    // 1 = the Minecraft window has focus, 0 = another window does, and "known" is false when
    // the live bridge build has no focus field. The Global card explains both cases.
    std::atomic<bool> mc_focus_known{false};
    std::atomic<bool> mc_focused{false};
    std::atomic<int> mc_water{-1};
    std::atomic<int> mc_ground{-1};
    // Cumulative bridge event counters, shown in the debug readout so a combat reset that does
    // not fire can be traced to the bridge (no hurt events) or to the module's filters.
    std::atomic<long long> mc_hurt{0};
    std::atomic<long long> mc_hit{0};
    // Every damage tick the mod saw, attributed or not. hurt below seen means the bridge could
    // not name the attacker; seen flat means the hit never reached the bridge at all.
    std::atomic<long long> mc_seen{0};
    // Written by the UI thread, read by the input thread: while the pointer is over the app,
    // physical button presses belong to the interface, not to the clicker's MOUSE arming.
    std::atomic<bool> ui_hovered{false};

    bool show_advanced = false;
    bool show_debug = false;

    int selected_macro = 0;

    std::chrono::steady_clock::time_point session_start = std::chrono::steady_clock::now();
    // Wall-clock start of the process and of the last Clear Data. The steady-clock duration
    // above cannot tell "the session was cleared" from "the app was restarted", and those are
    // the only two ways the Session block can go back to zero. Showing both makes the answer
    // visible in the UI instead of a guess.
    std::chrono::system_clock::time_point app_started_at = std::chrono::system_clock::now();
    bool session_cleared = false;
    std::chrono::system_clock::time_point session_cleared_at{};
    double active_time_s = 0.0;
    double peak_cps_left = 0.0;
    double peak_cps_right = 0.0;

    GuiState(Config& c, Clicker& l, Clicker& r, const UInputDevice& dev)
    : config(c), left(l), right(r), macro_runner(dev) {}
};

void gui_run(GuiState& state);
