// Host input for nn::hid (runtime/ov_input.c): an SDL3 gamepad (no SDL window needed), the keyboard and the mouse,
// merged into Switch npad button bits and stick axes. Button order follows libnx HidNpadButton (ISC). The key and pad
// bindings are the tables in input_map.c (totk.ini overrides them). The keyboard and the mouse come from the window
// system's back end (input_wsys.h: input_win.c with Win32, input_sdl.c with SDL), which also owns the cursor capture.
// Keys and their map: docs/controls.md.
// The gamepad also rumbles (input_rumble) and, when it has a gyro and an accelerometer, feeds the six-axis sensor from a
// thread of its own (input_motion_start). Every SDL call on the gamepad is made under `lock`.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <SDL3/SDL.h>

#ifdef _WIN32
#include "renhdrum_recomp_bridge.h"
#endif


#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_script.h"
#include "input_wsys.h"
#include "nvn_api.h"
#include "ui/menu.h"
#include "vk.h"
#include "platform/platform.h"
#include "switch2.h"

enum { STICK_MAX = 32767, STICK_DIR = 16384, TRIGGER_ON = 16384, RESCAN_MS = 1000 };

static PlatMutex lock = PLAT_MUTEX_INIT;
static int state;                    // 0 not started, 1 running, -1 disabled or SDL failed
static SDL_Gamepad *pad;
static SDL_Gamepad *ds5_pad;   // the DualSense whose trigger got an adaptive effect (ds5_triggers)
static int ds5_force;          // the vibration amplitude sent to it, 0 off
static uint64_t next_scan;
static int pad_rumble;               // the open gamepad has rumble motors



static volatile int32_t pad_labels[4];  // ... and the labels of its south, east, west, north buttons (PAD_LABEL_*), any thread
static int pad_east_a;               // ... and labels its east face button A (Nintendo layout under TOTK_PAD_LAYOUT=auto)
static int pad_layout = -1;          // PAD_LAYOUT_* in effect for the open gamepad, -1 to pick again; live (cfg_version)
static unsigned pad_layout_seen;
static volatile int32_t pad_layout_shown = -1;   // pad_layout for the menu (any thread), -1 without a gamepad
// Steam Input: a game Steam starts gets SDL_GAMECONTROLLER_IGNORE_DEVICES, the vendor/product pairs of the controllers
// Steam reads itself, and sees Steam's virtual gamepad in their place, usually without motion sensors. steam_reveal
// keeps the list here and clears the hint: the buttons and sticks still come from the virtual pad (scan_pads prefers it,
// so Steam's remapping holds), and only the sensors come from the real controller (motion_source). From TotK Recomp's
// runtime/input.c, 2dbdcf9 (MIT; the patch of its issue #1282 by St5sz2Jk).
enum { STEAM_HIDDEN_MAX = 64 };
static uint16_t steam_hidden[STEAM_HIDDEN_MAX][2];   // vendor, product
static int steam_hidden_n;
static SDL_Gamepad *motion_extra;    // the hidden controller opened for its sensors only, NULL none
static uint64_t next_motion_scan;
static SDL_JoystickID sensor_pad;    // the gamepad whose sensors the motion thread set up, 0 none
static int sensor_ok;                // ... and it has both sensors, enabled
static int motion_thread;            // 0 not started, 1 running, -1 off (TOTK_MOTION=0, no SDL)

