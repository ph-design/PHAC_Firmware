// Build with -I. and modules/encoder/{knobs,knob_store,knob_output,knob_verify,contact}.c.
#include "modules/encoder/knobs.h"
#include "modules/encoder/knob_store.h"
#include "modules/encoder/knob_output.h"
#include "modules/encoder/knob_verify.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { OK, FORMAT, RANGE, BUSY, LOW_QUALITY, WRITE_ERROR, GAP, TOO_SLOW };
enum { IDLE, CW, CCW, RESULT, FAILED, VERIFYING, VERIFIED };
enum { QUERY, BEGIN, NEXT, FINISH, CANCEL, BEGIN_SLOW, BEGIN_FAST, READ_SLOW,
       BEGIN_VERIFY, FINISH_VERIFY };
enum { SINGLE, SLOW, FAST };
enum { RECORD_SIZE = 44 };

static const KnobConfig defaults[2] = {
    {1, 0, 0, 0, 60, 4, 1, 60, 1000, 25, 0, 0},
    {2, 0, 0, 0, 60, 4, 2, 60, 1000, 25, 0, 0}
};
static uint8_t flash[2][256], reply[64], pins;
static unsigned writes, last_slot, write_limit;
static bool corrupt_write;
static uint32_t now;

void knob_slot_read(unsigned slot, void *data, unsigned size)
{
    assert(slot < 2 && size == RECORD_SIZE);
    memcpy(data, flash[slot], size);
}

bool knob_slot_write(unsigned slot, const void *data, unsigned size)
{
    assert(slot < 2 && size == RECORD_SIZE);
    writes++;
    last_slot = slot;
    memset(flash[slot], 0xff, sizeof(flash[slot]));
    memcpy(flash[slot], data, size < write_limit ? size : write_limit);
    if (corrupt_write) flash[slot][10] ^= 1;
    return size <= write_limit;
}

static void fresh(void)
{
    memset(flash, 0xff, sizeof(flash));
    write_limit = RECORD_SIZE;
    corrupt_write = false;
    writes = now = pins = 0;
    knobs_init(pins, now);
}

static void send_cmd(const uint8_t *request, uint16_t len, int status)
{
    memset(reply, 0xa5, sizeof(reply));
    knobs_command(request, len, reply, now);
    assert(reply[0] == (len ? request[0] : 0));
    assert(reply[1] == (len >= 2 ? request[1] : 0));
    assert(reply[2] == status && reply[3] == 1);
    if (reply[0] == KNOBS_CALIBRATE && status != FORMAT) {
        assert(reply[32] == 1 && !(reply[33] & ~3u));
        assert(reply[34] == 1 && reply[35] <= FAST);
    } else {
        for (int i = 36; i < 64; ++i) assert(!reply[i]);
    }
}

static void read_pair(const KnobConfig pair[2])
{
    uint8_t req[64] = {0x84, 17, 1};
    send_cmd(req, 64, OK);
    assert(!memcmp(reply + 4, pair, sizeof(defaults)));
}

static void save_pair(const KnobConfig pair[2], int status)
{
    uint8_t req[64] = {0x85, 254, 1};
    memcpy(req + 4, pair, sizeof(defaults));
    send_cmd(req, 64, status);
    if (status == OK) assert(!memcmp(reply + 4, pair, sizeof(defaults)));
}

static void calibration(uint8_t action, uint8_t axis, uint8_t turns, int status, int stage)
{
    uint8_t req[64] = {0x86, 1, 1, action, axis, turns};
    send_cmd(req, 64, status);
    assert(reply[4] == stage);
    assert(knobs_calibrating() == (stage == CW || stage == CCW));
}

static int32_t value32(unsigned offset)
{
    int32_t n;
    memcpy(&n, reply + offset, sizeof(n));
    return n;
}

static uint16_t value16(unsigned offset)
{
    uint16_t n;
    memcpy(&n, reply + offset, sizeof(n));
    return n;
}

static void diagnostics(int32_t cw, int32_t ccw, int32_t wrong_cw, int32_t wrong_ccw,
                        int32_t invalid_cw, int32_t invalid_ccw)
{
    assert(!reply[33]);
    assert(value32(36) == cw && value32(40) == ccw);
    assert(value32(44) == wrong_cw && value32(48) == wrong_ccw);
    assert(value32(52) == invalid_cw && value32(56) == invalid_ccw);
}

