// Run with python tools/test_firmware.py. Inputs are debounced button masks.
#include "modules/encoder/knob_output.h"
#include "modules/usb/usb_descriptors.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { ITF_KEYBOARD, ITF_MOUSE, ITF_GAMEPAD, BUTTON_COUNT = 7 };
enum { HID_KEY_KEYPAD_1 = 0x59, HID_KEY_KEYPAD_0 = 0x62, TAB = 0x2b };
typedef enum { MODE_BOOTLOADER, MODE_KEYBOARD, MODE_GAMEPAD } SystemMode;
typedef struct {
    uint8_t keymap_keyboard[BUTTON_COUNT], keymap_gamepad[BUTTON_COUNT];
    uint16_t start_protection_ms;
    bool start_macro_enabled;
    uint8_t start_macro_trigger_key, start_macro_password[4];
} RemapConfig;

static RemapConfig settings;
static unsigned tick_ms, clock_offset, busy_until, fail_at, reports, first_mouse;
static int mouse_sum;
static uint32_t pad;
static uint8_t host[PHAC_KEY_SLOTS], host_mods, down[64];
static int gamepad_x;
static unsigned down_time[64], presses;

static const RemapConfig *remap_get_config(void) { return &settings; }
static uint32_t board_millis(void) { return clock_offset + tick_ms; }
static bool tud_hid_n_ready(unsigned itf) { return itf != ITF_KEYBOARD || tick_ms >= busy_until; }

static bool tud_hid_n_report(unsigned itf, unsigned id, const void *data, unsigned len)
{
    assert(itf == ITF_KEYBOARD && !id && tud_hid_n_ready(itf));
    assert(len == sizeof(PhacKeyboardReport));
    const PhacKeyboardReport *report = data;
    const uint8_t *keys = report->keys;
    assert(!report->reserved);
    if (tick_ms == fail_at) return false;
    host_mods = report->modifiers;
    ++reports;
    for (unsigned i = 0; i < sizeof(host); ++i) {
        if (!keys[i]) continue;
        assert(keys[i] < 0xe0 || keys[i] > 0xe7);
        assert(!memchr(keys, keys[i], i));
        if (memchr(host, keys[i], sizeof(host))) continue;
        assert(presses < sizeof(down));
        down_time[presses] = tick_ms;
        down[presses++] = keys[i];
    }
    memcpy(host, keys, sizeof(host));
    return true;
}

static bool tud_hid_n_mouse_report(unsigned itf, int id, int btn, int x, int y, int w, int p)
{
    assert(itf == ITF_MOUSE && !id && !btn && !y && !w && !p);
    if (!first_mouse) first_mouse = tick_ms;
    mouse_sum += x;
    return true;
}

static bool tud_hid_n_gamepad_report(unsigned itf, int id, int x, int y, int z, int rz,
                                     int rx, int ry, int hat, uint32_t buttons)
{
    assert(itf == ITF_GAMEPAD && !id && !y && !z && !rz && !rx && !ry && !hat);
    if (tick_ms == fail_at) return false;
    gamepad_x = x;
    pad = buttons;
    return true;
}

#include "start_impl.h"

static void reset(void)
{
    settings = (RemapConfig){
        .keymap_keyboard = {4,5,6,7,8,9,10}, .keymap_gamepad = {0,1,2,3,4,5,6},
        .start_protection_ms = 100, .start_macro_enabled = true,
        .start_macro_trigger_key = TAB, .start_macro_password = {1,0,0,9}
    };
    memset(host, 0, sizeof(host));
    memset(&last_keyboard, 0, sizeof(last_keyboard));
    start_state = (StartButtonState){0};
    keyboard_dirty = true;
    current_mode = MODE_KEYBOARD;
    tick_ms = clock_offset = busy_until = fail_at = reports = first_mouse = presses = pad = 0;
    host_mods = 0;
    gamepad_x = mouse_sum = 0;
    knob_output_reset();
}

