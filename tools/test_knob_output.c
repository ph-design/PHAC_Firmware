// cc -std=c11 -I. tools/test_knob_output.c modules/encoder/knob_output.c -o test_knob_output
#include "modules/encoder/knob_output.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void tick(unsigned ms)
{
    while (ms--) knob_output_tick();
}

static void mouse(int x, int y, int wheel, int pan, bool sent)
{
    int8_t report[4];
    assert(knob_mouse_peek(report) == !!(x || y || wheel || pan));
    assert(report[0] == x && report[1] == y && report[2] == wheel && report[3] == pan);
    if (sent) knob_mouse_sent(report);
}

static void drain(int x, int y)
{
    int8_t report[4];
    for (int i = 0; i < 200; ++i) {
        knob_output_tick();
        if (!knob_mouse_peek(report)) {
            assert(x == 0 && y == 0);
            return;
        }
        assert(report[0] >= -127 && report[1] >= -127);
        x -= report[0];
        y -= report[1];
        knob_mouse_sent(report);
    }
    assert(0 && "mouse did not drain");
}

static void test_mouse(void)
{
    KnobConfig a = {.mouse_target=1, .mouse_gain=60};
    KnobConfig b = {.mouse_target=2, .mouse_gain=60, .invert=1};
    knob_output_reset();
    knob_output_step(&a, 0, 1, false);
    knob_output_step(&b, 1, 1, false);
    tick(1);
    mouse(10, -10, 0, 0, false);
    tick(20); // USB busy
    mouse(10, -10, 0, 0, true);
    mouse(0, 0, 0, 0, false);
    drain(50, -50);

    b.mouse_target = 1;
    knob_output_step(&a, 0, 10, false);
    knob_output_step(&b, 1, -10, false);
    tick(1);
    mouse(127, 0, 0, 0, true);
    drain(1200-127, 0);
    knob_output_step(&a, 0, -20, false);
    tick(1);
    mouse(-127, 0, 0, 0, true);
    drain(-1200+127, 0);
    a.mouse_gain = 1;
    for (int n = -20; n <= 20; ++n) {
        knob_output_step(&a, 0, n, false);
        drain(n, 0);
    }
    a.mouse_target = 0;
    knob_output_step(&a, 0, 99, false);
    drain(0, 0);
}

static void test_wheels(void)
{
    KnobConfig a = {.mouse_target=3, .divider=4};
    KnobConfig b = {.mouse_target=4, .divider=2, .invert=1};
    knob_output_reset();
    knob_output_step(&a, 0, 3, false);
    knob_output_step(&b, 1, 1, false);
    mouse(0, 0, 0, 0, false);
    knob_output_step(&a, 0, -2, false);
    knob_output_step(&b, 1, 3, false);
    knob_output_step(&a, 0, 3, false);
    mouse(0, 0, 1, -2, false);
    tick(50);
    mouse(0, 0, 1, -2, true);
    knob_output_step(&a, 0, -512, false);
    knob_output_step(&b, 1, -260, false);
    mouse(0, 0, -127, 127, true);
    mouse(0, 0, -1, 3, true);
    mouse(0, 0, 0, 0, false);
}

static void pad(int x, int y)
{
    int8_t a, b;
    knob_gamepad_axes(&a, &b);
    assert(a == x && b == y);
    knob_gamepad_sent(a,b);
}

static int distance(int a, int b)
{
    int delta = a - b;
    return delta > 127 ? delta - 255 : delta < -127 ? delta + 255 : delta;
}

static void test_gamepad_queue(void)
{
    KnobConfig x = {.gamepad_target=1, .gamepad_gain=100};
    KnobConfig y = {.gamepad_target=2, .gamepad_gain=85};
    knob_output_reset();
    knob_output_step(&x, 0, 1, true);
    pad(100,0);
    knob_output_step(&x, 0, -2, true);
    knob_output_step(&y, 1, 3, true);
    for (int i = 0; i < 20; ++i) {
        int8_t a,b;
        knob_output_tick();
        knob_gamepad_axes(&a,&b);
        assert(a == -27 && b == 127); // USB busy, nothing committed
    }
    pad(-27,127);
    pad(-100,-1);
    pad(-100,0);
    pad(-100,0);
    knob_output_step(&x,0,1,true);
    knob_output_discard();
    pad(-100,0);
    // Bursts can wrap many times. Every delivered delta retains its sign.
    for (int sign = -1; sign <= 1; sign += 2) {
        knob_output_reset();
        int total_x = 0, total_y = 0;
        int8_t prev_x = 0, prev_y = 0;
        for (int frame = 0; frame < 600; ++frame) {
            if (frame < 100) {
                knob_output_step(&x, 0, sign*3, true);
                knob_output_step(&y, 1, -sign*4, true);
            }
            int8_t a,b;
            knob_gamepad_axes(&a,&b);
            if (frame % 3 == 0) continue;
            int dx = distance(a,prev_x), dy = distance(b,prev_y);
            assert(dx * sign >= 0 && dy * sign <= 0);
            total_x += dx;
            total_y += dy;
            knob_gamepad_sent(a,b);
            prev_x = a;
            prev_y = b;
        }
        assert(total_x == sign*30000 && total_y == -sign*34000);
    }
}

