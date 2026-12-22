// Host test: cc -std=c11 -O2 tools/test_knob_verify.c modules/encoder/knob_verify.c
//            modules/encoder/contact.c -o test_knob_verify
#include "../modules/encoder/knob_verify.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const ContactParams direct = {0,0,0};
static const uint8_t cycle[] = {0,2,3,1};
static Contact reference;
static uint8_t out[64];
static uint32_t now;
static int sign, index_ba;

static int32_t field(int offset)
{
    int32_t n;
    memcpy(&n, out + offset, 4);
    return n;
}

static unsigned report(void)
{
    memset(out, 0xa5, sizeof(out));
    knob_verify_report(out, now);
    for (int i = 0; i < 8; ++i) assert(out[i] == 0xa5);
    assert(out[8] == 1 && out[9] <= 3);
    assert((uint32_t)field(12) == (sign > 0 ? reference.motion.positive : reference.motion.negative));
    assert((uint32_t)field(16) == (sign > 0 ? reference.motion.negative : reference.motion.positive));
    assert(field(24) == field(12) - field(16));
    assert((uint32_t)field(36) == reference.input.invalid);
    return (unsigned)out[10] | ((unsigned)out[11] << 8);
}

static void begin(ContactParams p, int polarity)
{
    sign = polarity;
    now = UINT32_MAX - 100000u;
    index_ba = 0;
    contact_init(&reference, p, 0, now);
    knob_verify_begin(p, 0, now, sign);
    assert(report() == (KNOB_VERIFY_INCOMPLETE | KNOB_VERIFY_UNSETTLED));
    assert(!out[9] && !field(32) && !field(40) && !field(44) && !field(60));
}

static void sample(uint32_t dt, int delta)
{
    index_ba = (index_ba + 4 + sign * delta) % 4;
    now += dt;
    contact_feed(&reference, cycle[index_ba], now);
    knob_verify_feed(cycle[index_ba], now);
}

static void spin(int steps, uint32_t period)
{
    int direction = steps > 0 ? 1 : -1;
    while (steps) {
        sample(period, direction);
        steps -= direction;
    }
}

static void good_turns(void)
{
    const uint32_t speeds[] = {625,1250,2500,12500,50000};
    for (int polarity = -1; polarity <= 1; polarity += 2) {
        for (unsigned i = 0; i < sizeof(speeds)/sizeof(*speeds); ++i) {
            uint32_t dt = speeds[i];
            begin(direct, polarity);
            spin(80, dt);
            assert((report() & KNOB_VERIFY_INCOMPLETE) && out[9] == 1);
            spin(-2, dt);
            assert((report() & KNOB_VERIFY_INCOMPLETE) && out[9] == 1);
            spin(-1, dt);
            assert((report() & KNOB_VERIFY_INCOMPLETE) && out[9] == 2);
            spin(-77, dt);
            sample(999999, 0);
            assert(report() == KNOB_VERIFY_UNSETTLED && out[9] == 3 && field(28) == 999);
            sample(1, 0);
            assert(!report() && field(28) == 1000);
            assert(field(12) == 80 && field(16) == 80 && field(20) == 80 && !field(24));
            assert(!field(32) && !field(40) && field(44) == 160);
            assert(field(48) == (int32_t)(dt * 79 / 1000) && field(48) == field(52));
            assert(field(56) == (int32_t)(dt / 1000));
        }
    }
}

static unsigned round_trip(int peak, int net, uint32_t gap)
{
    begin(direct, 1);
    spin(peak, 10000);
    sample(gap, -1);
    spin(net - peak + 1, 10000);
    sample(1000000, 0);
    unsigned errors = report();
    assert(field(20) == peak && field(24) == net);
    return errors;
}

static void boundaries(void)
{
    assert(!round_trip(76, 4, 300000));
    assert(!round_trip(84, -4, 1000));
    assert(round_trip(80, 0, 300001) == KNOB_VERIFY_SLOW_TURN);
    for (int polarity = -1; polarity <= 1; polarity += 2) {
        for (unsigned pause = 0; pause <= 500000; pause += 500000) {
            begin((ContactParams){1000,25,0}, polarity);
            spin(80,5000);
            sample(pause + 5000,-1);
            sample(5000,1); // return to the same peak after a short bounce
            spin(-80,5000);
            sample(1100000,0);
            assert(report() == (pause ? KNOB_VERIFY_SLOW_TURN : 0u));
            assert(field(20) == 80 && !field(24) && field(40) == 1);
            assert(field(56) == (int32_t)(pause/1000 + 15));
        }
    }
    assert(round_trip(75, 0, 5000) == KNOB_VERIFY_BAD_PEAK);
    assert(round_trip(85, 0, 5000) == KNOB_VERIFY_BAD_PEAK);
    assert(round_trip(80, 5, 5000) == KNOB_VERIFY_BAD_RETURN);
    assert(round_trip(80, -5, 5000) == KNOB_VERIFY_BAD_RETURN);
    assert(round_trip(80, 9, 5000) == (KNOB_VERIFY_BAD_RETURN | KNOB_VERIFY_INCOMPLETE));

    begin(direct, -1);
    spin(-1, 10000);
    spin(81, 10000);
    spin(-80, 10000);
    sample(1000000, 0);
    assert(report() == KNOB_VERIFY_WRONG_START);
    assert(field(20) == 80 && field(40) == 1);

    begin(direct, 1);
    spin(40, 10000);
    for (int i = 0; i < 3; ++i) {
        sample(10000, -1);
        sample(10000, 1);
    }
    spin(40, 10000);
    spin(-80, 10000);
    sample(1000000, 0);
    assert(report() == KNOB_VERIFY_BACKTRACK && !field(24) && field(40) == 3);

    begin(direct, 1);
    spin(80, 10000);
    spin(-80, 10000);
    spin(80, 10000);
    spin(-80, 10000);
    sample(1000000, 0);
    assert(report() == KNOB_VERIFY_BACKTRACK && field(20) == 80 && field(40) == 80);

    begin(direct, 1);
    sample(1000, 2);
    sample(1000, 2);
    spin(80, 10000);
    spin(-80, 10000);
    sample(1000000, 0);
    assert(report() == KNOB_VERIFY_INVALID && field(36) == 2);
}