static void protocol(void)
{
    fresh();
    read_pair(defaults);
    save_pair(defaults, OK);
    uint8_t bad[65] = {0x85, 1, 1};
    for (uint16_t n = 0; n < 64; ++n) send_cmd(bad, n, FORMAT);
    send_cmd(bad, 65, FORMAT);
    for (int i = 0; i < 4; ++i) {
        uint8_t old = bad[i];
        bad[i] = i == 1 ? 0 : 0xfe;
        send_cmd(bad, 64, FORMAT);
        bad[i] = old;
    }
    // One invalid field on either axis rejects the whole update.
    const uint8_t invalid[][3] = {
        {0,6,0}, {1,2,0}, {2,3,0}, {2,0x74,0}, {3,1,0}, {3,255,0},
        {4,0,0}, {4,121,0}, {5,0,0}, {5,21,0}, {6,3,0}, {7,0,0}, {7,128,0},
        {8,0xa9,0x61}, {10,0xf5,1}, {12,0xb9,0x88}, {14,1,0}
    };
    for (int axis = 0; axis < 2; ++axis) {
        for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
            KnobConfig pair[2];
            memcpy(pair, defaults, sizeof(pair));
            pair[1-axis].mouse_gain = 11;
            uint8_t *p = (uint8_t *)&pair[axis] + invalid[i][0];
            p[0] = invalid[i][1];
            if (invalid[i][0] >= 8) p[1] = invalid[i][2];
            save_pair(pair, RANGE);
            assert(!memcmp(reply + 4, defaults, sizeof(defaults)));
        }
    }
    read_pair(defaults);
    assert(writes == 0);
    const KnobConfig limits[2] = {
        {0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0},
        {5, 1, 4, 0x73, 120, 20, 2, 127, 25000, 500, 35000, 0}
    };
    save_pair(limits, OK);
    save_pair(limits, OK);
    assert(writes == 1);
    read_pair(limits);
}

static void storage(void)
{
    fresh();
    KnobConfig pair[2];
    memcpy(pair, defaults, sizeof(pair));
    pair[0].mouse_gain = 17;
    save_pair(pair, OK);
    unsigned first = last_slot;
    // Power loss after erase or any incomplete prefix of the new record.
    for (write_limit = 0; write_limit < RECORD_SIZE; ++write_limit) {
        save_pair(defaults, WRITE_ERROR);
        assert(first != last_slot);
        read_pair(pair);
        knobs_init(0, 0);
        read_pair(pair);
    }
    corrupt_write = true;
    save_pair(defaults, WRITE_ERROR);
    read_pair(pair);
    corrupt_write = false;
    knobs_init(0, 0);
    read_pair(pair);
    KnobConfig alternate[2];
    memcpy(alternate, defaults, sizeof(alternate));
    alternate[1].divider = 7;
    save_pair(alternate, OK);
    assert(first != last_slot);
    knobs_init(0, 0);
    read_pair(alternate);
    save_pair(pair, OK);
    assert(first == last_slot);
    knobs_init(0, 0);
    read_pair(pair);
    // Corrupt the newest copy, then both copies.
    flash[first][12] ^= 4;
    knobs_init(0, 0);
    read_pair(alternate);
    flash[first ^ 1][0] ^= 1;
    knobs_init(0, 0);
    read_pair(defaults);
}

static void session_errors(void)
{
    fresh();
    calibration(QUERY, 0, 0, OK, IDLE);
    calibration(BEGIN, 2, 1, RANGE, IDLE);
    calibration(BEGIN, 0, 0, RANGE, IDLE);
    calibration(BEGIN, 0, 11, RANGE, IDLE);
    calibration(0xff, 0, 3, RANGE, IDLE);
    calibration(BEGIN, 1, 10, OK, CW);
    calibration(BEGIN, 0, 3, BUSY, CW);
    calibration(NEXT, 0, 10, RANGE, CW);
    calibration(NEXT, 1, 3, RANGE, CW);
    calibration(FINISH, 1, 10, BUSY, CW);
    save_pair(defaults, BUSY);
    read_pair(defaults);
    calibration(NEXT, 1, 10, OK, CCW);
    calibration(NEXT, 1, 10, BUSY, CCW);
    calibration(CANCEL, 0, 0, OK, IDLE);
    calibration(BEGIN, 0, 3, OK, CW);
    calibration(NEXT, 0, 3, OK, CCW);
    calibration(FINISH, 0, 3, LOW_QUALITY, FAILED);
    assert(reply[7] == 0);
    calibration(BEGIN, 0, 3, OK, CW);
    knobs_gap(15, 500);
    calibration(QUERY, 0, 0, GAP, FAILED);
    calibration(NEXT, 0, 3, GAP, FAILED);
    calibration(CANCEL, 0, 0, OK, IDLE);

    now = UINT32_MAX - 500;
    calibration(BEGIN, 0, 3, OK, CW);
    now += 14999999;
    calibration(QUERY, 0, 0, OK, CW); // refresh across wrap
    now += 14999999;
    knobs_poll(now);
    assert(knobs_calibrating());
    knobs_poll(++now);
    assert(!knobs_calibrating());
    calibration(QUERY, 0, 0, GAP, FAILED);
    read_pair(defaults);
    assert(writes == 0);
}