// SDL buttons of the gamepad inputs (input_map.h PAD_*), by position; PAD_ZL and PAD_ZR are the triggers (axes).
static const SDL_GamepadButton pad_sdl[PAD_COUNT] = {
    [PAD_SOUTH] = SDL_GAMEPAD_BUTTON_SOUTH, [PAD_EAST] = SDL_GAMEPAD_BUTTON_EAST, [PAD_WEST] = SDL_GAMEPAD_BUTTON_WEST,
    [PAD_NORTH] = SDL_GAMEPAD_BUTTON_NORTH, [PAD_LSTICK] = SDL_GAMEPAD_BUTTON_LEFT_STICK,
    [PAD_RSTICK] = SDL_GAMEPAD_BUTTON_RIGHT_STICK, [PAD_L] = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    [PAD_R] = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, [PAD_START] = SDL_GAMEPAD_BUTTON_START, [PAD_BACK] = SDL_GAMEPAD_BUTTON_BACK,
    [PAD_DPAD_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT, [PAD_DPAD_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP,
    [PAD_DPAD_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT, [PAD_DPAD_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    [PAD_LPADDLE1] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, [PAD_RPADDLE1] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
    [PAD_LPADDLE2] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, [PAD_RPADDLE2] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
};

// TOTK_INPUT_SCRIPT=<file>: lines "<frame> <button> [hold]" or "<frame> LSTICK|RSTICK <x> <y> [hold]", ORed into the real input.
// <frame> and its hold are 60 Hz ticks of game time since the first present (frame_step_ticks: presents at 60 fps), so
// the title menus get the presses at the same game time at any frame limit. A line "@<ms> ..." is timed instead: <ms>
// and its hold are milliseconds of the world clock (frame_step_world_us, game time since the loaded save's first
// frame), so it lands at the same game time at any frame rate and load length. A timed event shorter than a frame is
// applied once. In a script with timed lines (a recording) the untimed ones belong before the world clock: they stop
// when it starts, as the load ends at another tick in each run. A line "[<time>] wait world|file <name> [timeout_ms]"
// holds the lines after it until the condition holds (or the timeout runs out), then shifts their clocks so they read
// <time> there. Parser and scheduler: input_script.c.
static ScriptEv *script_ev;
static int script_n, script_state;   // 0 not loaded, 1 loaded
static int script_mixed;             // the script has timed lines: its untimed ones end where the world clock starts
static int script_done;              // the summary line is out: no event can land any more
static int wait_armed = -1;          // the wait line being waited for, -1 none
// "wait file": the name each file open is matched against (NULL while no such wait is armed), and whether one matched.
// input_file_opened runs on the game's file-open thread, wait_met and script_apply on the input thread: the pointer is
// published with release and read with acquire.
static const char *wait_file;
static volatile int32_t wait_file_hit;

void input_file_opened(const char *path) {
    const char *want = __atomic_load_n(&wait_file, __ATOMIC_ACQUIRE);
    if (want && path && strstr(path, want)) plat_xchg32(&wait_file_hit, 1);
}

// Whether wait line i's condition holds now. The first call for a line arms it: a file opened before does not count
// (the hit is cleared before the name is published, so only an open that sees the name can set it).
static int wait_met(const ScriptEv *e, int i, int64_t w) {
    if (wait_armed != i) {
        wait_armed = i;
        plat_xchg32(&wait_file_hit, 0);
        __atomic_store_n(&wait_file, e->wait == SCRIPT_WAIT_FILE ? e->arg : NULL, __ATOMIC_RELEASE);
    }
    return e->wait == SCRIPT_WAIT_WORLD ? w >= 0 : e->wait == SCRIPT_WAIT_FILE && wait_file_hit;
}

static void script_load(void) {
    script_state = 1;
    const char *path = cfg_get("TOTK_INPUT_SCRIPT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { rt_log("input: cannot open TOTK_INPUT_SCRIPT %s", path); return; }
    char line[256];
    int cap = 0, ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        ScriptEv e;
        char err[64];
        int r = script_parse_line(line, &e, err, sizeof err);
        if (r < 0) rt_log("input: script line %d: %s", ln, err);
        if (r <= 0) continue;
        if (script_n == cap) {
            cap = cap ? cap * 2 : 32;
            script_ev = realloc(script_ev, (size_t)cap * sizeof *script_ev);
            if (!script_ev) { script_n = 0; fclose(f); return; }
        }
        script_ev[script_n++] = e;
        script_mixed |= e.timed && !e.wait;
    }
    fclose(f);
    script_link(script_ev, script_n);
    rt_log("input: script %s, %d events", path, script_n);
}

// DKB_LIVE_INPUT=<file> (test harness): the first line of the file, read again every 6th call, lists the buttons held right now
// (names as in TOTK_INPUT_SCRIPT, whitespace or comma separated; "LSTICK:x:y" and "RSTICK:x:y" set a stick). The file can be
// rewritten while the game runs, so a person or a script can drive it step by step.
static void live_apply(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    static const char *path = (const char *)-1;
    static unsigned calls;
    static uint64_t bits;
    static int32_t ls[2], rs[2];
    if (path == (const char *)-1) path = getenv("DKB_LIVE_INPUT");
    if (!path) return;
    if (calls++ % 6 == 0) {
        bits = 0, ls[0] = ls[1] = rs[0] = rs[1] = 0;
        FILE *f = fopen(path, "r");
        if (f) {
            char line[256];
            if (fgets(line, sizeof line, f)) {
                for (char *s = line, *tok; (tok = strtok(s, " ,\r\n\t")); s = NULL) {
                    int x, y;
                    if (sscanf(tok, "LSTICK:%d:%d", &x, &y) == 2) { ls[0] = x, ls[1] = y; continue; }
                    if (sscanf(tok, "RSTICK:%d:%d", &x, &y) == 2) { rs[0] = x, rs[1] = y; continue; }
                    for (size_t i = 0; i < sizeof script_buttons / sizeof *script_buttons; i++)
                        if (!strcmp(tok, script_buttons[i].name)) bits |= 1ull << script_buttons[i].bit;
                }
            }
            fclose(f);
        }
    }
    *b |= bits;
    if (ls[0] || ls[1]) sl[0] = ls[0], sl[1] = ls[1];
    if (rs[0] || rs[1]) sr[0] = rs[0], sr[1] = rs[1];
}

static void script_apply(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    live_apply(b, sl, sr);
    if (!script_state) script_load();
    if (!script_n) return;
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), tick = frame_step_ticks();
    int64_t w = frame_step_world_us();
    for (int i = 0; i < script_n; i++) {
        ScriptEv *e = &script_ev[i];
        uint64_t t = tick;
        int64_t sw = w;
        if (!script_clock(script_ev, i, &t, &sw)) continue;
        if (e->wait) {
            int r = e->logged ? 0 : script_wait(script_ev, i, tick, w, wait_met(e, i, w));
            if (!r) continue;
            __atomic_store_n(&wait_file, NULL, __ATOMIC_RELEASE);
            // In ms on its clock; the difference is the shift the lines after it get (later in this run: positive).
            double unit = e->timed ? 1e-3 : 1000.0 / 60, at = e->at * unit, got = e->landed * unit;
            if (e->timed && !e->off_w && !e->landed)   // held before the world clock: nothing to shift by
                rt_log("input: script frame %llu: %s %s before the world clock (asked %.1f ms)", (unsigned long long)fr,
                       e->text, r == 1 ? "held" : "timed out", at);
            else
                rt_log("input: script frame %llu: %s %s at %.1f ms (asked %.1f): the lines after it move by %+.1f ms",
                       (unsigned long long)fr, e->text, r == 1 ? "held" : "timed out", got, at, got - at);
            continue;
        }
        int due = script_due(e, t, sw, script_mixed);
        if (!due) continue;
        // The landing log: the clock reading against the time asked, so two replays can be compared line by line.
        if (due == 2 && e->timed)
            rt_log("input: script frame %llu at %.1f ms (asked %.1f): %s", (unsigned long long)fr, sw / 1000.0,
                   e->at / 1000.0, e->text);
        else if (due == 2)
            rt_log("input: script frame %llu tick %llu (asked %llu): %s", (unsigned long long)fr, (unsigned long long)t,
                   (unsigned long long)e->at, e->text);
        if (e->stick) { int32_t *s = e->stick == 1 ? sl : sr; s[0] = e->x; s[1] = e->y; }
        else *b |= 1ull << e->bit;
    }
    if (script_done) return;
    ScriptSummary s = script_summary(script_ev, script_n, tick, w, script_mixed);
    if (s.pending) return;
    script_done = 1;
    rt_log("input: script done at frame %llu: %d of %d events landed, latest %llu ticks and %.1f ms after the time asked",
           (unsigned long long)fr, s.landed, s.total, (unsigned long long)s.max_late_ticks, s.max_late_ms);
    if (s.waits) rt_log("input: script waits: %d, %d of them timed out", s.waits, s.timeouts);
}

// Exit path (boot.c): the run ended before every event landed, so the done line never came. Logs once.
void input_script_report(void) {
    if (script_state != 1 || !script_n || script_done) return;
    script_done = 1;
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    ScriptSummary s = script_summary(script_ev, script_n, frame_step_ticks(), frame_step_world_us(), script_mixed);
    rt_log("input: script ended at frame %llu: %d of %d events landed, %d pending", (unsigned long long)fr, s.landed,
           s.total, s.pending);
    if (s.waits) rt_log("input: script waits: %d, %d of them timed out", s.waits, s.timeouts);
}

// TOTK_INPUT_RECORD=<file>: writes the merged input as TOTK_INPUT_SCRIPT lines, one per button press and per stick
// segment, so a played session replays as a script. A stick segment ends when an axis moves by more than REC_STICK_STEP.
// An event that begins on the world clock is written timed ("@<ms>", hold in ms), one before it in ticks
// (frame_step_ticks). When the world clock starts, held buttons and sticks are cut there and go on as timed events.
enum { REC_STICK_STEP = 2048 };
static FILE *rec;
static int rec_state;                // 0 not opened, 1 recording, -1 off
static uint64_t rec_down[16];        // tick + 1 at which each button went down, 0 while up
static int64_t rec_down_w[16];       // the world clock then, -1 before it started
static uint64_t rec_stick_from[2];   // tick + 1 at which the current non-zero stick segment began
static int64_t rec_stick_w[2];
static int32_t rec_stick[2][2];
static int64_t rec_last_w = -1;      // the world clock at the previous apply

// "<tick> <what> <hold>" or "@<ms> <what> <hold ms>": from tick from and world clock from_w to now.
static void rec_line(uint64_t from, int64_t from_w, uint64_t fr, int64_t w, const char *what) {
    if (from_w >= 0 && w >= from_w)
        fprintf(rec, "@%.1f %s %.1f\n", from_w / 1000.0, what, (w > from_w ? w - from_w : 1000) / 1000.0);
    else
        fprintf(rec, "%llu %s %llu\n", (unsigned long long)from, what, (unsigned long long)(fr > from ? fr - from : 1));
}

static void rec_close_stick(int s, uint64_t fr, int64_t w) {
    if (!rec_stick_from[s]) return;
    char what[48];
    snprintf(what, sizeof what, "%s %d %d", s ? "RSTICK" : "LSTICK", rec_stick[s][0], rec_stick[s][1]);
    rec_line(rec_stick_from[s] - 1, rec_stick_w[s], fr, w, what);
    rec_stick_from[s] = 0;
}

static void rec_flush_all(void) {
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks() + 1;
    int64_t w = frame_step_world_us();
    for (int i = 0; i < 16; i++)
        if (rec_down[i]) { rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name); rec_down[i] = 0; }
    rec_close_stick(0, fr, w);
    rec_close_stick(1, fr, w);
    fflush(rec);
}

static void rec_apply(uint64_t b, const int32_t sl[2], const int32_t sr[2]) {
    if (!rec_state) {
        const char *path = cfg_get("TOTK_INPUT_RECORD");   // no default: not recording when unset
        rec = path && *path ? fopen(path, "w") : NULL;
        rec_state = rec ? 1 : -1;
        if (path && *path && !rec) rt_log("input: cannot open TOTK_INPUT_RECORD %s", path);
        if (rec) { fprintf(rec, "# Recorded input (TOTK_INPUT_RECORD); frame = 60 Hz ticks of game time, @ms = world clock.\n"); atexit(rec_flush_all);
                   rt_log("input: recording to %s", path); }
    }
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks();
    int64_t w = frame_step_world_us();
    int wrote = 0;
    if (w >= 0 && rec_last_w < 0) {   // the world clock starts: what is held goes on as timed events from @0
        for (int i = 0; i < 16; i++)
            if (rec_down[i]) {
                rec_line(rec_down[i] - 1, -1, fr, -1, script_buttons[i].name);
                rec_down[i] = fr + 1, rec_down_w[i] = w;
                wrote = 1;
            }
        for (int s = 0; s < 2; s++)
            if (rec_stick_from[s]) {
                rec_close_stick(s, fr, -1);
                rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
                wrote = 1;
            }
    }
    rec_last_w = w;
    for (int i = 0; i < 16; i++) {
        int bit = script_buttons[i].bit, down = (b >> bit & 1) != 0;
        if (down && !rec_down[i]) rec_down[i] = fr + 1, rec_down_w[i] = w;
        else if (!down && rec_down[i]) {
            rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name);
            rec_down[i] = 0;
            wrote = 1;
        }
    }
    const int32_t *st[2] = {sl, sr};
    for (int s = 0; s < 2; s++) {
        int moved = abs(st[s][0] - rec_stick[s][0]) > REC_STICK_STEP || abs(st[s][1] - rec_stick[s][1]) > REC_STICK_STEP ||
                    ((st[s][0] || st[s][1]) != (rec_stick[s][0] || rec_stick[s][1]));
        if (!moved) continue;
        if (rec_stick_from[s]) { rec_close_stick(s, fr, w); wrote = 1; }
        rec_stick[s][0] = st[s][0]; rec_stick[s][1] = st[s][1];
        if (st[s][0] || st[s][1]) rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
    }
    if (wrote) fflush(rec);
}

static float mouse_sens = -1;              // TOTK_MOUSE_SENS, 0 = mouse camera off; live (cfg_version)
static unsigned mouse_sens_seen;
static uint64_t mouse_direct_frame = ~0ull;  // most recent manual camera update, under lock

static float mouse_sens_get(void) {
    unsigned ver = cfg_version();
    if (mouse_sens >= 0 && ver == mouse_sens_seen) return mouse_sens;
    mouse_sens_seen = ver;
    double v = cfg_double("TOTK_MOUSE_SENS");
    mouse_sens = (float)(v < 0 ? 0 : v > 10 ? 10 : v);
    return mouse_sens;
}

// Under lock. Input continues polling when the camera patch is off, so it can enable the
// callbacks again without a restart. The callbacks also check this before consuming motion.
static int mouse_direct_mode(void) {
    static int patch = -2, on = -1;
    static unsigned seen;
    // Patch-set indices are fixed for this executable, including a missing set (-1).
    if (patch == -2) patch = rt_patch_set("mousecamera");
    unsigned ver = cfg_version();
    if (on < 0 || seen != ver) {
        on = cfg_bool("TOTK_MOUSE_CAMERA");
        seen = ver;
        rt_patch_switch(patch, on);
        if (!on) mouse_direct_frame = ~0ull;
    }
    return on;
}

// The mouse camera as a right-stick sample, held for the whole presented frame. Under `lock`.
static void mouse_camera(int32_t out[2]) {
    static uint64_t frame = ~0ull, t0;
    static int32_t held[2];
    static int resume;
    uint64_t now = plat_now_ns();
    int32_t dx, dy;
    uint64_t current_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (mouse_direct_frame != ~0ull && current_frame - mouse_direct_frame <= 2 && ikb_captured()) {
        // The native orbit consumes raw motion itself. Do not also turn it into stick input.
        held[0] = held[1] = 0;
        frame = ~0ull;
        resume = 1;
        out[0] = out[1] = 0;
        return;
    }
    if (!ikb_captured()) {
        ikb_mouse_take(&dx, &dy);
        held[0] = held[1] = 0;
        frame = ~0ull;
        resume = 0;
    } else if (resume) {
        // Counts left by the direct camera can span several frames. Drop that first batch
        // and start a fresh interval instead of converting it with the 4 ms minimum dt.
        ikb_mouse_take(&dx, &dy);
        held[0] = held[1] = 0;
        frame = current_frame;
        t0 = now;
        resume = 0;
    } else {
        uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        double age = frame == ~0ull ? 0 : (double)(now - t0) / 1e9;
        if (fr != frame) {
            double dt = age < 0.004 ? 0.004 : age > 0.1 ? 0.1 : age;
            ikb_mouse_take(&dx, &dy);
            input_mouse_stick(dx, dy, dt, mouse_sens_get(), held);
            frame = fr;
            t0 = now;
        } else if (age > 0.1) {
            held[0] = held[1] = 0;   // frames stopped: do not hold a deflection
        }
    }
    out[0] = held[0];
    out[1] = held[1];
}

static float stick_dead = -1;              // TOTK_STICK_DEADZONE as a fraction of full deflection; live (cfg_version)
static unsigned stick_dead_seen;

static float stick_dead_get(void) {
    unsigned ver = cfg_version();
    if (stick_dead >= 0 && ver == stick_dead_seen) return stick_dead;
    stick_dead_seen = ver;
    double v = cfg_double("TOTK_STICK_DEADZONE");
    stick_dead = (float)(v < 0 ? 0 : v > 50 ? 50 : v) / 100.f;
    return stick_dead;
}

// One gamepad stick through the dead zone; SDL's Y grows downwards, the Switch's upwards.
static void stick(SDL_GamepadAxis ax, SDL_GamepadAxis ay, float dead, int32_t out[2]) {
    input_pad_stick(SDL_GetGamepadAxis(pad, ax), -(int32_t)SDL_GetGamepadAxis(pad, ay), dead, out);
}

static int pad_motion;                    // the open gamepad has a gyro and an accelerometer
static SDL_JoystickID pad_no_motion[16];  // gamepads opened and found without them (SDL never reuses an ID)
static unsigned n_pad_no_motion;

static int has_motion(SDL_Gamepad *g) {
    return SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL);
}