static uint32_t triple(void)
{
    return tick_ms >= 100 && tick_ms < 320 && tick_ms % 100 < 20 ? START_MASK : 0;
}

static void tick(uint32_t btn)
{
    knob_output_tick();
    if (current_mode == MODE_KEYBOARD) handle_keyboard_mouse_mode(btn);
    else handle_gamepad_mode(btn);
}

static void test_digits(void)
{
    for (unsigned d = 0; d < 10; ++d) {
        reset();
        clock_offset = UINT32_MAX - 360;
        settings.start_macro_trigger_key = 0x28;
        memset(settings.start_macro_password, (int)d, 4);
        for (tick_ms = 1; tick_ms <= 900; ++tick_ms) tick(triple());
        assert(presses == 5 && down[0] == 0x28 && down_time[0] == 350);
        for (int i = 1; i <= 4; ++i) {
            assert(down[i] == (d ? 0x58 + d : 0x62));
            assert(down_time[i] == 350u + 100u*i);
        }
        assert(!start_state.macro_executing && !host[0]);
    }
    reset();
    settings.start_macro_trigger_key = 0;
    for (tick_ms = 1; tick_ms < 900; ++tick_ms) tick(triple());
    assert(!presses && !start_state.macro_executing);
}

static void test_retry(void)
{
    for (unsigned failure = 350; failure <= 800; failure += 50) {
        reset();
        fail_at = failure;
        for (tick_ms = 1; tick_ms < 850; ++tick_ms) {
            tick(triple());
            if (tick_ms == failure) assert(start_state.macro_executing);
        }
        const uint8_t expected[] = {TAB,0x59,0x62,0x62,0x61};
        assert(presses == sizeof(expected) && !memcmp(down, expected, sizeof(expected)));
        assert(down_time[4] == (failure <= 750 ? 751u : 750u));
        assert(!start_state.macro_executing && !host[0]);
    }
    reset();
    for (tick_ms = 1; tick_ms < 1100; ++tick_ms) {
        if (tick_ms == 500) busy_until = 570;
        tick(triple());
    }
    assert(presses == 5 && down_time[2] == 620 && down_time[4] == 820);
}

static void test_overlap(void)
{
    reset();
    const KnobConfig mouse = {.mouse_target = 1, .mouse_gain = 60};
    const KnobConfig key = {.mouse_target = 5, .cw_key = 14, .divider = 1};
    for (tick_ms = 1; tick_ms < 1100; ++tick_ms) {
        uint32_t btn = triple();
        if (tick_ms >= 280 && tick_ms < 900) btn |= 2;
        if (tick_ms >= 410 && tick_ms < 430) btn |= 1;
        if (tick_ms == 410) knob_output_step(&mouse, 0, 1, false);
        if (tick_ms == 460) knob_output_step(&key, 1, 1, false);
        if (tick_ms >= 760 && tick_ms < 825) btn |= START_MASK;
        tick(btn);
        if (tick_ms >= 280 && tick_ms < 900) assert(memchr(host, 5, 6));
    }
    const uint8_t expected[] = {5,TAB,4,0x59,14,0x62,0x62,0x61};
    assert(presses == sizeof(expected) && !memcmp(down, expected, sizeof(expected)));
    assert(first_mouse == 410 && mouse_sum == 60);

    reset();
    settings.keymap_keyboard[0] = TAB;
    for (tick_ms = 1; tick_ms < 1100; ++tick_ms)
        tick(triple() | ((tick_ms >= 280 && tick_ms < 420) ? 1u : 0u));
    assert(presses == 6 && down[0] == TAB && down[1] == TAB && down_time[1] == 421);
    reset();
    for (tick_ms = 1; tick_ms < 1100; ++tick_ms)
        tick(triple() | ((tick_ms >= 280 && tick_ms < 420) ? 0x5fu : 0u));
    assert(presses == 11 && down[6] == TAB && down_time[6] == 350);
}