// Start and finish at BA=00. The two encoders have opposite raw polarity.
static void turn(unsigned axis, int sign, unsigned cycles, bool gamepad)
{
    const uint8_t seq[4] = {0,2,3,1};
    unsigned shift = axis ? 0 : 2;
    unsigned next = (axis ? -sign : sign) > 0 ? 1 : 3;
    for (unsigned i = 1; i <= cycles * 4; ++i) {
        pins = (uint8_t)((pins & ~(3u << shift)) | ((unsigned)seq[i * next % 4] << shift));
        now += 12500;
        knobs_sample(pins, now, gamepad);
    }
    now += 60000;
    knobs_sample(pins, now, gamepad);
    knob_output_tick();
}

static void calibrate_both(void)
{
    fresh();
    for (uint8_t axis = 0; axis < 2; ++axis) {
        calibration(BEGIN, axis, 3, OK, CW);
        turn(axis ^ 1u, 1, 1, false); // other knob is ignored and muted
        turn(axis, 1, 60, false);
        int8_t mouse[4];
        assert(!knob_mouse_peek(mouse));
        calibration(QUERY, 0, 0, OK, CW);
        assert(reply[5] == axis && reply[6] == 3);
        assert(value32(8) == 240 && value32(12) == 0);
        diagnostics(240,0,0,0,0,0);
        calibration(NEXT, axis, 3, OK, CCW);
        diagnostics(240,0,0,0,0,0);
        turn(axis, -1, 60, false);
        calibration(FINISH, axis, 3, OK, RESULT);
        assert(reply[35] == SINGLE && value16(60) == 2987 && value16(62) == 2987);
        assert(value32(8) == 240 && value32(12) == 240);
        assert(value32(16) == 240 && value32(20) == -240);
        assert(reply[7] == 100 && !reply[30] && !reply[31]);
        const uint8_t params[] = {0,0,25,0,0,0};
        assert(!memcmp(reply + 24, params, sizeof(params)));
        diagnostics(240,-240,0,0,0,0);
        calibration(QUERY, 0, 0, OK, RESULT);
        diagnostics(240,-240,0,0,0,0);
        read_pair(defaults); // proposals require a separate explicit SAVE
    }
    assert(writes == 0);
}

static void sample(uint8_t axis, unsigned ba, unsigned elapsed)
{
    pins = (uint8_t)(axis ? ba : ba << 2);
    now += elapsed;
    knobs_sample(pins, now, false);
}

// One revolution, with optional contact chatter on every opening. Neither
// the 250 ms lead-in nor the rest after the turn belongs to its duration.
static void timed_pass(uint8_t axis, int sign, unsigned period, bool noisy)
{
    const uint8_t seq[] = {0,2,3,1};
    unsigned next = (axis ? -sign : sign) > 0 ? 1 : 3;
    unsigned prev = 0, offset = 0;
    sample(axis, 0, 250000);
    for (unsigned i = 1; i <= 80; ++i) {
        unsigned ba = seq[i * next % 4];
        sample(axis, ba, period - offset);
        offset = 0;
        if (noisy && ba > prev) {
            sample(axis, prev, 2600);
            sample(axis, ba, 600);
            offset = 3200;
        }
        prev = ba;
    }
    sample(axis, 0, 60000);
}