// Before SDL_Init: keep the controllers Steam hid (steam_hidden) and let SDL open them. The list is
// "0xVVVV/0xPPPP,..." (SDL's own format). With motion off (TOTK_MOTION=0 at start) Steam's list stays in force.
static void steam_reveal(void) {
    const char *e = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    if (!e || !*e || !cfg_bool("TOTK_MOTION")) return;
    for (const char *t = e; *t && steam_hidden_n < STEAM_HIDDEN_MAX;) {
        unsigned v, p;
        if (sscanf(t, " %x/%x", &v, &p) == 2) {
            steam_hidden[steam_hidden_n][0] = (uint16_t)v;
            steam_hidden[steam_hidden_n][1] = (uint16_t)p;
            steam_hidden_n++;
        }
        const char *c = strchr(t, ',');
        if (!c) break;
        t = c + 1;
    }
    if (!steam_hidden_n) return;
    // The environment outranks a hint of normal priority, so this one overrides it
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);
    rt_log("input: Steam Input hides %d controller type(s); buttons stay on Steam's virtual gamepad, motion is read "
           "from the controller itself", steam_hidden_n);
}

// The ids the device itself reports. SDL_GetGamepadVendorForID and ...ProductForID give a Steam virtual pad the ids of
// the controller behind it, which would make it look like a controller Steam hid; the GUID keeps the device's own.
static void raw_ids(SDL_JoystickID id, uint16_t *v, uint16_t *p) {
    SDL_GetJoystickGUIDInfo(SDL_GetGamepadGUIDForID(id), v, p, NULL, NULL);
}