static void test_protection(void)
{
    reset();
    for (tick_ms = 1; tick_ms < 1200; ++tick_ms) tick(tick_ms >= 300 ? START_MASK : triple());
    assert(presses == 5 && !host[0]); // held third press stays consumed
    reset();
    for (tick_ms = 1; tick_ms < 1200; ++tick_ms) {
        bool extra = tick_ms >= 400 && tick_ms < 740 && tick_ms % 100 < 20;
        tick(extra ? START_MASK : triple());
    }
    assert(presses == 5 && !start_state.macro_executing);
    reset();
    settings.start_macro_enabled = false;
    for (tick_ms = 1; tick_ms <= 501; ++tick_ms) tick(START_MASK);
    assert(presses == 1 && down_time[0] == 101);
    reset();
    current_mode = MODE_GAMEPAD;
    for (tick_ms = 1; tick_ms < 900; ++tick_ms) {
        tick(tick_ms >= 500 ? START_MASK : triple());
        assert(pad == (tick_ms >= 600 ? START_MASK : 0));
    }
    assert(!presses && !start_state.macro_executing);
    reset();
    for (tick_ms = 1; tick_ms < 900; ++tick_ms) {
        if (tick_ms == 360) cancel_start_macro();
        tick(triple());
        if (tick_ms == 360) assert(!host[0] && !keyboard_dirty);
    }
    assert(presses == 1 && !start_state.macro_executing);
    unsigned before = reports;
    cancel_start_macro();
    tick(0);
    assert(reports == before + 1);
}

static void test_limits(void)
{
    reset();
    settings.keymap_keyboard[0] = TAB;
    for (tick_ms = 1; tick_ms < 16100; ++tick_ms)
        tick(triple() | (tick_ms >= 280 && tick_ms < 15300 ? 1u : 0u));
    assert(presses == 1 && down[0] == TAB && !start_state.macro_executing && !host[0]);

    // If a synthetic key reached the host before the stall, release it
    // in the first available report. Never type delayed digits.
    reset();
    for (tick_ms = 1; tick_ms < 13000; ++tick_ms) {
        if (tick_ms == 370) busy_until = 12370;
        tick(triple());
        if (tick_ms == 550) assert(!start_state.macro_executing && host[0] == TAB);
        if (tick_ms == 12370) assert(!host[0]);
    }
    assert(presses == 1 && down[0] == TAB);

    reset();
    for (tick_ms = 1; tick_ms < 2000; ++tick_ms) {
        // Each individual wait is short enough. The cumulative deadline
        // still has to cancel the macro, including across the clock wrap.
        clock_offset = UINT32_MAX - 670;
        if (tick_ms >= 310 && tick_ms < 1300 && (tick_ms - 310) % 150 == 0)
            busy_until = tick_ms + 140;
        tick(triple());
    }
    assert(presses < 5 && !host[0] && !start_state.macro_executing);
}

static void test_clicks(void)
{
    reset();
    settings.start_protection_ms = 0;
    for (tick_ms = 1; tick_ms < 1000; ++tick_ms) tick(triple());
    assert(presses == 5 && down[0] == TAB); // no ordinary START
    for (unsigned n = 1; n <= 2; ++n) {
        reset();
        settings.start_protection_ms = 0;
        for (tick_ms = 1; tick_ms < 900; ++tick_ms)
            tick(tick_ms < 100*(n+1) ? triple() : 0);
        assert(presses == n && !host[0] && down[0] == 9 && down_time[0] == n*100+300);
        if (n == 2) assert(down[1] == 9 && down_time[1] == 536);
    }
    reset();
    for (tick_ms = 1; tick_ms < 900; ++tick_ms) tick(tick_ms < 100 ? START_MASK : 0);
    assert(!presses);
    reset();
    for (tick_ms = 1; tick_ms < 900; ++tick_ms) tick(tick_ms <= 100 ? START_MASK : 0);
    assert(presses == 1 && down_time[0] == 301);
    reset();
    for (tick_ms = 1; tick_ms <= 600; ++tick_ms) tick(START_MASK);
    assert(presses == 1 && down_time[0] == 301 && host[0] == 9);
    reset();
    settings.start_protection_ms = 500;
    for (tick_ms = 1; tick_ms <= 600; ++tick_ms) tick(START_MASK);
    assert(presses == 1 && down_time[0] == 501 && host[0] == 9);
    reset();
    settings.start_protection_ms = 0;
    settings.start_macro_enabled = false;
    tick_ms = 1;
    tick(START_MASK);
    assert(presses == 1 && down_time[0] == 1 && host[0] == 9);
}

