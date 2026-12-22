#include "knob_verify.h"
#include <string.h>

enum { IDLE, OUTBOUND, REVERSED, HOME };
enum {
    TARGET = 80, TOLERANCE = 4, HOME_RADIUS = 8, REVERSE_STEPS = 3,
    MAX_BACKTRACK = 2, MAX_TURN_US = 300000, STOP_US = 100000, HOLD_US = 1000000
};

static Contact decoder;
static struct {
    int sign;
    uint8_t phase;
    bool wrong_start;
    int32_t net, peak, residual_net;
    uint32_t first, crest, reverse, last, return_us;
    uint32_t changes, residual;
} v;

void knob_verify_begin(ContactParams params, uint8_t ba, uint32_t now, int sign)
{
    memset(&v, 0, sizeof(v));
    v.sign = sign;
    contact_init(&decoder, params, ba, now);
}

static bool near_home(int32_t position)
{
    return position >= -HOME_RADIUS && position <= HOME_RADIUS;
}

static void observe(uint8_t ba, uint32_t now)
{
    int steps = v.sign * contact_feed(&decoder, ba, now);
    if (!steps) return;
    uint32_t t = decoder.motion.last;
    if (v.phase == IDLE) {
        v.phase = OUTBOUND;
        v.wrong_start = steps < 0;
        v.first = v.crest = t;
    }
    // 回到起点附近并停稳后，正反向余步分别计入总数
    if (v.residual || (v.phase == HOME && near_home(v.net) && t - v.last >= STOP_US)) {
        v.residual += (uint32_t)(steps > 0 ? steps : -steps);
        v.residual_net += steps;
    }
    v.last = t;
    if (v.phase == OUTBOUND && steps < 0 && v.net == v.peak) v.reverse = t;
    v.net += steps;
    if (v.phase == OUTBOUND) {
        // 同一峰值保留首次到达时间
        if (v.net > v.peak) {
            v.peak = v.net;
            v.crest = t;
        } else if (v.peak > 0 && v.peak - v.net >= REVERSE_STEPS) {
            v.phase = REVERSED;
        }
    }
    if (v.phase == REVERSED && v.peak > HOME_RADIUS && near_home(v.net)) v.phase = HOME;
    if (v.phase >= REVERSED && !v.residual) v.return_us = t - v.reverse;
}

// 逐个处理已到期的边沿，避免正反步抵消。与当前采样同时到期的由 contact_feed 处理
static uint32_t overdue_by(uint32_t now)
{
    const ContactInput *in = &decoder.input;
    uint32_t delay = in->params.close_us + in->params.pulse_us;
    uint32_t late = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const ContactPin *p = &in->pin[i];
        if (!p->count && !p->pending) continue;
        uint32_t age = now - (p->count ? p->edge[p->head] : p->from);
        if (age > delay && age - delay > late) late = age - delay;
    }
    if (decoder.motion.pending) {
        uint32_t wait = in->params.reverse_us;
        uint32_t age = now - (decoder.motion.deadline - wait);
        if (age > wait && age - wait > late) late = age - wait;
    }
    return late;
}

void knob_verify_feed(uint8_t ba, uint32_t now)
{
    if (decoder.input.overflow) return;
    ba &= 3u;
    if (ba != decoder.input.raw) ++v.changes;
    uint32_t late;
    while ((late = overdue_by(now)) != 0) {
        observe(decoder.input.raw, now - late);
        if (decoder.input.overflow) return;
    }
    observe(ba, now);
}

static void put32(uint8_t *dest, uint32_t n)
{
    dest[0] = (uint8_t)n;
    dest[1] = (uint8_t)(n >> 8);
    dest[2] = (uint8_t)(n >> 16);
    dest[3] = (uint8_t)(n >> 24);
}

void knob_verify_report(uint8_t out[64], uint32_t now)
{
    const ContactInput *in = &decoder.input;
    uint32_t cw = v.sign > 0 ? decoder.motion.positive : decoder.motion.negative;
    uint32_t ccw = v.sign > 0 ? decoder.motion.negative : decoder.motion.positive;
    uint32_t quiet = v.phase == IDLE ? 0 : now - v.last;
    uint32_t turn = v.phase >= REVERSED ? v.reverse - v.crest : 0;
    // 顺时针总步数减去峰值，即峰值前后的反向误步之和
    uint32_t wrong = v.phase >= REVERSED ? cw - (uint32_t)v.peak : ccw;
    bool pending = decoder.motion.pending || in->pin[0].count || in->pin[1].count ||
                   in->pin[0].pending || in->pin[1].pending;
    unsigned errors = 0;
    if (v.phase != HOME) errors |= KNOB_VERIFY_INCOMPLETE;
    if (v.wrong_start) errors |= KNOB_VERIFY_WRONG_START;
    if (v.peak > TARGET + TOLERANCE || (v.phase >= REVERSED && v.peak < TARGET - TOLERANCE))
        errors |= KNOB_VERIFY_BAD_PEAK;
    if (v.phase >= REVERSED && (v.net < -TOLERANCE || v.net > TOLERANCE))
        errors |= KNOB_VERIFY_BAD_RETURN;
    if (quiet < HOLD_US || pending) errors |= KNOB_VERIFY_UNSETTLED;
    if (in->overflow) errors |= KNOB_VERIFY_OVERFLOW;
    if (in->invalid) errors |= KNOB_VERIFY_INVALID;
    if (wrong > MAX_BACKTRACK) errors |= KNOB_VERIFY_BACKTRACK;
    if (v.residual) errors |= KNOB_VERIFY_DRIFT;
    if (turn > MAX_TURN_US) errors |= KNOB_VERIFY_SLOW_TURN;

    out[8] = 1;
    out[9] = v.phase;
    out[10] = (uint8_t)errors;
    out[11] = (uint8_t)(errors >> 8);
    put32(out + 12, cw);
    put32(out + 16, ccw);
    put32(out + 20, (uint32_t)v.peak);
    put32(out + 24, (uint32_t)v.net);
    put32(out + 28, quiet / 1000);
    put32(out + 32, v.residual);
    put32(out + 36, in->invalid);
    put32(out + 40, wrong);
    put32(out + 44, v.changes);
    put32(out + 48, (v.crest - v.first) / 1000);
    put32(out + 52, v.return_us / 1000);
    put32(out + 56, turn / 1000);
    put32(out + 60, (uint32_t)v.residual_net);
}