static void two_speeds(void)
{
    for (uint8_t axis = 0; axis < 2; ++axis) {
        fresh();
        now = UINT32_MAX - 600000;
        knobs_init(0, now);
        calibration(BEGIN_FAST, axis, 1, BUSY, IDLE);
        calibration(READ_SLOW, 0, 0, BUSY, IDLE);
        calibration(BEGIN_SLOW, axis, 1, OK, CW);
        assert(reply[35] == SLOW && !value32(60));
        calibration(BEGIN_FAST, axis, 1, BUSY, CW);
        timed_pass(axis, 1, 12500, false);
        calibration(QUERY, 0, 0, OK, CW);
        assert(value16(60) == 987 && !value16(62)); // 79 intervals, across wrap
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 12500, false);
        calibration(FINISH, axis, 1, OK, RESULT);
        assert(reply[35] == SLOW && !value16(24) && !value16(28));
        assert(value16(60) == 987 && value16(62) == 987);
        diagnostics(80,-80,0,0,0,0);
        calibration(READ_SLOW, 0, 0, BUSY, RESULT);
        calibration(BEGIN_FAST, axis ^ 1, 1, RANGE, RESULT);
        calibration(BEGIN_FAST, axis, 2, RANGE, RESULT);

        // One direction only 79 us over the boundary. Truncating to ms
        // before comparing would not distinguish it from the valid case.
        for (unsigned late = 0; late < 2; ++late) {
            calibration(BEGIN_FAST, axis, 1, OK, CW);
            assert(reply[35] == FAST && !value32(60));
            timed_pass(axis, 1, late == 0 ? 10001 : 10000, false);
            calibration(NEXT, axis, 1, OK, CCW);
            timed_pass(axis, -1, late == 1 ? 10001 : 10000, false);
            calibration(FINISH, axis, 1, TOO_SLOW, FAILED);
            assert(!reply[7] && value16(60) == 790 && value16(62) == 790);
            diagnostics(80,-80,0,0,0,0);
            calibration(QUERY, 0, 0, TOO_SLOW, FAILED);
            calibration(READ_SLOW, 0, 0, BUSY, FAILED);
        }
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        knobs_gap(pins, now);
        calibration(QUERY, 0, 0, GAP, FAILED);
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        timed_pass(axis, 1, 10000, false);
        calibration(NEXT, axis, 1, OK, CCW);
        calibration(FINISH, axis, 1, LOW_QUALITY, FAILED);

        // Exactly 80% qualifies. Chatter rules out the slow-only winner.
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        timed_pass(axis, 1, 10000, true);
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 10000, true);
        calibration(FINISH, axis, 1, OK, RESULT);
        assert(reply[35] == FAST && value16(60) == 790 && value16(62) == 790);
        assert(reply[7] == 100 && value32(16) == 80 && value32(20) == -80);
        assert(value32(8) == 160 && value32(12) == 160 && value16(30) == 0);
        assert(!value16(24) && value16(26) == 25 && value16(28) == 10000);
        diagnostics(80,-80,40,40,0,0);
        uint8_t fast[64];
        memcpy(fast, reply, sizeof(fast));
        calibration(READ_SLOW, 0, 0, OK, RESULT);
        assert(reply[35] == SLOW && value16(60) == 987 && value16(62) == 987);
        assert(value32(8) == 80 && value32(12) == 80);
        assert(!memcmp(reply + 16, fast + 16, 16));
        diagnostics(80,-80,0,0,0,0);
        calibration(QUERY, 0, 0, OK, RESULT);
        assert(!memcmp(reply, fast, sizeof(fast)));

        // Retrying after success can reselect the original, faster candidate.
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        timed_pass(axis, 1, 5000, false);
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 5000, false);
        calibration(FINISH, axis, 1, OK, RESULT);
        assert(!value16(24) && !value16(28));
        calibration(READ_SLOW, 0, 0, OK, RESULT);
        assert(!value16(24) && !value16(28));

        // Noise only at low speed must still disqualify the fast-only winner.
        calibration(BEGIN_SLOW, axis, 1, OK, CW);
        timed_pass(axis, 1, 12500, true);
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 12500, true);
        calibration(FINISH, axis, 1, OK, RESULT);
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        timed_pass(axis, 1, 5000, false);
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 5000, false);
        calibration(FINISH, axis, 1, OK, RESULT);
        assert(!value16(24) && value16(28) == 10000);
        diagnostics(80,-80,0,0,0,0);
        calibration(READ_SLOW, 0, 0, OK, RESULT);
        assert(!value16(24) && value16(28) == 10000);
        diagnostics(80,-80,40,40,0,0);
        read_pair(defaults);
        assert(!writes);
        KnobConfig pair[2];
        memcpy(pair, defaults, sizeof(pair));
        pair[axis].close_us += 250;
        save_pair(pair, OK);
        calibration(READ_SLOW, 0, 0, BUSY, IDLE);
        calibration(BEGIN_FAST, axis, 1, BUSY, IDLE);
    }

    fresh();
    calibration(BEGIN_SLOW, 0, 1, OK, CW);
    sample(0, 2, 1000);
    for (unsigned i = 0; i < 6; ++i) {
        sample(0, i & 1 ? 2 : 3, 12000000);
        calibration(QUERY, 0, 0, OK, CW);
    }
    assert(value16(60) == UINT16_MAX && !value16(62));
    calibration(NEXT, 0, 1, OK, CCW);
    calibration(FINISH, 0, 1, LOW_QUALITY, FAILED);
    calibration(BEGIN_FAST, 0, 1, BUSY, FAILED);
    calibration(CANCEL, 0, 0, OK, IDLE);
    assert(reply[35] == SINGLE && !value32(60) && !writes);
}