static void test_gamepad(void)
{
    KnobConfig a = {.gamepad_target=1, .gamepad_gain=60, .mouse_target=1, .mouse_gain=60};
    KnobConfig b = {.gamepad_target=2, .gamepad_gain=60, .invert=1};
    knob_output_reset();
    knob_output_step(&a, 0, 2, true);
    knob_output_step(&b, 1, 2, true);
    pad(120, -120);
    knob_output_step(&a, 0, 1, true);
    knob_output_step(&b, 1, 1, true);
    pad(-75, 75);
    b.gamepad_target = 1;
    knob_output_step(&b, 1, 3, true);
    pad(53, 75); // -75 - 127 on the 255-count ring
    pad(0, 75);
    a.gamepad_target = 0;
    knob_output_step(&a, 0, 100, true);
    pad(0, 75);
    drain(0, 0);
    knob_output_reset();
    pad(0, 0);
}

// Zero-padded six-key reports. Each check models a fresh physical scan.
static void keyboard(const char *physical, const char *expected, bool changed, bool ack)
{
    uint8_t keys[6] = {0}, want[6] = {0};
    memcpy(keys, physical, strlen(physical));
    memcpy(want, expected, strlen(expected));
    assert(knob_keyboard_merge(keys) == changed);
    assert(!memcmp(keys, want, sizeof(keys)));
    if (ack) knob_keyboard_sent();
}

static void test_keyboard(void)
{
    KnobConfig a = {.mouse_target=5, .divider=2, .cw_key='A', .ccw_key='B'};
    KnobConfig b = {.mouse_target=5, .divider=1, .cw_key='C', .ccw_key='D', .invert=1};
    knob_output_reset();
    keyboard("X", "X", true, true);
    knob_output_step(&a, 0, 4, false);
    knob_output_step(&a, 0, -2, false);
    keyboard("X", "XA", true, false);
    tick(50);
    keyboard("X", "XA", true, true);
    tick(4);
    knob_output_step(&b, 1, 1, false);
    keyboard("X", "XAD", true, true);
    tick(3);
    keyboard("X", "XAD", false, false);
    tick(1);
    keyboard("X", "XD", true, false);
    tick(1);
    keyboard("X", "XD", true, true); // delayed A release, D stays held
    keyboard("X", "XD", false, false);
    tick(1);
    keyboard("X", "XDA", true, true);
    tick(2);
    keyboard("X", "XA", true, true);
    tick(6);
    keyboard("X", "X", true, true);
    tick(1);
    keyboard("X", "XB", true, true);
    tick(8);
    keyboard("X", "X", true, true);
    tick(1);
    keyboard("X", "X", false, false);

    // A physically held usage needs a release frame before the queued tap.
    keyboard("A", "A", true, true);
    knob_output_step(&a, 0, 2, false);
    keyboard("A", "A", false, false);
    keyboard("", "", true, true);
    tick(1);
    keyboard("", "A", true, true);
    tick(2);
    keyboard("UVWXYZ", "UVWXYZ", true, true); // physical preemption
    tick(10);
    keyboard("UVWXYZ", "UVWXYZ", false, false);
    keyboard("UVWXY", "UVWXY", true, true); // preempted A was already delivered
    knob_output_step(&b, 1, -1, false);
    keyboard("UVWXY", "UVWXYC", true, true);
    tick(7);
    keyboard("UVWXY", "UVWXYC", false, false);
    tick(1);
    keyboard("UVWXY", "UVWXY", true, true);

    // Simultaneous taps of the same key mustn't collapse to one press.
    knob_output_reset();
    knob_output_step(&a, 0, 2, false);
    knob_output_step(&a, 1, 2, false);
    for (int n = 0; n < 2; ++n) {
        keyboard("", "A", true, true);
        tick(8);
        keyboard("", "", true, true);
        tick(1);
    }
    keyboard("", "", false, false);

    // Seven physical usages, one macro and both knobs can coexist.
    knob_output_reset();
    uint8_t large[10] = {4,5,6,7,8,9,10,11};
    knob_output_step(&a, 0, 2, false);
    knob_output_step(&b, 1, 1, false);
    assert(knob_keyboard_merge_n(large,10));
    assert(large[8] == 'A' && large[9] == 'D');
    knob_keyboard_sent();
    tick(8);
    large[8] = large[9] = 0;
    assert(knob_keyboard_merge_n(large,10));
    assert(!large[8] && !large[9]);
    knob_keyboard_sent();
    assert(!knob_keyboard_merge_n(large,10));
}

static void test_limits_and_reset(void)
{
    KnobConfig cfg = {.mouse_target=1, .mouse_gain=120, .invert=1, .divider=1, .cw_key='X'};
    knob_output_reset();
    knob_output_step(&cfg, 0, INT_MIN, false);
    tick(1);
    mouse(127, 0, 0, 0, false);
    cfg.mouse_target = 5;
    knob_output_step(&cfg, 1, INT_MIN, false);
    for (int i = 0; i < 64; ++i) {
        keyboard("", "X", true, true);
        tick(8);
        keyboard("", "", true, true);
        tick(1);
    }
    keyboard("", "", false, false);
    knob_output_step(&cfg, 1, -1, false);
    keyboard("", "X", true, true);
    knob_output_reset();
    knob_output_step(&cfg, 0, 1, false); // unassigned CCW after inversion
    keyboard("", "", false, false);
    drain(0, 0);
}

int main(void)
{
    test_mouse();
    test_wheels();
    test_gamepad();
    test_gamepad_queue();
    test_keyboard();
    test_limits_and_reset();
    puts("PASS: knob motion, HID retries, wheels, keyboard pulses, gamepad and reset");
    return 0;
}