static int steam_hidden_id(SDL_JoystickID id) {
    uint16_t v, p;
    raw_ids(id, &v, &p);
    for (int i = 0; i < steam_hidden_n; i++)
        if (steam_hidden[i][0] == v && steam_hidden[i][1] == p) return 1;
    return 0;
}

static int steam_virtual(SDL_Gamepad *g) {
    uint16_t v, p;
    raw_ids(SDL_GetGamepadID(g), &v, &p);
    return v == 0x28de && p == 0x11ff;
}

static int known_no_motion(SDL_JoystickID id) {
    for (unsigned i = 0; i < n_pad_no_motion && i < 16; i++)
        if (pad_no_motion[i] == id) return 1;
    return 0;
}

static void close_pad(const char *why) {
#ifdef _WIN32
    if (pad) {
        (void)rh_detach(pad);
        const char *name = SDL_GetGamepadName(pad);
        rt_log("renhdrum: controller %s detached", name ? name : "unknown");
    }
#endif
    SDL_CloseGamepad(pad); pad = NULL; sensor_pad = 0; sensor_ok = 0; pad_motion = 0;
    ds5_pad = NULL, ds5_force = 0;   // closed with it: no effect to clear at exit
    plat_xchg32(&pad_layout_shown, -1);
    for (int i = 0; i < 4; i++) plat_xchg32(&pad_labels[i], PAD_LABEL_NONE);
    rt_log("input: gamepad %s", why);
}

// Open a gamepad when none is open or the open one went away, preferring one with a gyro and an accelerometer; logs
// once per change. One controller can show up twice: a Flydigi Vader 5 Pro on its receiver is both SDL's Flydigi
// driver (with motion) and the kernel's xpad device "Generic X-Box pad" (without), in either order. While the open
// gamepad has no motion sensors, each rescan also opens the gamepads not tried yet and moves to one that has them.
// With no gamepad open, the ones already found without sensors are candidates again: otherwise an Xbox pad tried while
// a DualSense was open would never be taken once the DualSense goes away, and no gamepad would work.
// A controller Steam hid (steam_hidden) is taken only while no other gamepad is there, and given up for the first other
// one: Steam's virtual pad can come up after the game has started.
static void scan_pads(void) {
    if (pad && SDL_GamepadConnected(pad) && pad_motion) return;
    if (pad && !SDL_GamepadConnected(pad)) close_pad("disconnected");
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    SDL_JoystickID cur = pad ? SDL_GetGamepadID(pad) : 0;
    SDL_Gamepad *fallback = NULL, *found = NULL;
    int cur_hidden = pad && steam_hidden_id(cur), fallback_hidden = 0;
    for (int i = 0; ids && i < n && !found; i++) {
        int known = known_no_motion(ids[i]), hidden = steam_hidden_id(ids[i]);
        if (ids[i] == cur || (pad && (hidden || (known && !cur_hidden)))) continue;
        SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
        if (!g) continue;
        int motion = has_motion(g);
        if (motion && !hidden) { found = g; break; }
        if (!motion && !known) pad_no_motion[n_pad_no_motion++ % 16] = ids[i];
        if ((!pad || cur_hidden) && (!fallback || (fallback_hidden && !hidden))) {
            if (fallback) SDL_CloseGamepad(fallback);
            fallback = g, fallback_hidden = hidden;
        } else SDL_CloseGamepad(g);
    }
    SDL_free(ids);
    if (found && fallback) SDL_CloseGamepad(fallback), fallback = NULL;
    if (pad && cur_hidden && (found || fallback)) close_pad("replaced by one Steam Input does not hide");
    else if (found && pad) close_pad("replaced by one with motion sensors");
    if (found) pad = found;
    else if (fallback) pad = fallback;
    else return;   // nothing new: the open gamepad (if any) stays
#ifdef _WIN32
    if (pad) {
        rh_attach(pad);
        const char *name = SDL_GetGamepadName(pad);
        const char *mode = SDL_GetGamepadConnectionState(pad) == SDL_JOYSTICK_CONNECTION_WIRELESS
                               ? "Bluetooth" : "USB/wired";
        if (rh_is_active(pad))
            rt_log("renhdrum: controller %s (%s), selected RenHDrum backend", name ? name : "unknown", mode);
        else
            rt_log("renhdrum: controller %s (%s), standard SDL rumble fallback", name ? name : "unknown", mode);
    }
#endif
    pad_motion = has_motion(pad) && !steam_hidden_id(SDL_GetGamepadID(pad));   // 0 keeps the rescan going
    pad_rumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    pad_east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    for (int i = 0; i < 4; i++) {
        SDL_GamepadButtonLabel lb = SDL_GetGamepadButtonLabel(pad, pad_sdl[PAD_SOUTH + i]);
        plat_xchg32(&pad_labels[i], lb == SDL_GAMEPAD_BUTTON_LABEL_A          ? PAD_LABEL_A
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_B        ? PAD_LABEL_B
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_X        ? PAD_LABEL_X
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_Y        ? PAD_LABEL_Y
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CROSS    ? PAD_LABEL_CROSS
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE   ? PAD_LABEL_CIRCLE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_SQUARE   ? PAD_LABEL_SQUARE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE ? PAD_LABEL_TRIANGLE
                                                                                      : PAD_LABEL_NONE);
    }
    pad_layout = -1;
    int motion = has_motion(pad);
    rt_log("input: gamepad \"%s\"%s (%s, %s, east button %s)", SDL_GetGamepadName(pad),
           steam_virtual(pad) ? " Steam Input" : "", pad_rumble ? "rumble" : "no rumble",
           motion ? "gyro and accelerometer" : "no motion sensors", pad_east_a ? "labelled A" : "not labelled A");
}

// Under lock: the layout of the open gamepad, picked again when a setting or the gamepad changed; logs each change.
static int pad_layout_get(void) {
    unsigned ver = cfg_version();
    if (pad_layout >= 0 && ver == pad_layout_seen) return pad_layout;
    pad_layout_seen = ver;
    int was = pad_layout;
    const char *set = cfg_value("TOTK_PAD_LAYOUT");
    pad_layout = input_pad_layout_pick(set, pad_east_a);
    if (pad_layout != was)
        rt_log("input: gamepad layout %s (pad_layout = %s)", pad_layout == PAD_LAYOUT_XBOX ? "xbox" : "nintendo", set);
    plat_xchg32(&pad_layout_shown, pad_layout);
    return pad_layout;
}

// The TOTK_BIND_* values last applied, one per line; the tables are built again when one changes (the menu's remapping rows write
// them while the game runs). Under lock.
static unsigned binds_seen = ~0u;
static char binds_applied[4096];

static void binds_refresh(void) {
    unsigned v = cfg_version();
    if (v == binds_seen) return;
    binds_seen = v;
    char now[sizeof binds_applied];
    size_t len = 0;
    for (int a = 0; a < ACTION_COUNT; a++) {
        char var[32];
        snprintf(var, sizeof var, "TOTK_BIND_%s", input_action_name(a));
        const char *s = cfg_get(var);
        len += (size_t)snprintf(now + len, len < sizeof now ? sizeof now - len : 0, "%s\n", s ? s : "");
    }
    if (!strcmp(now, binds_applied)) return;
    memcpy(binds_applied, now, sizeof now);
    input_map_configure();
}

// TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry> (test runs): an SDL virtual gamepad whose sticks rest at these raw SDL axis values
// (-32768..32767, down is +y), attached before the first scan so it is the gamepad the game reads: drift and full
// deflection go through the same mapping and dead zone as a real pad.
static void test_pad_attach(void) {
    static SDL_Joystick *joy;   // kept open: a virtual joystick's axes are set through an open handle
    const char *e = cfg_get("TOTK_TEST_PAD");
    int v[4];
    if (!e || !*e) return;
    if (sscanf(e, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3]) != 4) {
        rt_log("input: TOTK_TEST_PAD=%s is not <lx>,<ly>,<rx>,<ry>; no test gamepad", e);
        return;
    }
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = "TotK test gamepad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    joy = id ? SDL_OpenJoystick(id) : NULL;
    if (!joy) {
        rt_log("input: test gamepad not attached (%s)", SDL_GetError());
        return;
    }
    static const SDL_GamepadAxis axes[4] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
                                            SDL_GAMEPAD_AXIS_RIGHTY};
    for (int i = 0; i < 4; i++)
        SDL_SetJoystickVirtualAxis(joy, axes[i], (Sint16)(v[i] < -32768 ? -32768 : v[i] > 32767 ? 32767 : v[i]));
    rt_log("input: test gamepad attached, sticks at %d,%d %d,%d", v[0], v[1], v[2], v[3]);
}

static void start(void) {
    binds_refresh();
    const char *e = cfg_get("TOTK_INPUT");
    if (e && !strcmp(e, "none")) { state = -1; rt_log("input: disabled (TOTK_INPUT=none)"); return; }
    steam_reveal();
    if (!SDL_Init(SDL_INIT_GAMEPAD)) { state = -1; rt_log("input: SDL gamepad init failed (%s), keyboard only", SDL_GetError()); }
    else state = 1;
#ifdef _WIN32
    if (state == 1) {
        rh_set_switch_gen(2);
        (void)rh_load();
    }
#endif
    if (state == 1) test_pad_attach();
    if (state == 1) switch2_start();   // Switch 2 controllers over Bluetooth, as virtual gamepads (TOTK_SWITCH2)
    if (state == 1) {
        scan_pads();
        if (!pad) rt_log("input: no gamepad (keyboard only until one is connected)");
    }
    if (state == -1) state = 2;   // keyboard only
}

static void stick_bits(uint64_t *b, int32_t x, int32_t y, int first) {
    if (x < -STICK_DIR) *b |= 1ull << (first + 0);
    if (y > STICK_DIR) *b |= 1ull << (first + 1);
    if (x > STICK_DIR) *b |= 1ull << (first + 2);
    if (y < -STICK_DIR) *b |= 1ull << (first + 3);
}

static void pick(int32_t *x, int32_t *y, int32_t kx, int32_t ky) {
    int64_t a = (int64_t)*x * *x + (int64_t)*y * *y, b = (int64_t)kx * kx + (int64_t)ky * ky;
    if (b > a) { *x = kx; *y = ky; }
}

// Under lock, state 1: the open gamepad's inputs by position (pd[PAD_*] != 0 held); 0 without a connected gamepad.
static int pad_physical(uint8_t pd[PAD_COUNT]) {
    if ((!pad || !SDL_GamepadConnected(pad) || !pad_motion) && plat_now_ns() / 1000000u >= next_scan) {
        next_scan = plat_now_ns() / 1000000u + RESCAN_MS;
        scan_pads();
    }
    SDL_UpdateGamepads();
    if (!pad || !SDL_GamepadConnected(pad)) return 0;
    for (int p = PAD_SOUTH; p < PAD_ZL; p++) pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);
    pd[PAD_ZL] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > TRIGGER_ON;
    pd[PAD_ZR] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER_ON;
    for (int p = PAD_ZR + 1; p < PAD_COUNT; p++) pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);   // false without paddles
    return 1;
}

// DualSense adaptive triggers (TOTK_ADAPTIVE_TRIGGERS: off, light, strong; SPR issue #16): R2, where ZR (shoot) sits
// by default, buzzes under the finger while it is pulled past the shooting point, and harder while the game rumbles
// (a shot's kick, a hit), so the trigger is felt as the weapon fires; released, it is free. The effect is the
// DualSense output report's right trigger block (SDL's DS5EffectsState_t, sent with SDL_SendGamepadEffect): enable
// bits 1 at offset 0 with 0x04 "right trigger effect", the 11 effect bytes at offset 10. Mode 0x06 vibrates the
// trigger (frequency, amplitude, start position), mode 0x05 switches the effect off (both as SDL's testcontroller
// CyclePS5TriggerEffect sends them). The controller keeps an effect until another one replaces it, so the effect is
// cleared when R2 is released, when the setting goes off and at exit.
#define DS5_EFFECT_SIZE 47
#define DS5_RIGHT_TRIGGER_BIT 0x04
#define DS5_RIGHT_TRIGGER_AT 10
#define DS5_BUZZ_HZ 30            // the trigger's vibration frequency while firing
#define DS5_RESEND_NS 40000000ull // an amplitude change is sent at most this often (on and off go at once)

static uint16_t rumble_lo, rumble_hi;   // under lock: the last game rumble sent to the pad (input_rumble)
static uint64_t rumble_until;           // under lock: when it ends
static SDL_Gamepad *ds5_bridge_pad;

// amp 0: the effect off; otherwise the trigger vibrates at that amplitude.
static int ds5_send(SDL_Gamepad *g, int amp) {
    uint8_t e[DS5_EFFECT_SIZE] = {0};
    e[0] = DS5_RIGHT_TRIGGER_BIT;
    e[DS5_RIGHT_TRIGGER_AT] = amp ? 0x06 : 0x05;
    if (amp) e[DS5_RIGHT_TRIGGER_AT + 1] = DS5_BUZZ_HZ, e[DS5_RIGHT_TRIGGER_AT + 2] = (uint8_t)amp;   // start at 0 (+3)
#ifdef _WIN32
    if (rh_adaptive_triggers_active(g)) {
        ds5_bridge_pad = g;
        return rh_host_trigger_effect(g, e + DS5_RIGHT_TRIGGER_AT);
    }
#endif
    return SDL_SendGamepadEffect(g, e, sizeof e);
}

#ifdef _WIN32
static void ds5_release_bridge(SDL_Gamepad *g) {
    if (g && ds5_bridge_pad == g) {
        (void)rh_host_trigger_effect(g, NULL);
        ds5_bridge_pad = NULL;
        ds5_pad = NULL;
        ds5_force = 0;
        rt_log("renhdrum: trigger ownership released to RenHDrum backend");
    }
}
#endif

static void ds5_exit(void) {
    if (ds5_pad && ds5_force) ds5_send(ds5_pad, 0);
}