static void owned_request(uint32_t owner, uint8_t action, uint8_t axis, uint8_t turns,
                          const ContactParams *params, int status)
{
    static uint8_t token;
    if (!++token) ++token;
    uint8_t req[64] = {KNOBS_CALIBRATE, token, 1, action, axis, turns};
    if (params) memcpy(req + 8, params, sizeof(*params));
    memcpy(req + 16, &owner, 4);
    knobs_command(req, sizeof(req), reply, now);
    assert(reply[0] == KNOBS_CALIBRATE && reply[1] == token && reply[2] == status && reply[3] == 1);
}

static void session_ownership(void)
{
    const uint32_t a = 0x11223344, b = 0x21223344;
    fresh();
    for (unsigned legacy = 0; legacy <= 1; ++legacy) {
        uint32_t owner = legacy ? 0 : a;
        owned_request(owner, BEGIN_SLOW, 0, 3, NULL, OK);
        now += 14000000;
        owned_request(owner, QUERY, 1, 5, NULL, RANGE);
        owned_request(owner, CANCEL, 1, 5, NULL, RANGE);
        owned_request(b, QUERY, 0, 3, NULL, BUSY);
        owned_request(b, CANCEL, 0, 3, NULL, BUSY);
        owned_request(b, NEXT, 0, 3, NULL, BUSY);
        owned_request(b, BEGIN_SLOW, 0, 3, NULL, BUSY);
        if (!legacy) {
            owned_request(0, QUERY, 0, 0, NULL, BUSY);
            owned_request(0, CANCEL, 0, 0, NULL, BUSY);
            owned_request(owner, CANCEL, 0, 0, NULL, RANGE);
        }
        assert(knobs_calibrating());
        now += 2000000;
        knobs_poll(now);
        assert(!knobs_calibrating()); // failed foreign queries did not prolong the lease
        owned_request(owner, QUERY, 0, 3, NULL, GAP);
    }
    owned_request(a, BEGIN, 0, 1, NULL, OK);
    owned_request(a, CANCEL, 0, 1, NULL, OK);
    assert(!knobs_calibrating() && !writes);
}

// Reproduce a 100-point calibration that selects a long gap, then apply
// that recommendation to a clean, uneven three-turn gesture at 56 RPM.
static void profile_edge(uint8_t ba, unsigned dt)
{
    assert(!(dt & 7u));
    uint32_t end = now + dt;
    for (uint32_t t = (now / 128 + 1) * 128 - 1; t < end; t += 128)
        knobs_sample(pins, t, false);
    sample(0, ba, dt);
}

static void profile_turn(int dir, unsigned count, unsigned first, unsigned other)
{
    const uint8_t seq[] = {0,2,3,1};
    for (unsigned i = 1; i <= count; ++i)
        profile_edge(seq[(dir > 0 ? i : 3*i) % 4], i % 4 == 1 ? first : other);
}

