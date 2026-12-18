#include "audio.hpp"
#include "clicker.hpp"
#include "clicker_config.hpp"
#include "combat.hpp"
#include "config_file.hpp"
#include "gui.hpp"
#include "gui_widgets.hpp"
#include "mc_link.hpp"
#include "tracker.hpp"
#include "uinput_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <csignal>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <linux/input.h>

static std::atomic<bool> g_running{true};

static void on_signal(int) { g_running = false; }

// The on/off state the user sees on the L/R pills: in MOUSE mode the pill reflects the
// armed flag (the clicker itself is only enabled while the mouse button is held), otherwise
// it reflects the clicker's enabled flag.
static bool clicker_master_on(const Clicker& c, bool armed, ActivationMode mode) {
    return mode == ActivationMode::MOUSE ? armed : c.is_enabled();
}

static bool is_physical_device(int fd) {
    char phys[256] = "";
    if (ioctl(fd, EVIOCGPHYS(sizeof(phys)), phys) < 0 || phys[0] == '\0')
        return false;

    char name[256] = "";
    ioctl(fd, EVIOCGNAME(sizeof(name)), name);
    if (strcasestr(name, "AeroClicker")) return false;
    if (strcasestr(name, "Virtual")) return false;

    return true;
}

// Keybinds the binding widget can produce for mouse buttons.
static bool is_mouse_button(int code) {
    return code >= BTN_MOUSE && code <= BTN_TASK;
}

// The mouse device has to be read in two situations:
//  - a clicker injects through it (MOUSE activation consumes the physical button),
//  - a hotkey is bound to a mouse button. Without this, binding "Mouse M" as a toggle only
//    ever worked in Mouse activation mode, because that was the only case the device was
//    opened at all.
static bool mouse_read_wanted(const Config& c, bool combat_active) {
    if (combat_active) return true;
    if (c.left_mode == ActivationMode::MOUSE || c.right_mode == ActivationMode::MOUSE) return true;
    if (is_mouse_button(c.key_left) || is_mouse_button(c.key_right)) return true;
    if (is_mouse_button(c.key_jump_reset) || is_mouse_button(c.key_sprint_reset)) return true;
    for (int m = 0; m < MAX_MACROS; m++)
        if (c.macros[m].key_bind > 0 && is_mouse_button(c.macros[m].key_bind)) return true;
    return false;
}

// Only MOUSE activation needs the exclusive grab; a hotkey-only session reads the device
// passively so the events reach the system (and the app) exactly once.
static bool mouse_grab_wanted(const Config& c) {
    return c.left_mode == ActivationMode::MOUSE || c.right_mode == ActivationMode::MOUSE;
}

static int find_device(const char* label, bool want_mouse) {
    DIR* dir = opendir("/dev/input");
    if (!dir) return -1;

    int fallback_fd = -1;
    char fallback_name[256] = "";
    // "/dev/input/" plus a dirent name: 128 bytes was shorter than the compiler's worst case
    // for d_name (255), which is what produced the -Wformat-truncation warning.
    char fallback_path[512] = "";

    struct dirent* entry;
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;

        char path[512];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);

        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        unsigned long evbits = 0;
        ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits);

        if (evbits & (1 << EV_KEY)) {
            unsigned long keybits[KEY_MAX / (8 * sizeof(unsigned long)) + 1] = {};
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);

            auto has_key = [&](int code) {
                return keybits[code / (8 * sizeof(unsigned long))] &
                       (1UL << (code % (8 * sizeof(unsigned long))));
            };

            // A real keyboard has the full alphanumeric set plus modifiers.
            // Gaming mice (G305) register as kbd but lack the number row / F-row.
            bool is_keyboard = has_key(KEY_A) && has_key(KEY_Z) &&
                               has_key(KEY_1) && has_key(KEY_0) &&
                               has_key(KEY_F1) && has_key(KEY_F12) &&
                               has_key(KEY_SPACE) && has_key(KEY_ENTER) &&
                               has_key(KEY_LEFTSHIFT) && has_key(KEY_BACKSPACE) &&
                               !has_key(BTN_LEFT);
            bool is_mouse = has_key(BTN_LEFT) && has_key(BTN_RIGHT);

            if ((want_mouse && is_mouse) || (!want_mouse && is_keyboard)) {
                char name[256] = "Unknown";
                ioctl(fd, EVIOCGNAME(sizeof(name)), name);

                // Never pick our own virtual mouse back up (not even as the fallback): it
                // emits the clicks the clicker synthesises, which would re-trigger hotkeys.
                if (strcasestr(name, "AeroClicker") || strcasestr(name, "Virtual")) {
                    close(fd);
                    continue;
                }

                if (is_physical_device(fd)) {
                    printf("  %s: %s (%s)\n", label, name, path);
                    if (fallback_fd >= 0) close(fallback_fd);
                    closedir(dir);
                    return fd;
                }

                // Keep as fallback if no physical device found
                if (fallback_fd < 0) {
                    fallback_fd = fd;
                    snprintf(fallback_name, sizeof(fallback_name), "%s", name);
                    snprintf(fallback_path, sizeof(fallback_path), "%s", path);
                    continue;
                }
            }
        }
        close(fd);
    }
    closedir(dir);

    if (fallback_fd >= 0) {
        printf("  %s (virtual): %s (%s)\n", label, fallback_name, fallback_path);
        return fallback_fd;
    }
    return -1;
}

static bool any_key_down(int fd) {
    unsigned char keys[KEY_MAX / 8 + 1] = {};
    if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0) return false;
    for (unsigned char b : keys)
        if (b) return true;
    return false;
}

// Reads the device's current key state into `down` (indexed by key code). Returns false when
// the kernel could not answer, so a resync never mistakes a failed ioctl for "all keys up".
static bool read_key_state(int fd, bool* down) {
    unsigned char keys[KEY_MAX / 8 + 1] = {};
    if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0) return false;
    for (int i = 0; i <= UInputKeyboard::MAX_CODE; i++)
        down[i] = keys[i / 8] & (1 << (i % 8));
    return true;
}

// Seeds the virtual keyboard's idea of which physical keys are held. Called when the device is
// opened, after a replug and after a grab handover, so a key that was already down is known
// before W-Tap masks it.
static void sync_key_state(int fd, VirtualKeyboard& kb) {
    bool down[UInputKeyboard::MAX_CODE + 1] = {};
    if (read_key_state(fd, down)) kb.sync_physical(down);
}