// Under lock, at each pad read: the trigger effect for the open gamepad's R2 pull and the game's rumble.
static void ds5_triggers(void) {
    static unsigned seen = ~0u;
    static int level;   // 0 off, 1 light, 2 strong
    static float strength;
    static uint64_t sent_at;
    static int logged_level = -1;
    if (cfg_version() != seen) {
        seen = cfg_version();
        const char *v = cfg_value("TOTK_ADAPTIVE_TRIGGERS");
        level = !strcmp(v, "strong") ? 2 : !strcmp(v, "light") ? 1 : 0;
        // The buzz follows the vibration strength: full at the default and above, none at 0 (SPR issue #62)
        double s = cfg_double("TOTK_RUMBLE_STRENGTH") / 130;
        strength = (float)(s < 0 ? 0 : s > 1 ? 1 : s);
    }
    if (logged_level != level) {
        logged_level = level;
        rt_log("renhdrum: SPR R2 adaptive trigger mode %s", level == 2 ? "Strong" : level == 1 ? "Light" : "Off");
    }
    if (ds5_pad && ds5_pad != pad) ds5_pad = NULL, ds5_force = 0;   // that gamepad went away (scan_pads closed it)
    if (!pad || SDL_GetGamepadType(pad) != SDL_GAMEPAD_TYPE_PS5) return;
#ifdef _WIN32
    if (!rh_adaptive_triggers_active(pad)) ds5_release_bridge(pad);
#endif
    int amp = 0;
    if (level && strength > 0 && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER_ON) {
        uint64_t now = plat_now_ns();
        float kick = now < rumble_until ? (rumble_lo > rumble_hi ? rumble_lo : rumble_hi) / 65535.0f : 0;
        float base = (level == 2 ? 70 : 35) * strength, top = level == 2 ? 255 : 150;
        amp = (int)(base + (top - base) * kick + 0.5f);
        amp = (amp + 8) & ~15;   // steps of 16: a slowly changing rumble does not resend every read
        if (amp < 16) amp = 16;
        if (amp > 255) amp = 255;
        if (ds5_pad == pad && ds5_force && amp != ds5_force && now - sent_at < DS5_RESEND_NS) return;
        sent_at = now;
    }
    if (pad == ds5_pad && amp == ds5_force) return;
    if (!amp && pad != ds5_pad) return;   // nothing sent to this pad yet: nothing to clear
    int was_active = pad == ds5_pad && ds5_force != 0;
    if (!ds5_send(pad, amp)) {
        static int warned;
        if (!warned) warned = 1, rt_log("input: DualSense trigger effect not sent (%s)", SDL_GetError());
        return;
    }
    static int exit_hook;
    if (!exit_hook) {
        exit_hook = 1, atexit(ds5_exit);
        rt_log("renhdrum: SPR R2 adaptive trigger active (%s)", level == 2 ? "Strong" : "Light");
    }
    ds5_pad = pad, ds5_force = amp;
    if (was_active && !amp) rt_log("renhdrum: SPR R2 adaptive trigger released");
}

// Under lock, state 1: the open gamepad's buttons (Switch bits after TOTK_PAD_LAYOUT and the TOTK_BIND_* lines) and
// sticks; 0 without a connected gamepad.
static int pad_read(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    uint8_t pd[PAD_COUNT] = {0};
    if (!pad_physical(pd)) return 0;
    ds5_triggers();
    *b |= input_map_pad_buttons(pd, pad_layout_get());
    float dead = stick_dead_get();
    stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, dead, sl);
    stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, dead, sr);
    return 1;
}

// Text entry and the settings menu block the game until their closing press is released.
// The flags are 0 when closed, 1 when open and 2 when waiting for release.
static volatile int32_t g_block, g_menu;

static void poll_merged(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    static int guide_held;
    int guide_toggle = 0;
    plat_mutex_lock(&lock);
    int raiders = input_raiders_available();
    mouse_direct_mode();
    if (!state) start();
    if (state > 0) {
        binds_refresh();
        if (state == 1) {
            pad_read(&b, sl, sr);
            // The guide button (Xbox, PS) opens or closes the menu on its press edge and is no game input (TotK Recomp #826).
            int g = pad && SDL_GamepadConnected(pad) && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_GUIDE);
            guide_toggle = g && !guide_held;
            guide_held = g;
        }
        if (ikb_foreground()) {
            uint8_t down[KEY_COUNT] = {0};
            // Raiders gets clicks from the game window even when no player camera owns the cursor.
            // Other games still gate buttons on capture and ignore clicks already held at acquisition.
            static uint32_t last_capture;
            static uint8_t mouse_ignore[KEY_COUNT];
            int cap = ikb_captured();
            uint32_t generation = ikb_capture_generation();
            for (int k = 1; k < KEY_COUNT; k++) {
                int mouse = k >= KEY_MOUSE_L && k <= KEY_MOUSE_X2;
                if (raiders && mouse) {
                    down[k] = g_block != 1 && g_menu != 1 && ikb_client_mouse_down(k);
                    continue;
                }
                down[k] = ikb_down(k);
                if (!mouse) continue;
                if (cap && generation != last_capture) mouse_ignore[k] = down[k];
                if (!down[k]) mouse_ignore[k] = 0;
                if (!cap || mouse_ignore[k]) down[k] = 0;
            }
            if (cap) last_capture = generation;
            b |= input_map_buttons(down);
            int32_t k[2];
            input_map_stick(down, 0, k);
            pick(&sl[0], &sl[1], k[0], k[1]);
            input_map_stick(down, 1, k);
            pick(&sr[0], &sr[1], k[0], k[1]);
            if (!raiders) {
                mouse_camera(k);
                pick(&sr[0], &sr[1], k[0], k[1]);
            }
        }
    }
    script_apply(&b, sl, sr);
    rec_apply(b, sl, sr);
    // Minus and Plus held together (gamepad or keys) open or close the menu and never reach the game
    static int combo_held;
    int32_t st[4] = {sl[0], sl[1], sr[0], sr[1]};
    int toggle = input_menu_gate(&combo_held, menu_is_open(), &b, st);
    static int overlay_held;   // L3+R3 step the performance overlay (F10)
    int overlay = input_overlay_gate(&overlay_held, &b);
    sl[0] = st[0], sl[1] = st[1], sr[0] = st[2], sr[1] = st[3];
    plat_mutex_unlock(&lock);
    if (toggle || guide_toggle) menu_toggle();
    if (overlay) menu_perf_cycle();
    stick_bits(&b, sl[0], sl[1], B_SL_LEFT);
    stick_bits(&b, sr[0], sr[1], B_SR_LEFT);
    *buttons = b; *lx = sl[0]; *ly = sl[1]; *rx = sr[0]; *ry = sr[1];
}

int input_blocks_mouse(void) {
    return g_block || g_menu;
}

int input_mouse_direct(float degrees[2]) {
    plat_mutex_lock(&lock);
    if (!mouse_direct_mode()) {
        degrees[0] = degrees[1] = 0;
        plat_mutex_unlock(&lock);
        return 0;   // leave raw motion for the original mouse-to-stick path
    }
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    // A slow frame must retain mouse distance. Only leaving the manual camera drops pending motion.
    int continuous = mouse_direct_frame != ~0ull && frame - mouse_direct_frame <= 2;
    int32_t dx, dy;
    ikb_mouse_take(&dx, &dy);
    mouse_direct_frame = frame;
    const char *in = cfg_get("TOTK_INPUT");
    int enabled = ikb_captured() && ikb_foreground() && !g_block && !g_menu &&
                  !(in && !strcmp(in, "none"));
    // Degrees per raw count at sensitivity 1; the setting scales mouse distance linearly.
    float scale = mouse_sens_get() * 0.064f;
    // Discard motion accumulated while a scripted camera or a menu owned the view.
    degrees[0] = enabled && continuous ? dx * scale : 0;
    degrees[1] = enabled && continuous ? dy * scale : 0;
    plat_mutex_unlock(&lock);
    return enabled && scale > 0;
}