static void asymmetric_profile(void)
{
    fresh();
    const uint32_t a = 0x11223344, b = 0x21223344;
    for (unsigned speed = 0; speed < 2; ++speed) {
        unsigned period = speed ? 12504 : 20000;
        if (speed) owned_request(b, BEGIN_FAST, 0, 3, NULL, BUSY);
        owned_request(a, speed ? BEGIN_FAST : BEGIN_SLOW, 0, 3, NULL, OK);
        for (unsigned pass = 0; pass < 2; ++pass) {
            profile_edge(2,40000);
            profile_edge(0,15000);
            profile_edge(0,250000);
            profile_turn(pass ? -1 : 1,240,period,period);
            profile_edge(0,60000);
            owned_request(a, pass ? FINISH : NEXT, 0, 3, NULL, OK);
        }
        assert(reply[4] == RESULT && reply[7] == 100);
        assert(value32(16) == 240 && value32(20) == -240 && !value16(30));
    }
    owned_request(b, READ_SLOW, 0, 3, NULL, BUSY);
    owned_request(a, READ_SLOW, 0, 3, NULL, OK);
    ContactParams p;
    memcpy(&p,reply + 24,sizeof(p));
    assert(p.close_us == 18000 && p.pulse_us == 25 && p.reverse_us == 0);
    owned_request(b, BEGIN_VERIFY, 0, 3, &p, BUSY);
    owned_request(a, BEGIN_VERIFY, 0, 3, &p, OK);
    profile_turn(1,80,12504,12504);
    owned_request(b, QUERY, 0, 3, &p, BUSY);
    owned_request(b, FINISH_VERIFY, 0, 3, &p, BUSY);
    owned_request(a, QUERY, 0, 3, &p, OK);
    profile_turn(-1,80,12504,12504);
    profile_edge(0,1100000);
    owned_request(a, FINISH_VERIFY, 0, 3, &p, OK);
    assert(reply[4] == VERIFIED && !value16(10) && !writes);
    // New client may replace an inactive session without stealing an active one.
    owned_request(b, BEGIN_SLOW, 0, 3, NULL, OK);
    owned_request(a, CANCEL, 0, 3, NULL, BUSY);
    owned_request(b, CANCEL, 0, 3, NULL, OK);
    KnobConfig pair[2];
    memcpy(pair,defaults,sizeof(pair));
    pair[0].close_us = p.close_us;
    pair[0].pulse_us = p.pulse_us;
    pair[0].reverse_us = p.reverse_us;
    save_pair(pair,OK);
    calibration(BEGIN,0,3,OK,CW);
    profile_turn(1,240,28000,8504);
    calibration(NEXT,0,3,OK,CCW);
    diagnostics(240,0,0,0,0,0);
    profile_turn(-1,240,28000,8504);
    calibration(FINISH,0,3,OK,RESULT);
    diagnostics(240,-240,0,0,0,0);
}

static void verify_request(uint8_t action, uint8_t axis, const uint8_t params[6], int status)
{
    uint8_t req[64] = {0x86, 31, 1, action, axis, 1};
    memcpy(req + 8, params, 6);
    knobs_command(req, sizeof(req), reply, now);
    assert(reply[0] == KNOBS_CALIBRATE && reply[1] == 31 && reply[2] == status && reply[3] == 1);
    if (status != OK) return;
    assert(reply[4] == (action == FINISH_VERIFY ? VERIFIED : VERIFYING));
    assert(knobs_calibrating() == (action != FINISH_VERIFY));
    assert(reply[5] == axis && reply[6] == 1 && reply[8] == 1);
}

static void prepare_joint(uint8_t axis, uint8_t params[6])
{
    calibration(BEGIN_SLOW, axis, 1, OK, CW);
    timed_pass(axis, 1, 12500, true);
    calibration(NEXT, axis, 1, OK, CCW);
    timed_pass(axis, -1, 12500, true);
    calibration(FINISH, axis, 1, OK, RESULT);
    verify_request(BEGIN_VERIFY, axis, params, BUSY);
    calibration(BEGIN_FAST, axis, 1, OK, CW);
    timed_pass(axis, 1, 5000, false);
    calibration(NEXT, axis, 1, OK, CCW);
    timed_pass(axis, -1, 5000, false);
    calibration(FINISH, axis, 1, OK, RESULT);
    assert(!value16(24) && value16(26) == 25 && value16(28) == 10000);
    memcpy(params, reply + 24, 6);
}