static void residual(void)
{
    assert(!round_trip(80, 0, 10000));
    sample(10000, -1);
    assert(report() == (KNOB_VERIFY_UNSETTLED | KNOB_VERIFY_DRIFT));
    assert(field(32) == 1 && field(60) == -1);
    sample(10000, 1);
    sample(1000000, 0);
    assert(report() == KNOB_VERIFY_DRIFT && !field(24));
    assert(field(32) == 2 && !field(60) && field(52) == 790);

    for (uint32_t gap = 99999; gap <= 100000; ++gap) {
        begin(direct, -1);
        spin(80, 5000);
        spin(-80, 5000);
        sample(gap, 1);
        sample(1000000, 0);
        assert(report() == (gap == 100000 ? KNOB_VERIFY_DRIFT : 0u));
    }
}

static void delayed(void)
{
    // Deliberately feed sparse heartbeats so a single call can release both
    // directions. An unprocessed edge at the one-second mark must block a pass.
    ContactParams p = {1000,25,0};
    begin(p, -1);
    spin(80, 12500);
    spin(-80, 12500);
    sample(1001025, 1);
    assert(report() == KNOB_VERIFY_UNSETTLED && field(28) == 1000);
    sample(1025, 0);
    assert((report() & KNOB_VERIFY_DRIFT) && field(32) == 1);

    begin(p, 1);
    spin(80, 12500);
    spin(-78, 12500); // Rest at BA=3 so the following low pulse survives closing.
    sample(200000, 1);
    sample(300, -1);
    sample(1100000, 0);
    assert(report() == KNOB_VERIFY_DRIFT && field(32) == 2 && !field(60));

    const ContactParams filters[] = {{1000,25,0},{5000,25,25000},{18000,25,25000},{0,25,10000}};
    uint32_t r = 117;
    for (unsigned k = 0; k < sizeof(filters)/sizeof(*filters); ++k) {
        begin(filters[k], k % 2 ? -1 : 1);
        spin(80, 12500);
        spin(-80, 12500);
        sample(1100000, 0);
        assert(!report() && field(20) == 80);
        for (unsigned i = 0; i < 20000; ++i) {
            r = 1664525u * r + 1013904223u;
            sample(1 + (r >> 16) % 700, (int)((r >> 12) & 3u) - 1);
            if (i % 100 == 0) report();
        }
        sample(1100000, 0);
        assert((report() & KNOB_VERIFY_DRIFT) && !reference.input.overflow);
    }
}

// Use 128 us block ends in addition to every edge and reverse without a pause.
// Even filters with long release gaps should preserve this clean reversal.
static void speed_sweep(void)
{
    const ContactParams filters[] = {{1000,25,0},{5000,25,25000},{18000,25,25000},{0,25,10000}};
    const uint32_t periods[] = {625,1250,2500,5000,12500,50000};
    for (unsigned k = 0; k < sizeof(filters)/sizeof(*filters); ++k) {
        for (unsigned i = 0; i < sizeof(periods)/sizeof(*periods); ++i) {
            begin(filters[k], k % 2 ? -1 : 1);
            uint32_t elapsed = 0, heartbeat = 127;
            for (unsigned j = 1; j <= 160; ++j) {
                uint32_t edge = j * periods[i];
                while (heartbeat < edge) {
                    sample(heartbeat - elapsed, 0);
                    elapsed = heartbeat;
                    heartbeat += 128;
                }
                sample(edge - elapsed, j <= 80 ? 1 : -1);
                if (heartbeat == edge) heartbeat += 128;
                elapsed = edge;
            }
            sample(1100000, 0);
            unsigned errors = report();
            assert(!errors && field(44) == 160 && out[9] == 3);
            assert(field(12) == 80 && field(16) == 80 && field(24) == 0);
            printf("close %5u reverse %5u period %5u: CW %d CCW %d peak %d net %+d errors %u\n",
                   filters[k].close_us, filters[k].reverse_us, (unsigned)periods[i],
                   field(12), field(16), field(20), field(24), errors);
        }
    }
}

int main(void)
{
    good_turns();
    boundaries();
    residual();
    delayed();
    speed_sweep();
    puts("PASS: both polarities, speed, turnaround, stop, residual, decoder parity");
    return 0;
}