int input_mouse_direct_recent(void) {
    plat_mutex_lock(&lock);
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    int recent = mouse_direct_frame != ~0ull && frame - mouse_direct_frame <= 2;
    plat_mutex_unlock(&lock);
    return recent;
}

int input_cursor_allowed(void) {
    if (input_raiders_available())
        return g_block != 1 && g_menu != 1 && input_raiders_owns_cursor();
    const char *in = cfg_get("TOTK_INPUT");
    return g_block != 1 && g_menu != 1 && mouse_sens_get() > 0 && !(in && !strcmp(in, "none"));
}

void input_block(int on) {
    plat_xchg32(&g_block, on ? 1 : 2);
    ikb_cursor_update();
}

// The in-game menu (ui/menu.cpp) blocks the game's input the same way: g_menu 0 closed, 1 open, 2 closed, waiting for
// the release. The cursor is released while it is open, for the menu's mouse.
void input_menu(int open) {
    plat_xchg32(&g_menu, open ? 1 : 2);
    if (!open) ikb_menu_closed();   // the capture before Esc comes back
    ikb_cursor_update();
}

// 1 while flag (g_block, g_menu) blocks the game's input; state 2 ends at the first poll with nothing held.
static int blocked(volatile int32_t *flag, uint64_t buttons) {
    int32_t k = *flag;
    return k && !(k == 2 && !buttons && plat_cas32(flag, 0, 2) == 2);
}

// TOTK_CAMERA_SENS_X / _Y: the right stick's horizontal and vertical deflection as the game reads it, in percent (SPR
// issue #50: the game's vertical aim answers the stick faster than its horizontal turn). The result is clamped to the
// stick's range, so above 100 a partial deflection grows and a full one stays full. The Raiders mouse camera applies
// the same factors (raiders_mouse.c input_raiders_orbit). Live (cfg_version).
static float cam_sens[2] = {-1, -1};
static unsigned cam_sens_seen;

void input_camera_sens(float out[2]) {
    unsigned ver = cfg_version();
    if (cam_sens[0] < 0 || ver != cam_sens_seen) {
        cam_sens_seen = ver;
        static const char *const keys[2] = {"TOTK_CAMERA_SENS_X", "TOTK_CAMERA_SENS_Y"};
        for (int i = 0; i < 2; i++) {
            double v = cfg_double(keys[i]);
            cam_sens[i] = !isfinite(v) ? 1.f : (float)(v < 10 ? 10 : v > 300 ? 300 : v) / 100.f;
        }
    }
    out[0] = cam_sens[0], out[1] = cam_sens[1];
}

static int32_t stick_scaled(int32_t v, float k) {
    float f = (float)v * k;
    return f > STICK_MAX ? STICK_MAX : f < -STICK_MAX ? -STICK_MAX : (int32_t)lrintf(f);
}

void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    // The menu combo can close the menu inside poll_merged, which hides that poll's buttons.
    int text_open = g_block == 1, menu_open = g_menu == 1;
    poll_merged(buttons, lx, ly, rx, ry);
    int text = text_open || blocked(&g_block, *buttons), menu = menu_open || blocked(&g_menu, *buttons);
    if (text || menu) {
        *buttons = 0; *lx = *ly = *rx = *ry = 0;
    }
    float k[2];
    input_camera_sens(k);
    *rx = stick_scaled(*rx, k[0]), *ry = stick_scaled(*ry, k[1]);
    input_raiders_buttons(*buttons);
}

void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    poll_merged(buttons, lx, ly, rx, ry);
}

int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    int ok = state == 1 && pad_read(&b, sl, sr);
    plat_mutex_unlock(&lock);
    *buttons = b;
    *lx = sl[0];
    *ly = sl[1];
    return ok;
}

uint16_t rumble_motor(float a, float curve, float strength) {
    if (!(a > 0) || !(strength > 0)) return 0;
    float v = powf(a > 1 ? 1 : a, curve) * strength * 65535.0f + 0.5f;
    return v >= 65535.0f ? 65535 : (uint16_t)v;
}

int input_pad_layout(void) {
    return (int)plat_cas32(&pad_layout_shown, 0, 0);
}

int input_pad_label(int pad_id) {
    if (pad_id < PAD_SOUTH || pad_id > PAD_NORTH) return PAD_LABEL_NONE;
    return (int)plat_cas32(&pad_labels[pad_id - PAD_SOUTH], 0, 0);
}

void input_map_snapshot(InputMap *m) {
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    *m = input_map;
    plat_mutex_unlock(&lock);
}

int input_capture(int reset, int *id) {
    static uint8_t prev_k[KEY_COUNT], prev_p[PAD_COUNT];
    static int prev_esc;
    uint8_t k[KEY_COUNT] = {0}, p[PAD_COUNT] = {0};
    int fg = ikb_foreground();
    for (int i = 1; i < KEY_COUNT; i++) k[i] = fg && ikb_down(i);
    int esc = fg && ikb_escape();
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state == 1) pad_physical(p);
    plat_mutex_unlock(&lock);
    int got = INPUT_CAPTURE_NONE;
    if (!reset) {
        if (esc && !prev_esc) got = INPUT_CAPTURE_CANCEL;
        for (int i = 1; i < KEY_COUNT && !got; i++)
            if (k[i] && !prev_k[i]) got = INPUT_CAPTURE_KEY, *id = i;
        for (int i = 1; i < PAD_COUNT && !got; i++)
            if (p[i] && !prev_p[i]) got = INPUT_CAPTURE_PAD, *id = i;
    }
    memcpy(prev_k, k, sizeof k);
    memcpy(prev_p, p, sizeof p);
    prev_esc = esc;
    return got;
}

int input_rumble_triggers_enabled(void) {
    return cfg_bool("TOTK_RUMBLE_TRIGGERS");
}

// Under lock: the open pad is a Switch 2 controller over Bluetooth (switch2.c's virtual gamepad), which takes the game's
// vibration as HD samples through input_rumble_stream and nothing from input_rumble. Checked on each call: the
// controller registers its gamepad only once it is attached, after SDL may already have listed it.
static int pad_s2(void) {
    return state == 1 && pad && switch2_owns(SDL_GetGamepadID(pad));
}

int input_rumble_stream(const float v[2][4]) {
    int ok = 0;
    plat_mutex_lock(&lock);
    if (pad_s2()) ok = switch2_rumble_hd(SDL_GetGamepadID(pad), v);
    plat_mutex_unlock(&lock);
    return ok;
}

int input_rumble(uint16_t low, uint16_t high, uint32_t ms) {
    int ok = 0;
    static int triggers = -1;
    static unsigned seen;
    if (triggers < 0 || seen != cfg_version()) seen = cfg_version(), triggers = input_rumble_triggers_enabled();
    plat_mutex_lock(&lock);
    if (state == 1 && pad && pad_rumble && !pad_s2()) {
        ok = SDL_RumbleGamepad(pad, low, high, ms);
        rumble_lo = low, rumble_hi = high, rumble_until = plat_now_ns() + (uint64_t)ms * 1000000;
        if (triggers) SDL_RumbleGamepadTriggers(pad, high, high, ms);   // unsupported pads return false: ignored
    }
    plat_mutex_unlock(&lock);
    return ok;
}

void input_rumble_feedback(uint16_t low, uint16_t high, uint32_t ms) {
    plat_mutex_lock(&lock);
    rumble_lo = low;
    rumble_hi = high;
    rumble_until = plat_now_ns() + (uint64_t)ms * 1000000;
    plat_mutex_unlock(&lock);
}