static void verification(void)
{
    for (uint8_t axis = 0; axis < 2; ++axis) {
        fresh();
        uint8_t params[6] = {0};
        verify_request(BEGIN_VERIFY, axis, params, BUSY);
        prepare_joint(axis, params);
        verify_request(FINISH_VERIFY, axis, params, BUSY);
        verify_request(BEGIN_VERIFY, axis ^ 1, params, RANGE);
        uint8_t stale[6] = {0};
        verify_request(BEGIN_VERIFY, axis, stale, RANGE);
        assert(!knobs_calibrating());
        verify_request(BEGIN_VERIFY, axis, params, OK);
        verify_request(BEGIN_VERIFY, axis, params, BUSY);
        verify_request(BEGIN_FAST, axis, params, BUSY);
        save_pair(defaults, BUSY);
        turn(axis, -1, 1, false);
        verify_request(FINISH_VERIFY, axis, stale, RANGE);
        assert(knobs_calibrating());
        verify_request(FINISH_VERIFY, axis, params, OK);
        assert((value16(10) & KNOB_VERIFY_WRONG_START) && (value16(10) & KNOB_VERIFY_INCOMPLETE));
        calibration(QUERY, 0, 0, OK, RESULT);
        assert(!memcmp(reply + 24, params, 6));

        // Retry using the recommendation, not the saved gap. This same
        // noisy outbound path produces 40 wrong steps with the saved filter.
        verify_request(BEGIN_VERIFY, axis, params, OK);
        assert(reply[9] == 0 && !value32(44));
        turn(axis ^ 1u, 1, 1, false);
        timed_pass(axis, 1, 12500, true);
        verify_request(QUERY, axis, params, OK);
        assert(reply[9] == 1 && value32(12) == 80 && !value32(16));
        assert(value32(20) == 80 && value32(24) == 80 && value32(44) == 160);
        turn(axis, -1, 20, false);
        verify_request(QUERY, axis, params, OK);
        assert(reply[9] == 3 && value16(10) == KNOB_VERIFY_UNSETTLED);
        int8_t mouse[4];
        assert(!knob_mouse_peek(mouse));
        sample(axis, 0, 1000000);
        verify_request(FINISH_VERIFY, axis, params, OK);
        assert(reply[9] == 3 && !value16(10));
        assert(value32(12) == 80 && value32(16) == 80 && value32(20) == 80 && !value32(24));
        assert(value32(28) >= 1000 && !value32(32) && !value32(36) && !value32(40));
        assert(value32(44) == 240 && value32(48) == 987 && value32(52) == 987);
        assert(value32(56) == 72 && !value32(60));
        calibration(READ_SLOW, 0, 0, OK, RESULT);
        diagnostics(80,-80,40,40,0,0);
        read_pair(defaults);
        assert(!writes);

        // Missing the heartbeat terminates verification and invalidates
        // the interrupted joint result. The slow capture remains reusable.
        verify_request(BEGIN_VERIFY, axis, params, OK);
        now += 14999999;
        verify_request(QUERY, axis, params, OK);
        now += 15000000;
        knobs_poll(now);
        assert(!knobs_calibrating());
        verify_request(FINISH_VERIFY, axis, params, GAP);
        calibration(QUERY, 0, 0, GAP, FAILED);
        assert(!reply[7] && !value32(16));
        calibration(BEGIN_FAST, axis, 1, OK, CW);
        timed_pass(axis, 1, 5000, false);
        calibration(NEXT, axis, 1, OK, CCW);
        timed_pass(axis, -1, 5000, false);
        calibration(FINISH, axis, 1, OK, RESULT);
        verify_request(BEGIN_VERIFY, axis, params, OK);
        calibration(CANCEL, 0, 0, OK, IDLE);
        verify_request(BEGIN_VERIFY, axis, params, BUSY);
        read_pair(defaults);
        assert(!writes);
    }
}

static void saved_diagnostics(void)
{
    for (uint8_t axis = 0; axis < 2; ++axis) {
        fresh();
        KnobConfig pair[2];
        memcpy(pair, defaults, sizeof(pair));
        pair[axis].close_us = 5000;
        pair[axis].pulse_us = 100;
        pair[axis].reverse_us = 25000;
        pair[axis].invert = 1; // diagnostic signs ignore output inversion
        save_pair(pair, OK);
        now = UINT32_MAX - 30000;
        knobs_init(0, now);
        unsigned cw = axis ? 1 : 2, ccw = 3 - cw;
        calibration(BEGIN, axis, 1, OK, CW);
        diagnostics(0,0,0,0,0,0);
        sample(axis, 3, 12500);
        sample(axis, 0, 12500);
        sample(axis, cw, 12500);
        sample(axis, cw, 1500); // past the default delay, before the saved delay
        calibration(QUERY, 0, 0, OK, CW);
        diagnostics(0,0,0,0,2,0);
        sample(axis, cw, 3600);
        calibration(QUERY, 0, 0, OK, CW);
        diagnostics(1,0,0,0,2,0);
        sample(axis, 3, 7400);
        sample(axis, ccw, 12500);
        sample(axis, 3, 12500); // pending reversal still inside the filter
        calibration(QUERY, 0, 0, OK, CW);
        diagnostics(3,0,0,0,2,0);
        calibration(NEXT, axis, 1, OK, CCW);
        diagnostics(2,0,1,0,2,0);
        sample(axis, 0, 12500);
        sample(axis, ccw, 12500);
        sample(axis, 3, 12500);
        sample(axis, cw, 12500);
        sample(axis, 3, 12500);
        calibration(QUERY, 0, 0, OK, CCW);
        diagnostics(2,-3,1,0,2,1);
        calibration(FINISH, axis, 1, LOW_QUALITY, FAILED);
        diagnostics(2,-2,1,1,2,1);
        assert(!reply[7] && !value32(16) && !value32(20));
        calibration(QUERY, 0, 0, LOW_QUALITY, FAILED);
        diagnostics(2,-2,1,1,2,1);
        calibration(CANCEL, 0, 0, OK, IDLE);
        diagnostics(0,0,0,0,0,0);
        assert(writes == 1);
    }

    fresh();
    calibration(BEGIN, 1, 1, OK, CW);
    turn(1, 1, 1, false);
    sample(1, 1, 12500);
    knobs_gap(3, 0); // never extrapolate the last edge across a missing sample
    calibration(QUERY, 0, 0, GAP, FAILED);
    diagnostics(4,0,0,0,0,0);
}