static void test_new_gesture(void)
{
    // A single click at 100 ms resolves at 400 ms. Its usage may be disabled
    // or occupied by another key. Neither should cancel the new triple click.
    for (unsigned conflict = 0; conflict <= 1; ++conflict) {
        reset();
        settings.start_protection_ms = 0;
        settings.keymap_keyboard[START_INDEX] = conflict ? 4 : 0;
        for (tick_ms = 1; tick_ms < 1300; ++tick_ms) {
            bool single = tick_ms >= 100 && tick_ms < 120;
            bool again = tick_ms >= 420 && tick_ms < 640 && (tick_ms - 420) % 100 < 20;
            uint32_t other = conflict && tick_ms >= 390 && tick_ms < 610 ? 1u : 0u;
            tick((single || again ? START_MASK : 0) | other);
        }
        assert(presses == 5 + conflict && down[conflict] == TAB);
        assert(down_time[conflict] == 670 && !host[0]);
    }
}

static void test_rollover(void)
{
    reset();
    settings.start_protection_ms = 0;
    settings.start_macro_enabled = false;
    tick_ms = 1;
    tick(0x5f);
    ++tick_ms;
    tick(0x7f);
    assert(presses == 7 && host[6] == 10);
    ++tick_ms;
    tick(0x5f);
    assert(presses == 7 && host[5] == 10);

    KnobConfig key = {.mouse_target = 5, .cw_key = 11, .divider = 1};
    knob_output_step(&key, 0, 1, false);
    key.cw_key = 12;
    knob_output_step(&key, 1, 1, false);
    ++tick_ms;
    tick(0x7f);
    assert(presses == 10 && host[8] && !host[9]);
    for (; tick_ms < 30; ++tick_ms) tick(0x7f);
    assert(presses == 10 && host[6] == 10 && !host[7]);

    reset();
    settings.keymap_keyboard[0] = 0xe0;
    settings.keymap_keyboard[1] = 0xe7;
    settings.start_macro_trigger_key = 0xe2;
    for (tick_ms = 1; tick_ms < 1000; ++tick_ms) {
        tick(triple() | 3u);
        assert(host_mods == (tick_ms >= 350 && tick_ms < 400 ? 0x85 : 0x81));
    }
    tick(0);
    assert(!host_mods && presses == 4 && down[0] == 0x59);
}

static void test_axes(void)
{
    reset();
    current_mode = MODE_GAMEPAD;
    const KnobConfig cfg = {.gamepad_target = 1, .gamepad_gain = 100};
    knob_output_step(&cfg, 0, 2, true);
    tick_ms = fail_at = 1;
    tick(0);
    assert(!gamepad_x);
    ++tick_ms;
    tick(0);
    assert(gamepad_x == 127);
    ++tick_ms;
    tick(0);
    assert(gamepad_x == -55);
    ++tick_ms;
    tick(0);
    assert(gamepad_x == -55);
}

int main(void)
{
    test_digits();
    test_retry();
    test_overlap();
    test_protection();
    test_limits();
    test_clicks();
    test_new_gesture();
    test_rollover();
    test_axes();
    puts("PASS: START, expiry, 10-key reports, modifiers, knob overlap and gamepad retries");
    return 0;
}