// SDL gamepad sensor axes (SDL_sensor.h, a gamepad held in front of you): x to the right, y up out of the face (lying
// flat face up, +y points at the ceiling), z toward the player (out of the bottom edge). The accelerometer reads the
// push against gravity in m/s^2 (lying flat: y = +9.81); the gyro reads rad/s, counter-clockwise positive (right hand).
// Switch six-axis axes (nn::hid, as MacNativeGames' GCMotion feed and its Pro Controller HID path use them): x to the
// right, y toward the top edge (away from the player), z out of the face; acceleration as gravity reads (lying flat:
// z = -1 G). So Switch x = SDL x, Switch y = -SDL z, Switch z = SDL y: a rotation (right-handed to right-handed), so the
// gyro keeps its sense, while the acceleration is also negated (push -> gravity) and scaled to G.
void input_motion_axes(const float a[3], const float g[3], double acc[3], double gyro[3]) {
    acc[0] = -a[0] / SDL_STANDARD_GRAVITY;
    acc[1] = a[2] / SDL_STANDARD_GRAVITY;
    acc[2] = -a[1] / SDL_STANDARD_GRAVITY;
    gyro[0] = g[0];
    gyro[1] = -g[2];
    gyro[2] = g[1];
}

// Under lock: the gamepad the sensors are read from, NULL without one. The open pad, except for Steam's virtual pad,
// whose motion (when it has any) Steam gates by the layout: there the first controller Steam hid that has both sensors,
// looked for once a RESCAN_MS, comes first. One without them is not opened again until it reconnects.
static SDL_Gamepad *motion_source(void) {
    static SDL_JoystickID rejected[8];
    if (motion_extra && !SDL_GamepadConnected(motion_extra)) {
        rt_log("input: \"%s\" (motion only) disconnected", SDL_GetGamepadName(motion_extra));
        SDL_CloseGamepad(motion_extra);
        motion_extra = NULL;
    }
    int pad_on = pad && SDL_GamepadConnected(pad);
    if (pad_on && has_motion(pad) && !(steam_hidden_n && steam_virtual(pad))) {
        if (motion_extra) {
            SDL_CloseGamepad(motion_extra);
            motion_extra = NULL;
        }
        return pad;
    }
    uint64_t now = plat_now_ns() / 1000000u;
    if (!motion_extra && steam_hidden_n && now >= next_motion_scan) {
        next_motion_scan = now + RESCAN_MS;
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n), skip = pad_on ? SDL_GetGamepadID(pad) : 0;
        for (int i = 0; ids && i < n && !motion_extra; i++) {
            int seen = 0;
            for (int r = 0; r < 8; r++) seen |= rejected[r] == ids[i];
            if (ids[i] == skip || seen || !steam_hidden_id(ids[i])) continue;
            SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
            if (g && has_motion(g)) {
                motion_extra = g;
                rt_log("input: motion from \"%s\", the controller behind Steam Input's virtual gamepad",
                       SDL_GetGamepadName(g));
            } else {
                if (g) SDL_CloseGamepad(g);
                memmove(rejected + 1, rejected, sizeof rejected - sizeof rejected[0]);
                rejected[0] = ids[i];
            }
        }
        SDL_free(ids);
    }
    return motion_extra ? motion_extra : pad_on ? pad : NULL;
}

// Under lock: (re)enable the sensors when the motion source changed; 1 if it has both and they are on.
static int sensors_ready(SDL_Gamepad *src) {
    SDL_JoystickID id = SDL_GetGamepadID(src);
    if (id == sensor_pad) return sensor_ok;
    sensor_pad = id;
    motion_bias_reset(motion_global());   // the bias is the old controller's
    // Nothing drains the SDL event queue: no event per sample (the data still updates, SDL_SendJoystickSensor)
    SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);
    sensor_ok = has_motion(src) && SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, true) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, true);
    if (sensor_ok) rt_log("input: motion sensors on (gyro %.0f Hz, accelerometer %.0f Hz)",
                          (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_GYRO),
                          (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_ACCEL));
    else rt_log("input: \"%s\" has no gyro and accelerometer: the six-axis sensor reads a controller at rest",
                SDL_GetGamepadName(src));
    return sensor_ok;
}

int input_motion_enabled(void) {
    static int on = -1;
    static unsigned seen;
    unsigned v = cfg_version();
    if (on < 0 || v != seen) {
        seen = v;
        on = cfg_bool("TOTK_MOTION");
    }
    return on;
}

// 250 Hz: the gamepads update (reports read, rumble expiry) and the newest gyro and accelerometer sample goes into the
// fusion. Without a gamepad with sensors, or with motion off (TOTK_MOTION=0, live), nothing is fed and the six-axis
// sensor reads at rest.
static void motion_main(void *arg) {
    (void)arg;
    for (;;) {
        plat_wait_ns(4000000);
        float a[3], g[3];
        int have = 0;
        plat_mutex_lock(&lock);
        int16_t zl = 0;
        SDL_Gamepad *src = motion_source();
        if (src) {
            SDL_UpdateGamepads();
            have = sensors_ready(src) && SDL_GetGamepadSensorData(src, SDL_SENSOR_ACCEL, a, 3) &&
                   SDL_GetGamepadSensorData(src, SDL_SENSOR_GYRO, g, 3);
            if (pad && SDL_GamepadConnected(pad)) zl = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        }
        plat_mutex_unlock(&lock);
        {   // TOTK_INPUT_TRACE=1 (diagnostic): ZL threshold crossings and gaps of 20 ms or more in the gamepad's report
            // stream (the gyro reading unchanged), as the trace that found rumble freezing a Flydigi pad's input
            static int trace = -1, zl_on, same;
            static float lg[3];
            static uint64_t stall_t0;
            if (trace < 0) trace = getenv("TOTK_INPUT_TRACE") && strcmp(getenv("TOTK_INPUT_TRACE"), "0");
            if (trace) {
                uint64_t now = kern_now_ns();
                int on = zl > TRIGGER_ON;
                if (on != zl_on) rt_log("trace: t%.3f ZL %s (axis %d)", now / 1e6, on ? "pressed" : "released", zl), zl_on = on;
                if (have && g[0] == lg[0] && g[1] == lg[1] && g[2] == lg[2]) {
                    if (!same++) stall_t0 = now;
                } else {
                    if (same >= 5)
                        rt_log("trace: t%.3f reports stalled %.1f ms (ZL %s)", now / 1e6, (now - stall_t0) / 1e6 + 4,
                               zl_on ? "held" : "up");
                    same = 0;
                }
                if (have) lg[0] = g[0], lg[1] = g[1], lg[2] = g[2];
            }
        }
        if (!have || !input_motion_enabled()) continue;
        double acc[3], gyro[3];
        input_motion_axes(a, g, acc, gyro);
        motion_feed(motion_global(), acc, gyro, kern_now_ns());
    }
}

void input_motion_start(void) {
    plat_mutex_lock(&lock);
    if (!state) start();
    if (!motion_thread) {
        if (!input_motion_enabled()) rt_log("input: motion off (TOTK_MOTION=0); it can be turned on while the game runs");
        if (state != 1) motion_thread = -1;
        else {
            if (!plat_thread_spawn(motion_main, NULL, "motion", 0)) rt_fatal("input: cannot start the motion thread");
            motion_thread = 1;
        }
    }
    plat_mutex_unlock(&lock);
}


void input_shutdown(void) {
#ifdef _WIN32
    plat_mutex_lock(&lock);
    if (pad) (void)rh_detach(pad);
    ds5_exit();
    rh_shutdown();
    static volatile int32_t shutdown_logged;
    if (!plat_xchg32(&shutdown_logged, 1)) rt_log("renhdrum: shutdown complete");
    plat_mutex_unlock(&lock);
#endif
}