static void mapped_output(void)
{
    fresh();
    const KnobConfig pair[2] = {
        {2, 0, 0, 0, 12, 4, 2, 9, 1000, 25, 0, 0},
        {5, 1, 4, 5, 60, 4, 1, 6, 1000, 25, 0, 0}
    };
    save_pair(pair, OK);
    knobs_init(0, 0);
    read_pair(pair);
    turn(0, 1, 1, false);
    turn(1, 1, 1, false);
    int8_t mouse[4];
    assert(knob_mouse_peek(mouse));
    assert(mouse[0] == 0 && mouse[1] == 8 && mouse[2] == 0 && mouse[3] == 0);
    knob_mouse_sent(mouse);
    uint8_t keys[6] = {8};
    assert(knob_keyboard_merge(keys) && keys[0] == 8 && keys[1] == 5);
    knob_keyboard_sent();
    for (int i = 0; i < 8; ++i) knob_output_tick();
    memset(keys, 0, sizeof(keys));
    keys[0] = 8;
    assert(knob_keyboard_merge(keys) && keys[0] == 8 && !keys[1]);
    knob_keyboard_sent();
    turn(1, -1, 1, false);
    assert(knob_keyboard_merge(keys) && keys[1] == 4);
    knob_keyboard_sent();
    int8_t pending[4];
    assert(knob_mouse_peek(pending) && pending[1] == 7);
    knobs_gap(pins, now);
    assert(knob_mouse_peek(mouse) && !memcmp(mouse,pending,sizeof(mouse)));
    knob_output_reset(); // explicit mode change
    turn(0, 1, 1, true);
    turn(1, 1, 1, true);
    int8_t x, y;
    knob_gamepad_axes(&x, &y);
    assert(x == -24 && y == 36);
    knob_gamepad_sent(x,y);
    knobs_gap(pins,0);
    knob_gamepad_axes(&x,&y);
    assert(x == -24 && y == 36);
    assert(writes == 1);
}

static void gamepad_reversal(void)
{
    fresh();
    KnobConfig pair[2];
    memcpy(pair,defaults,sizeof(pair));
    pair[0].gamepad_gain = 100;
    pair[0].reverse_us = 10000;
    save_pair(pair,OK);
    for (now = 1; now <= 22000; ++now) {
        bool edge = now == 5000 || now == 10000 || now == 15000;
        if (edge) pins = now == 5000 ? 8 : now == 10000 ? 0 : 4;
        if (edge || now % 128 == 127) knobs_sample(pins,now,true);
        if (now % 1000) continue;
        int8_t x,y;
        knob_gamepad_axes(&x,&y);
        // Reverse confirmation releases two steps together at t=17 ms.
        // A rejected transfer plus DMA restart must not skip either step.
        int want = now < 7000 ? 0 : now < 17000 ? 100 : now < 19000 ? -27 : -100;
        assert(x == want && !y);
        if (now == 17000) knobs_gap(pins,now);
        else knob_gamepad_sent(x,y);
    }
}

int main(void)
{
    protocol();
    storage();
    session_errors();
    session_ownership();
    calibrate_both();
    saved_diagnostics();
    two_speeds();
    asymmetric_profile();
    verification();
    mapped_output();
    gamepad_reversal();
    puts("PASS: Raw HID, configuration bounds, flash faults, calibration, reversal verification and mapped HID");
    return 0;
}