static void input_thread(Config& config, Clicker& left_clicker, Clicker& right_clicker,
                          UInputDevice& device, Combat* combat, GuiState& gui_state) {
    // A device that was opened at startup can vanish: a keyboard swapped or replugged, a mouse
    // re-docked, the whole input stack restarting with the compositor. A dead fd never reports
    // POLLIN again, so without re-acquiring it the hotkeys or the mouse stayed dead until the
    // app was restarted. EVIOCGNAME fails with ENODEV once the device is gone, which is a cheap
    // way to notice.
    auto device_alive = [](int fd) {
        if (fd < 0) return false;
        char name[64];
        return ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0;
    };
    // Rescanning opens every node under /dev/input, so a missing device is looked for on a
    // timer instead of on every pass of the loop below (which runs every 50 ms).
    constexpr auto RESCAN_INTERVAL = std::chrono::seconds(2);
    using Clock = std::chrono::steady_clock;

    int kb_fd = -1;
    bool kb_seen = false;
    bool warned_no_kb = false;
    auto next_kb_scan = Clock::now();

    int mouse_fd = -1;
    bool mouse_grabbed = false;
    bool mouse_seen = false;
    auto next_mouse_scan = Clock::now();

    // The keyboard is grabbed only while Sprint Reset is in W-Tap mode; it is what lets the
    // module release a W you are still physically holding.
    bool kb_grabbed = false;
    bool last_jump_enabled = false;
    bool last_sprint_enabled = false;
    // The kernel is the ground truth for which keys are down. Reading it on a timer catches a
    // release lost without SYN_DROPPED (a grab handover, or a tap cancelled mid-flight), which
    // would otherwise leave the game holding W after you let go. The reassert pass is slower:
    // it only needs to cover a game that missed a release the app did send.
    auto next_kb_resync = Clock::now();
    auto next_kb_reassert = Clock::now();

    // Keeps the mouse device/grab in sync with the current modes and keybinds: at startup, when
    // they are changed in the UI, and after the device is replugged.
    auto sync_mouse_device = [&]() {
        const bool want_read = mouse_read_wanted(config, combat && combat->any_enabled());
        const bool want_grab = mouse_grab_wanted(config);

        static bool warned_no_mouse = false;
        if (want_read && mouse_fd < 0) {
            const auto now = Clock::now();
            if (now >= next_mouse_scan) {
                mouse_fd = find_device("Mouse", true);
                if (mouse_fd >= 0) {
                    if (mouse_seen) printf("  Mouse reconnected\n");
                    mouse_seen = true;
                } else {
                    next_mouse_scan = now + RESCAN_INTERVAL;
                    if (!warned_no_mouse) {
                        warned_no_mouse = true;
                        fprintf(stderr, "  Warning: no mouse device readable (need read access "
                                        "to /dev/input/*). Mouse-button hotkeys and Mouse "
                                        "activation will not work until one appears.\n");
                    }
                }
            }
        } else if (!want_read && mouse_fd >= 0) {
            if (mouse_grabbed) { ioctl(mouse_fd, EVIOCGRAB, 0); mouse_grabbed = false; }
            close(mouse_fd);
            mouse_fd = -1;
        }
        if (mouse_fd < 0) return;

        if (want_grab && !mouse_grabbed) {
            if (ioctl(mouse_fd, EVIOCGRAB, 1) == 0) {
                mouse_grabbed = true;
                printf("  Mouse grabbed for click injection\n");
            }
        } else if (!want_grab && mouse_grabbed) {
            ioctl(mouse_fd, EVIOCGRAB, 0);
            mouse_grabbed = false;
            printf("  Mouse grab released (hotkey only)\n");
        }
    };

    bool mouse_left_held = false;
    bool mouse_right_held = false;
    // True while the bridge mod's state file is fresh. Refreshed every loop iteration and read
    // by the key handling below, which must not guess what the game already reports. mc_menu/
    // mc_synced remember the last state the file reported, so a deliberate un-pause is not
    // undone on every poll.
    bool mc_live = false;
    bool mc_menu = false;
    bool mc_synced = false;
    // Combat event counters. They are seeded on the first live poll and reset when the link
    // drops, so an old hurt/hit from before the app started never fires a reset.
    bool mc_counters_seeded = false;
    long long last_hurt = 0;
    long long last_hit = 0;
    long long last_back = 0;
    // Last poll that reported the player on the ground. Jump Reset's grace is measured from
    // this sample rather than the post-knockback state, so a hit taken well after takeoff
    // still counts as mid-air.
    Clock::time_point last_ground_at{};
    bool ground_seen = false;
    // Slot activation bookkeeping: the mapping is applied when the slot changes, and not again
    // in between, so a deliberate press of a clicker's key is not undone on the next poll.
    int  auto_slot = -1;
    bool auto_engaged = false;
    // Which button's current physical press belongs to the clicker (MOUSE mode). Deciding
    // this once, on the press, and remembering it until the matching release is what keeps
    // a press and its release symmetric: if the cursor moves over the app (e.g. the click
    // landed on the titlebar and activated the window) the release used to be forwarded to
    // the app instead of stopping the clicker, which left it clicking with nothing held.
    bool mouse_left_owned = false;
    bool mouse_right_owned = false;
    // A gate can block the press and then open while the button is still down (look away from a
    // player, then move the crosshair onto one). The press was forwarded to the game, so the
    // clicker is started without taking ownership; this latch starts it once per press instead
    // of re-arming the MOUSE start delay on every poll.
    bool mouse_left_started = false;
    bool mouse_right_started = false;
    // True when this press was forwarded to the game only because a gate was blocking it, so
    // the clicker may start later without a new press if the gate opens.
    bool mouse_left_gate_blocked = false;
    bool mouse_right_gate_blocked = false;

    // The automatic pause is derived state, recomputed every iteration so that toggling the
    // option takes effect at once instead of at the next key press. It pauses rather than
    // switches a clicker off, which is what keeps the on/off state the user asked for visible
    // (and resumable) in the UI.
    auto apply_pauses = [&](Clicker& clicker) {
        clicker.set_pause(Clicker::PAUSE_INVENTORY, config.pause_in_menu && gui_state.in_menu.load());
    };

    // A single key press can toggle several modules: both clickers and both resets may share
    // one key, and every chime spawns a paplay process, so handling that press directly made
    // four overlapping tones. Requests are collected during one poll pass and played once at
    // the end of it; "on" wins when the press turned anything on.
    bool chime_pending = false;
    bool chime_on = false;
    auto request_chime = [&](bool on) {
        chime_pending = true;
        chime_on = chime_on || on;
    };

    // A clicker's bound key is its master control: it acts even while a game screen is open.
    // It flips the same on/off state the UI shows, whether or not an automatic pause is
    // currently holding the clicker back; the pause option itself is left alone, so an
    // inventory that is still open keeps clicking stopped. Shared by the keyboard and mouse
    // paths, since the same key can be bound on either device.
    auto handle_clicker_key = [&](bool left_side, int value) {
        Clicker& clicker = left_side ? left_clicker : right_clicker;
        std::atomic<bool>& armed = left_side ? gui_state.left_armed : gui_state.right_armed;
        const ActivationMode mode = left_side ? config.left_mode : config.right_mode;

        const bool was = clicker_master_on(clicker, armed, mode);

        if (mode == ActivationMode::TOGGLE) {
            if (value == 1) clicker.toggle();
        } else if (mode == ActivationMode::HOLD) {
            clicker.set_enabled(value != 0);
        } else {
            if (value == 1) {
                armed = !armed;
                const bool button_held = left_side ? mouse_left_held : mouse_right_held;
                if (!armed) clicker.set_enabled(false);
                else if (button_held) clicker.set_enabled_gated(true);
            }
        }

        const bool now = clicker_master_on(clicker, armed, mode);
        if (now != was) request_chime(now);
    };

    // Jump/Sprint reset toggles. Shared by the keyboard and mouse paths for the same reason as
    // the clicker keys: a mouse button can be bound as a reset toggle too. The two resets may
    // also share one key, exactly like the two clickers, so each side is tested separately: an
    // else-if chain would give the key to Jump Reset and leave Sprint Reset dead.
    auto handle_reset_key = [&](int code, int value) {
        if (!combat || value != 1) return;
        const bool jump_key = code == config.key_jump_reset;
        const bool sprint_key = code == config.key_sprint_reset;
        if (!jump_key && !sprint_key) return;
        if (jump_key) {
            config.jump_reset_enabled = !config.jump_reset_enabled;
            combat->jump.set_enabled(config.jump_reset_enabled);
            last_jump_enabled = config.jump_reset_enabled;   // the poll below need not repeat it
        }
        if (sprint_key) {
            config.sprint_reset_enabled = !config.sprint_reset_enabled;
            combat->sprint.set_enabled(config.sprint_reset_enabled);
            last_sprint_enabled = config.sprint_reset_enabled;
        }
        // Collected with any clicker chime from the same press: one sound, not four.
        request_chime(config.jump_reset_enabled || config.sprint_reset_enabled);
    };

    // Slot activation: the selected slot switches a clicker on when it is one of that clicker's
    // own slots, and off otherwise. Only the bridge mod knows the real slot, so this runs only
    // while it is live.
    auto set_slot_master = [&](bool left_side, bool on) {
        Clicker& clicker = left_side ? left_clicker : right_clicker;
        std::atomic<bool>& armed = left_side ? gui_state.left_armed : gui_state.right_armed;
        const ActivationMode mode = left_side ? config.left_mode : config.right_mode;
        if (mode == ActivationMode::MOUSE) {
            armed = on;
            if (!on) clicker.set_enabled(false);
            else if (left_side ? mouse_left_held : mouse_right_held) clicker.set_enabled_gated(true);
        } else if (mode == ActivationMode::TOGGLE) {
            clicker.set_enabled(on);
        } else if (!on) {
            // HOLD: the key owns the on state, but an unmapped slot still stops clicking.
            clicker.set_enabled(false);
        }
    };
    auto apply_slot_auto = [&](int slot) {
        set_slot_master(true,  slot >= 0 && config.left_slots[slot]);
        set_slot_master(false, slot >= 0 && config.right_slots[slot]);
    };

    // The bridge rewrites the state file only when something changes. Waking on that write
    // (instead of reading the file on every mouse event) keeps the reset reaction quick and
    // the idle cost near zero. The timeout below is a fallback for a missing watch or a mod
    // that stopped writing, and the app still checks the file every 250 ms either way.
    int state_watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    std::string state_base;
    if (state_watch >= 0) {
        const std::string state_path = McLink::path();
        const size_t slash = state_path.find_last_of('/');
        const std::string state_dir = slash == std::string::npos
                                    ? std::string(".") : state_path.substr(0, slash);
        state_base = slash == std::string::npos ? state_path : state_path.substr(slash + 1);
        if (inotify_add_watch(state_watch, state_dir.c_str(),
                              IN_MOVED_TO | IN_CREATE | IN_CLOSE_WRITE) < 0) {
            close(state_watch);
            state_watch = -1;
        }
    }
    McLink::State mc;
    bool read_mc = true;
    auto last_mc_read = Clock::now();
    const auto mc_fallback = std::chrono::milliseconds(state_watch >= 0 ? 250 : 0);

    struct pollfd fds[3] = {};
    struct input_event ev;

    while (g_running) {
        // A replugged device leaves the old fd reporting errors forever, so drop it here: the
        // keyboard acquisition below and sync_mouse_device() then open the new node.
        if (kb_fd >= 0 && !device_alive(kb_fd)) {
            fprintf(stderr, "  Keyboard disconnected, waiting for it to come back\n");
            if (kb_grabbed) {
                if (combat) combat->keyboard.set_forwarding(false);
                kb_grabbed = false;
            }
            close(kb_fd);
            kb_fd = -1;
            next_kb_scan = Clock::now() + RESCAN_INTERVAL;
        }
        if (mouse_fd >= 0 && !device_alive(mouse_fd)) {
            fprintf(stderr, "  Mouse disconnected, waiting for it to come back\n");
            // Nothing can release a button that vanished, so stop the clickers that were
            // driving it: otherwise they keep clicking with no physical button held.
            if (mouse_left_owned)  { left_clicker.set_enabled(false);  mouse_left_owned = false; }
            if (mouse_right_owned) { right_clicker.set_enabled(false); mouse_right_owned = false; }
            mouse_left_held = mouse_right_held = false;
            mouse_left_started = mouse_right_started = false;
            mouse_left_gate_blocked = mouse_right_gate_blocked = false;
            mouse_grabbed = false;          // the grab went with the device
            close(mouse_fd);
            mouse_fd = -1;
        }
        // (Re)acquire the keyboard when it is not open: at startup, and after a replug.
        if (kb_fd < 0) {
            const auto now = Clock::now();
            if (now >= next_kb_scan) {
                kb_fd = find_device("Keyboard", false);
                if (kb_fd >= 0) {
                    if (kb_seen) printf("  Keyboard reconnected\n");
                    kb_seen = true;
                    if (combat) sync_key_state(kb_fd, combat->keyboard);
                } else {
                    next_kb_scan = now + RESCAN_INTERVAL;
                    if (!warned_no_kb) {
                        warned_no_kb = true;
                        fprintf(stderr, "  Warning: No keyboard found (need read access to "
                                        "/dev/input/*). Keyboard hotkeys will not work "
                                        "until one appears.\n");
                    }
                }
            }
        }
        sync_mouse_device();
        // A release the kernel refused earlier is retried here instead of being lost: a dropped
        // key-up is what makes the game keep walking after the key is already up.
        if (combat) combat->keyboard.retry_owed();
        // Reconcile the forwarded keyboard with the kernel on a timer, not only on SYN_DROPPED:
        // a tap cancelled while W is masked can otherwise leave the virtual key out of step with
        // the physical one forever.
        if (combat && kb_fd >= 0) {
            const auto now = Clock::now();
            if (now >= next_kb_resync) {
                next_kb_resync = now + std::chrono::milliseconds(250);
                bool down[UInputKeyboard::MAX_CODE + 1] = {};
                if (read_key_state(kb_fd, down)) combat->keyboard.resync(down);
            }
            if (now >= next_kb_reassert) {
                next_kb_reassert = now + std::chrono::milliseconds(500);
                combat->keyboard.release_unheld();
            }
        }

        // Mirror the Settings toggles into the modules. The F9/F10 hotkeys write the config
        // too, so this is the single place the live state follows.
        if (combat) {
            if (config.jump_reset_enabled != last_jump_enabled) {
                last_jump_enabled = config.jump_reset_enabled;
                combat->jump.set_enabled(last_jump_enabled);
            }
            if (config.sprint_reset_enabled != last_sprint_enabled) {
                last_sprint_enabled = config.sprint_reset_enabled;
                combat->sprint.set_enabled(last_sprint_enabled);
            }

            // W-Tap has to hide a W that is physically held, so the keyboard is grabbed and
            // every key is forwarded through the virtual device. Only switch while nothing is
            // down: a key pressed on one side of the grab and released on the other would stay
            // stuck in the compositor.
            const bool want_kb_grab = combat->sprint.needs_keyboard_grab();
            if (kb_fd >= 0 && want_kb_grab != kb_grabbed && !any_key_down(kb_fd)) {
                if (want_kb_grab) {
                    if (ioctl(kb_fd, EVIOCGRAB, 1) == 0) {
                        if (any_key_down(kb_fd)) {
                            ioctl(kb_fd, EVIOCGRAB, 0);
                        } else {
                            kb_grabbed = true;
                            combat->keyboard.set_forwarding(true);
                            printf("  Keyboard grabbed for W-Tap\n");
                        }
                    }
                } else {
                    // Clear any release the kernel refused before handing the device back,
                    // then confirm once more that nothing is down: a key pressed between the
                    // outer check and here is still arriving through the grab.
                    combat->keyboard.retry_owed();
                    if (!any_key_down(kb_fd)) {
                        combat->keyboard.set_forwarding(false);
                        ioctl(kb_fd, EVIOCGRAB, 0);
                        kb_grabbed = false;
                        // The grab is gone, so bring the mirror back in line with the device
                        // before the next grab decides what is held.
                        sync_key_state(kb_fd, combat->keyboard);
                        printf("  Keyboard released\n");
                    }
                }
            }
        }

        // The bridge mod, when it runs, is ground truth: the slot survives the wheel and
        // pick-block, and "in menu" covers chat, chests and NPC dialogs. Read it on the
        // bridge's write or on the fallback timer, not on every mouse event.
        const auto mc_now = Clock::now();
        if (read_mc || mc_now - last_mc_read >= mc_fallback) {
            mc_live = McLink::poll(mc);
            last_mc_read = mc_now;
            read_mc = false;
        }
        gui_state.mc_linked = mc_live;
        // A valid hotbar slot means the mod found a player in a world. Outside one it writes -1
        // for every world field, which must not be read as "this build cannot report it".
        gui_state.mc_in_world = mc_live && mc.slot >= 0;
        gui_state.mc_block_known = mc_live && mc.block >= 0;
        gui_state.mc_sword_known = mc_live && mc.sword >= 0;
        gui_state.mc_target_known = mc_live && mc.target >= 0;
        gui_state.mc_bed_known = mc_live && mc.bed >= 0;
        gui_state.mc_look_known = mc_live && mc.look >= 0;
        gui_state.mc_interactive_known = mc_live && mc.interactive >= 0;
        gui_state.mc_water_known = mc_live && mc.water >= 0;
        gui_state.mc_ground_known = mc_live && mc.ground >= 0;
        gui_state.mc_water = mc_live ? mc.water : -1;
        gui_state.mc_ground = mc_live ? mc.ground : -1;
        gui_state.mc_focus_known = mc_live && mc.focus >= 0;
        gui_state.mc_focused = mc_live && mc.focus == 1;
        if (mc_live) {
            gui_state.mc_hurt = mc.hurt;
            gui_state.mc_hit = mc.hit;
            gui_state.mc_seen = mc.seen;
            if (mc.slot >= 0) gui_state.active_slot = mc.slot;
            // Edge-triggered: an explicit press (hotkey or pill) may un-pause while a screen is
            // open, and that choice must survive the next poll. Only a screen opening or
            // closing re-applies what the game says.
            const bool menu = mc.slot < 0 || mc.screen;
            if (!mc_synced || menu != mc_menu) {
                mc_menu = menu;
                mc_synced = true;
                gui_state.in_menu = menu;
            }
            if (config.slot_auto_enabled &&
                (!auto_engaged || mc.slot != auto_slot)) {
                apply_slot_auto(mc.slot);
                auto_slot = mc.slot;
                auto_engaged = true;
            }

            // Combat resets fire from the game's own events, one action per counter step. A
            // fresh link seeds the counters: the app must not replay a hit from before it
            // started. A -1 counter means the bridge could not read the game this poll (its
            // error line), so that poll re-seeds instead of turning the recovery into a step.
            const bool counters_known = mc.hurt >= 0 && mc.hit >= 0 && mc.back >= 0;
            const bool had_events = mc_counters_seeded && counters_known;
            long long hurt_steps = had_events ? mc.hurt - last_hurt : 0;
            long long hit_steps  = had_events ? mc.hit - last_hit : 0;
            long long back_steps = had_events ? mc.back - last_back : 0;
            if (hurt_steps < 0) hurt_steps = 0;   // bridge restarted: seed, do not fire
            if (hit_steps < 0) hit_steps = 0;
            if (back_steps < 0) back_steps = 0;
            last_hurt = mc.hurt;
            last_hit = mc.hit;
            last_back = mc.back;
            mc_counters_seeded = counters_known;
            // A back counter step always belongs to the same poll as a hurt step. If a poll
            // somehow carried several events and any was from behind, staying quiet for the
            // whole poll is the safe choice.
            const bool backstab = hurt_steps > 0 && back_steps > 0;
            if (combat && (hurt_steps > 0 || hit_steps > 0)) {
                const int slot = mc.slot;
                // A hit counts as mid-air only if the player was already off the ground
                // before the damage: the poll that reports the hurt runs after the knockback
                // has lifted them, so the posture is the one the bridge latched for that hit.
                // An older mod build that cannot report either value must not make Jump Reset
                // permanently inert, so unknown reads as "safe to try" and "not in water".
                const bool hit_in_water = mc.hwater >= 0 ? mc.hwater == 1 : mc.water == 1;
                const bool hit_on_ground = mc.hground >= 0 ? mc.hground != 0 : mc.ground != 0;
                // Sprint Reset's W-Tap wants the posture at the hit itself, not the one latched
                // for the last damage: it must stay quiet while you jump and hit in the air.
                // An older build that cannot report `ground` leaves it unknown, which reads as
                // "on the ground" so the filter stays inert instead of blocking every tap.
                const bool now_on_ground = mc.ground >= 0 ? mc.ground != 0 : hit_on_ground;
                // Deliberately read before the history update below: this is the last sample
                // from *before* the current poll, matching the posture the bridge latched.
                const double ms_since_ground = ground_seen
                    ? std::chrono::duration<double, std::milli>(
                          Clock::now() - last_ground_at).count()
                    : 1.0e9;
                const CombatContext ctx = {
                    menu,
                    config.slot_auto_enabled && (slot < 0 || !config.left_slots[slot]),
                    hit_in_water,
                    hit_on_ground,
                    now_on_ground,
                    ms_since_ground,
                    backstab,
                };
                // One event per step; a frame that somehow saw two keeps each reset on its own
                // cooldown rather than collapsing into a single action.
                if (hurt_steps > 0) combat->on_hurt(ctx);
                if (hit_steps > 0) combat->on_hit(ctx);
            }
            if (mc.ground == 1) {
                last_ground_at = Clock::now();
                ground_seen = true;
            }
        } else {
            mc_synced = false;   // no game: nothing drives the slot rules until it comes back
            mc_counters_seeded = false;
            ground_seen = false;
            // Do not leave a clicker running that the slot rules switched on: the game they were
            // following is gone.
            if (auto_engaged) {
                if (config.slot_auto_enabled) apply_slot_auto(-1);
                auto_engaged = false;
            }
        }
        apply_pauses(left_clicker);
        apply_pauses(right_clicker);
        // "Only click inside Minecraft": pause both clickers when another window has focus.
        // Only the bridge can see that, so an older mod build (focus == -1) leaves the option
        // inert rather than stopping the clickers for a state it cannot observe.
        const bool other_window = config.only_in_mc_window && mc_live && mc.focus >= 0 &&
                                  mc.focus != 1;
        left_clicker.set_pause(Clicker::PAUSE_OTHER_WINDOW, other_window);
        right_clicker.set_pause(Clicker::PAUSE_OTHER_WINDOW, other_window);
        // The right clicker's item gates read only what the bridge mod publishes. The last line
        // it wrote stays authoritative until it writes another one: a client that stalls for a
        // moment (a long GC pause, a frozen server tick) stops updating the file, and dropping
        // these gates then would start a right click into whatever is in hand -- a bow, a pearl,
        // food -- the instant the game resumes. A build that never reports a field leaves it at
        // -1, so a missing mod keeps the gate inert instead of blocking every right click.
        //
        // One lambda so the same check can be run again from a physical press, which uses the
        // item in hand right now instead of the sample from up to one bridge pass ago.
        auto apply_right_gates = [&](const McLink::State& s) {
            right_clicker.set_pause(Clicker::PAUSE_HELD_ITEM,
                                    config.right_placeable_only && s.block == 0);
            right_clicker.set_pause(Clicker::PAUSE_HELD_BED,
                                    config.right_placeable_only && config.right_gate_no_bed &&
                                    s.bed == 1);
            right_clicker.set_pause(Clicker::PAUSE_NO_BLOCK,
                                    config.right_look_block && s.look == 0);
            // Interactive blocks: a right click here opens a chest / crafting table, or toggles
            // a door / trapdoor, instead of placing the held block. Pausing keeps the clicker
            // from interacting; a physical press is still forwarded, so using one by hand works.
            right_clicker.set_pause(Clicker::PAUSE_INTERACTIVE,
                                    config.right_skip_interactive && s.interactive == 1);
        };
        apply_right_gates(mc);
        const int left_gate = config.left_gate;
        left_clicker.set_pause(Clicker::PAUSE_NO_SWORD,
                               mc_live && (left_gate & 1) && mc.sword == 0);
        // The bridge reports a bitmask: 1 = a mob/player, 2 = a fireball, 3 = both. An older jar
        // only ever reports 1, so fireballs simply stay inert there.
        const bool has_living = (mc.target & 1) != 0;
        const bool has_fireball = (mc.target & 2) != 0;
        const bool has_target = has_living || (config.left_gate_fireball && has_fireball);
        left_clicker.set_pause(Clicker::PAUSE_NO_TARGET,
                               mc_live && (left_gate & 2) && mc.target >= 0 && !has_target);

        // If a gate blocked the physical press, the press itself went to the game and the
        // clicker never started. Start it here when the gate opens while the button is still
        // held, so moving the crosshair onto a target begins clicking without a new
        // press. Ownership stays false: the release still belongs to the game.
        auto start_held_mouse = [&](Clicker& clicker, bool held, bool owned, bool& started,
                                    bool gate_blocked, ActivationMode mode, bool armed) {
            if (!held || owned || started || !gate_blocked) return;
            if (mode != ActivationMode::MOUSE || !armed) return;
            if (gui_state.ui_hovered.load()) return;
            if (clicker.pause_mask() & Clicker::PAUSE_NO_TAKEOVER) return;
            if (!clicker.is_enabled()) clicker.set_enabled_gated(true);
            started = true;
        };
        start_held_mouse(left_clicker, mouse_left_held, mouse_left_owned, mouse_left_started,
                         mouse_left_gate_blocked, config.left_mode, gui_state.left_armed);
        start_held_mouse(right_clicker, mouse_right_held, mouse_right_owned, mouse_right_started,
                         mouse_right_gate_blocked, config.right_mode, gui_state.right_armed);

        int nfds = 1;
        fds[0].fd = kb_fd;          // -1 is fine: poll() ignores negative descriptors
        fds[0].events = POLLIN;
        if (mouse_fd >= 0) {
            fds[1].fd = mouse_fd;
            fds[1].events = POLLIN;
            nfds = 2;
        }
        if (state_watch >= 0) {
            fds[nfds].fd = state_watch;
            fds[nfds].events = POLLIN;
            nfds++;
        }

        const int ret = poll(fds, nfds, state_watch >= 0 ? 250 : 50);
        if (ret < 0) continue;
        if (ret == 0) { read_mc = true; continue; }

        if (fds[0].revents & POLLIN) {
            while (read(kb_fd, &ev, sizeof(ev)) == sizeof(ev)) {
                // A dropped event cannot be recovered from the stream, but the device still
                // knows which keys are down. Reconcile against that instead of trusting a
                // half-delivered press/release pair: a missing release is a stuck key.
                if (ev.type == EV_SYN) {
                    if (ev.code == SYN_DROPPED && combat) {
                        bool down[UInputKeyboard::MAX_CODE + 1] = {};
                        if (read_key_state(kb_fd, down)) combat->keyboard.resync(down);
                    }
                    continue;
                }
                if (ev.type != EV_KEY) continue;

                // Keep the physical-key mirror current and, while W-Tap has the keyboard
                // grabbed, forward the key through the virtual device.
                if (combat) combat->keyboard.on_physical(ev.code, ev.value);

                // A key pressed into the bind widget is being assigned, not toggling whatever
                // key it used to be (or what an earlier field was already bound to).
                if (!key_capture_consumes(ev.code)) {
                    // The two clickers may share one key. Test each side separately: an else-if
                    // chain would give the key to the left clicker only and the right one would
                    // never toggle.
                    const bool left_key  = ev.code == static_cast<unsigned>(config.key_left);
                    const bool right_key = ev.code == static_cast<unsigned>(config.key_right);
                    const bool jump_key  = ev.code == static_cast<unsigned>(config.key_jump_reset);
                    const bool sprint_key = ev.code == static_cast<unsigned>(config.key_sprint_reset);
                    if (left_key)  handle_clicker_key(true, ev.value);
                    if (right_key) handle_clicker_key(false, ev.value);
                    // Combat reset toggles. They write the config so the Settings checkbox and the
                    // next config save agree with the live state.
                    handle_reset_key(ev.code, ev.value);
                    // A toggle press is a good moment to clear a movement key the game may still
                    // hold after missing its release (a common start-of-match hitch).
                    if ((left_key || right_key || jump_key || sprint_key) &&
                        ev.value == 1 && combat)
                        combat->keyboard.release_unheld();
                    // A key that belongs to a clicker or a combat reset is not also a macro key.
                    if (!left_key && !right_key && !jump_key && !sprint_key && ev.value == 1 &&
                        config.macros_enabled && !gui_state.in_menu) {
                        for (int m = 0; m < MAX_MACROS; m++) {
                            if (config.macros[m].key_bind > 0 &&
                                ev.code == static_cast<unsigned>(config.macros[m].key_bind) &&
                                config.macros[m].step_count > 0) {
                                gui_state.macro_runner.toggle(config.macros[m], &gui_state.active_slot);
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (mouse_fd >= 0 && (fds[1].revents & POLLIN)) {
            while (read(mouse_fd, &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type == EV_KEY) {
                    // Same as the keyboard path: both clickers may be bound to this one
                    // button, so each side is handled independently. A click on AeroClicker's
                    // own interface (or one being captured as a binding) belongs to the UI,
                    // never to a global toggle. Left, right and middle are game buttons
                    // (middle is pick block): even a stale config that still names one must
                    // not toggle modules while playing, so they never act as hotkeys.
                    const bool ui_click = gui_state.ui_hovered.load();
                    const bool game_button = ev.code == BTN_LEFT ||
                                             ev.code == BTN_RIGHT ||
                                             ev.code == BTN_MIDDLE;
                    const bool left_key  = !game_button &&
                                           ev.code == static_cast<unsigned>(config.key_left);
                    const bool right_key = !game_button &&
                                           ev.code == static_cast<unsigned>(config.key_right);
                    const bool jump_key  = !game_button &&
                                           ev.code == static_cast<unsigned>(config.key_jump_reset);
                    const bool sprint_key = !game_button &&
                                            ev.code == static_cast<unsigned>(config.key_sprint_reset);
                    const bool is_bound_toggle = left_key || right_key ||
                                                 jump_key || sprint_key;
                    if (!ui_click && !key_capture_consumes(ev.code)) {
                        if (left_key)  handle_clicker_key(true, ev.value);
                        if (right_key) handle_clicker_key(false, ev.value);
                        // Mouse buttons can toggle the resets too, whether or not the device is
                        // grabbed; the grab only decides forwarding below.
                        handle_reset_key(ev.code, ev.value);
                        // Same as the keyboard path: a toggle is a safe point to clear a movement
                        // key the game kept down after missing its release.
                        if (is_bound_toggle && ev.value == 1 && combat)
                            combat->keyboard.release_unheld();
                    }

                    // Hotkey-only session (device not grabbed): the compositor already
                    // delivers these events, so never forward or re-inject them — doing so
                    // would double every click.
                    if (!mouse_grabbed) continue;

                    if (!is_bound_toggle) {
                        // While the pointer is over AeroClicker the button belongs to the
                        // interface: keeping it as a MOUSE-mode trigger makes the whole UI
                        // unclickable, because the press is swallowed instead of forwarded.
                        const bool over_app = gui_state.ui_hovered.load();
                        // PAUSE_NO_TAKEOVER covers the menu pause (which a bound key can
                        // clear) and both item/target gates (which it cannot), so a press the
                        // clicker would not act on is forwarded instead of swallowed. over_app
                        // is checked locally because ownership is decided before the GUI
                        // refreshes those pauses for this frame.
                        if (ev.code == BTN_LEFT) {
                            if (ev.value == 1) {
                                mouse_left_held = true;
                                mouse_left_started = false;
                                mouse_left_gate_blocked = false;
                                const uint32_t pauses = left_clicker.pause_mask();
                                mouse_left_owned = !over_app &&
                                                   !(pauses & Clicker::PAUSE_NO_TAKEOVER) &&
                                                   config.left_mode == ActivationMode::MOUSE &&
                                                   gui_state.left_armed;
                                if (mouse_left_owned) left_clicker.set_enabled_gated(true);
                                else {
                                    device.click(BTN_LEFT, 1);
                                    // Only a gate may be waited out. A press forwarded because a
                                    // menu was open or the pointer was over the app must not
                                    // begin clicking by itself later.
                                    mouse_left_gate_blocked =
                                        !over_app &&
                                        config.left_mode == ActivationMode::MOUSE &&
                                        gui_state.left_armed &&
                                        !(pauses & (Clicker::PAUSE_INVENTORY |
                                                    Clicker::PAUSE_POINTER)) &&
                                        (pauses & (Clicker::PAUSE_NO_TARGET |
                                                   Clicker::PAUSE_NO_SWORD));
                                }
                            } else if (ev.value == 0) {
                                mouse_left_held = false;
                                mouse_left_started = false;
                                mouse_left_gate_blocked = false;
                                // A MOUSE-mode clicker can be switched on while this button is
                                // already down (slot change or hotkey). The press was forwarded,
                                // so the release is too, but the clicker must still stop: it has
                                // no other way to learn the button is gone.
                                if (config.left_mode == ActivationMode::MOUSE)
                                    left_clicker.set_enabled(false);
                                if (mouse_left_owned) {
                                    mouse_left_owned = false;
                                } else {
                                    device.click(BTN_LEFT, 0);
                                }
                            }
                        }
                        else if (ev.code == BTN_RIGHT) {
                            if (ev.value == 1) {
                                mouse_right_held = true;
                                mouse_right_started = false;
                                mouse_right_gate_blocked = false;
                                // Switching from a block to a bow and pressing inside the
                                // bridge's poll window used to decide ownership from the
                                // previous item, so the clicker took the press and fired a
                                // burst into the bow. Read the file once more first.
                                if (config.right_placeable_only || config.right_look_block ||
                                    config.right_skip_interactive) {
                                    McLink::State fresh;
                                    if (McLink::poll(fresh)) apply_right_gates(fresh);
                                }
                                const uint32_t pauses = right_clicker.pause_mask();
                                mouse_right_owned = !over_app &&
                                                    !(pauses & Clicker::PAUSE_NO_TAKEOVER) &&
                                                    config.right_mode == ActivationMode::MOUSE &&
                                                    gui_state.right_armed;
                                if (mouse_right_owned) right_clicker.set_enabled_gated(true);
                                else {
                                    device.click(BTN_RIGHT, 1);
                                    mouse_right_gate_blocked =
                                        !over_app &&
                                        config.right_mode == ActivationMode::MOUSE &&
                                        gui_state.right_armed &&
                                        !(pauses & (Clicker::PAUSE_INVENTORY |
                                                    Clicker::PAUSE_POINTER)) &&
                                        (pauses & (Clicker::PAUSE_HELD_ITEM |
                                                   Clicker::PAUSE_HELD_BED |
                                                   Clicker::PAUSE_NO_BLOCK));
                                }
                            } else if (ev.value == 0) {
                                mouse_right_held = false;
                                mouse_right_started = false;
                                mouse_right_gate_blocked = false;
                                if (config.right_mode == ActivationMode::MOUSE)
                                    right_clicker.set_enabled(false);
                                if (mouse_right_owned) {
                                    mouse_right_owned = false;
                                } else {
                                    device.click(BTN_RIGHT, 0);
                                }
                            }
                        }
                        else {
                            device.click(ev.code, ev.value);
                        }
                    } else {
                        // It is a bound toggle key. We must still inject it because the mouse is grabbed.
                        if (ev.code == BTN_LEFT) mouse_left_held = (ev.value != 0);
                        else if (ev.code == BTN_RIGHT) mouse_right_held = (ev.value != 0);
                        device.click(ev.code, ev.value);
                    }
                }
                else if (ev.type == EV_REL || ev.type == EV_SYN) {
                    if (mouse_grabbed) device.emit_raw(ev.type, ev.code, ev.value);
                }
            }
        }

        if (state_watch >= 0) {
            for (int i = 0; i < nfds; i++) {
                if (fds[i].fd != state_watch || !(fds[i].revents & POLLIN)) continue;
                char buf[4096];
                for (;;) {
                    const ssize_t got = read(state_watch, buf, sizeof(buf));
                    if (got <= 0) break;
                    ssize_t off = 0;
                    while (off + static_cast<ssize_t>(sizeof(struct inotify_event)) <= got) {
                        const auto* event =
                            reinterpret_cast<const struct inotify_event*>(buf + off);
                        if (event->len > 0 && state_base == event->name) read_mc = true;
                        off += static_cast<ssize_t>(sizeof(struct inotify_event)) + event->len;
                    }
                }
            }
        }

        if (chime_pending) {
            chime_pending = false;
            if (config.audio_enabled) {
                if (chime_on) Audio::beep_on();
                else Audio::beep_off();
            }
            chime_on = false;
        }
    }

    if (mouse_fd >= 0) {
        if (mouse_grabbed) ioctl(mouse_fd, EVIOCGRAB, 0);
        close(mouse_fd);
    }
    if (state_watch >= 0) close(state_watch);
    if (kb_grabbed) {
        if (combat) combat->keyboard.set_forwarding(false);
        ioctl(kb_fd, EVIOCGRAB, 0);
    }
    if (kb_fd >= 0) close(kb_fd);
}

int main(int argc, char* argv[]) {
    // Under sudo -E, GTK finds the user's broken icon theme via HOME and crashes.
    // Redirect HOME so GTK can't find ~/.local/share/icons/kora.
    if (getuid() == 0) {
        const char* real_home = getenv("HOME");
        // HOME is replaced below, so the config location has to be pinned to the real home
        // first: left alone, ~/.config follows HOME to /tmp, where saving quietly fails and
        // where another local user could plant the directory it writes into.
        struct stat st;
        if (real_home && stat(real_home, &st) == 0) {
            ConfigFile::use_dir(std::string(real_home) + "/.config/aeroclicker",
                                st.st_uid, st.st_gid);
        }

        setenv("HOME", "/tmp", 1);
        setenv("XDG_DATA_HOME", "/tmp", 1);
        setenv("XDG_CACHE_HOME", "/tmp", 1);
    }

    Config config;
    ConfigFile::load(config);

    bool headless = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--lcps") == 0 && i + 1 < argc)
            config.left.cps_mean = atof(argv[++i]);
        else if (strcmp(argv[i], "--rcps") == 0 && i + 1 < argc)
            config.right.cps_mean = atof(argv[++i]);
        else if (strcmp(argv[i], "--lkey") == 0 && i + 1 < argc)
            config.key_left = atoi(argv[++i]);
        else if (strcmp(argv[i], "--rkey") == 0 && i + 1 < argc)
            config.key_right = atoi(argv[++i]);
        else if (strcmp(argv[i], "--jkey") == 0 && i + 1 < argc)
            config.key_jump_reset = atoi(argv[++i]);
        else if (strcmp(argv[i], "--skey") == 0 && i + 1 < argc)
            config.key_sprint_reset = atoi(argv[++i]);
        else if (strcmp(argv[i], "--hold") == 0) {
            config.left_mode = ActivationMode::HOLD;
            config.right_mode = ActivationMode::HOLD;
        }
        else if (strcmp(argv[i], "--toggle") == 0) {
            config.left_mode = ActivationMode::TOGGLE;
            config.right_mode = ActivationMode::TOGGLE;
        }
        else if (strcmp(argv[i], "--mouse") == 0) {
            config.left_mode = ActivationMode::MOUSE;
            config.right_mode = ActivationMode::MOUSE;
        }
        else if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        }
        else if (strcmp(argv[i], "--save") == 0) {
            ConfigFile::sanitize(config);
            ConfigFile::save(config);
            printf("  Config saved to %s/config\n", ConfigFile::path().c_str());
            return 0;
        }
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("AeroClicker - Humanized auto-clicker for Linux/Wayland\n\n");
            printf("Usage: aeroclicker [options]\n\n");
            printf("Options:\n");
            printf("  --lcps <n>     Left CPS mean (default: %.1f)\n", config.left.cps_mean);
            printf("  --rcps <n>     Right CPS mean (default: %.1f)\n", config.right.cps_mean);
            printf("  --lkey <code>  Left toggle key (default: %d)\n", config.key_left);
            printf("  --rkey <code>  Right toggle key (default: %d)\n", config.key_right);
            printf("  --jkey <code>  Jump reset toggle key (default: %d)\n", config.key_jump_reset);
            printf("  --skey <code>  Sprint reset toggle key (default: %d)\n", config.key_sprint_reset);
            printf("  --toggle       Toggle mode\n");
            printf("  --hold         Hold mode\n");
            printf("  --mouse        Mouse mode (default; arm with key, hold mouse to click)\n");
            printf("  --headless     Run without GUI (CLI only)\n");
            printf("  --save         Save current config to ~/.config/aeroclicker/config\n\n");
            printf("Requires /dev/uinput and /dev/input/* access.\n");
            printf("Run: sudo usermod -aG input $USER  (then re-login)\n");
            return 0;
        }
    }

    // A hand-edited config and the command-line overrides go through the same clamps, so no
    // value can reach the timing math out of range.
    ConfigFile::sanitize(config);

    printf("\n  AeroClicker - Humanized Auto-Clicker\n");
    printf("  ────────────────────────────────────\n");

    // A missing /dev/uinput permission is the most common startup failure, and the raw
    // exception used to escape main() as an abort. Fail with the one command that fixes it
    // instead; running as root is not the answer and is not suggested.
    std::unique_ptr<UInputDevice> device_holder;
    try {
        device_holder = std::make_unique<UInputDevice>();
    } catch (const std::exception& e) {
        fprintf(stderr, "\n  Cannot start: %s\n"
                        "  Add your user to the input group, then log out and back in:\n"
                        "      sudo usermod -aG input $USER\n\n", e.what());
        return 1;
    }
    UInputDevice& device = *device_holder;
    printf("  Virtual mouse device created\n");

    // The combat resets need a second virtual device (a keyboard). A failure here must not take
    // the clickers down with it: the Settings panel says the resets are unavailable instead.
    std::unique_ptr<Combat> combat;
    try {
        combat = std::make_unique<Combat>(config);
        printf("  Virtual keyboard device created (combat resets)\n");
    } catch (const std::exception& e) {
        fprintf(stderr, "  Warning: combat resets unavailable: %s\n", e.what());
    }

    Clicker left_clicker(config.left, device);
    Clicker right_clicker(config.right, device);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    // The toggle chime pipes its samples into `paplay`; if that child is already gone the
    // write raises SIGPIPE, whose default action would kill the app. Ignore it so the write
    // just fails, which audio.hpp checks.
    signal(SIGPIPE, SIG_IGN);

    GuiState gui_state(config, left_clicker, right_clicker, device);
    gui_state.combat = combat.get();

    std::thread input_thr(input_thread, std::ref(config), std::ref(left_clicker),
                          std::ref(right_clicker), std::ref(device), combat.get(),
                          std::ref(gui_state));

    if (headless) {
        printf("  Running headless (Ctrl+C to quit)\n\n");
        while (g_running) {
            printf("\r  L: %-3s %5.1f cps (%u)  |  R: %-3s %5.1f cps (%u)  |  J: %-3s S: %-3s   ",
                   left_clicker.is_enabled() ? "ON" : "OFF",
                   left_clicker.tracker().avg_cps(), left_clicker.click_count(),
                   right_clicker.is_enabled() ? "ON" : "OFF",
                   right_clicker.tracker().avg_cps(), right_clicker.click_count(),
                   combat ? (config.jump_reset_enabled ? "ON" : "OFF") : "--",
                   combat ? (config.sprint_reset_enabled ? "ON" : "OFF") : "--");
            fflush(stdout);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    } else {
        gui_run(gui_state);
        g_running = false;
    }

    left_clicker.set_enabled(false);
    right_clicker.set_enabled(false);

    if (input_thr.joinable()) input_thr.join();

    // Join the clicker workers before the GUI state they read is destroyed.
    left_clicker.stop();
    right_clicker.stop();

    printf("\n  Stopped.\n");
    return 0;
}
