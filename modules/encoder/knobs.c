#include "knobs.h"
#include "contact.h"
#include "knob_output.h"
#include "knob_store.h"
#include "knob_verify.h"
#include <string.h>

enum { OK, FORMAT, RANGE, BUSY, LOW_QUALITY, WRITE_ERROR, GAP, TOO_SLOW };
enum { IDLE, CLOCKWISE, COUNTERCLOCKWISE, RESULT, FAILED, VERIFYING, VERIFIED };
enum { QUERY, BEGIN, NEXT, FINISH, CANCEL, BEGIN_SLOW, BEGIN_FAST, READ_SLOW,
       BEGIN_VERIFY, FINISH_VERIFY };
enum { SINGLE, SLOW, FAST };
enum { VERSION = 1, HEARTBEAT_US = 15000000 };

static KnobConfig config[2];
static Contact decoder[2];
static ContactCal calibration;
static ContactScores slow_scores;
static uint32_t last_sample, last_eval;
static uint8_t pins;

typedef struct {
    uint8_t stage, axis, turns, error;
    uint32_t changes[2], heartbeat, owner;
    ContactResult result;
    int32_t net[2];
    uint32_t wrong[2], invalid[2];
    uint32_t first_edge, duration_us[2];
    uint8_t overflow, speed;
} Session;
static Session session, slow_session;
static bool verifying;

static void clear_calibration(void)
{
    session = (Session){0};
    slow_session = (Session){0};
    verifying = false;
}

static bool joint_ready(void)
{
    return session.speed == FAST && session.stage == RESULT;
}

static uint8_t level(uint8_t sample, unsigned axis)
{
    return axis ? (sample & 3) : ((sample >> 2) & 3);
}

// 按接线校正旋转方向，用户反转设置仅在输出时生效
static int polarity(unsigned axis) { return axis ? -1 : 1; }

static void reset_decoders(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        const KnobConfig *cfg = &config[i];
        ContactParams p = {cfg->close_us, cfg->pulse_us, cfg->reverse_us};
        contact_init(&decoder[i], p, level(pins, i), last_sample);
    }
}

static void reset_output(void)
{
    knob_output_discard();
    reset_decoders();
}

void knobs_init(uint8_t sample, uint32_t now)
{
    clear_calibration();
    knob_store_load(config);
    pins = sample;
    last_sample = now;
    knob_output_reset();
    reset_decoders();
}

bool knobs_calibrating(void)
{
    return verifying || session.stage == CLOCKWISE || session.stage == COUNTERCLOCKWISE;
}

// 校准期间复用输出解码器，独立统计已保存参数的结果
static void snapshot_pass(bool drain)
{
    unsigned pass = session.stage - CLOCKWISE;
    Contact *d = &decoder[session.axis];
    if (drain && !d->input.overflow) {
        const ContactParams *p = &d->input.params;
        uint32_t end = last_sample + p->close_us + p->pulse_us + p->reverse_us;
        contact_feed(d, d->input.raw, end);
    }
    bool positive_cw = polarity(session.axis) > 0;
    uint32_t cw = positive_cw ? d->motion.positive : d->motion.negative;
    uint32_t ccw = positive_cw ? d->motion.negative : d->motion.positive;
    session.net[pass] = (int32_t)cw - (int32_t)ccw;
    session.wrong[pass] = pass ? cw : ccw;
    session.invalid[pass] = d->input.invalid;
    if (d->input.overflow) session.overflow |= (uint8_t)(1u << pass);
}

static void fail_capture(void)
{
    if (!verifying) snapshot_pass(false);
    verifying = false;
    session.result = (ContactResult){0};
    session.stage = FAILED;
    session.error = GAP;
    reset_output();
}

void knobs_gap(uint8_t sample, uint32_t now)
{
    pins = sample;
    last_sample = now;
    if (knobs_calibrating()) fail_capture();
    // 采样中断仅重置输入状态，保留手柄坐标和待发报告
    else reset_decoders();
}

void knobs_poll(uint32_t now)
{
    if (knobs_calibrating() && now - session.heartbeat >= HEARTBEAT_US)
        fail_capture();
}

void knobs_sample(uint8_t sample, uint32_t now, bool gamepad)
{
    uint8_t changed = pins ^ sample;
    pins = sample;
    last_sample = now;
    if (verifying) {
        knob_verify_feed(level(sample, session.axis), now);
        return;
    }
    if (knobs_calibrating()) {
        bool edge = level(changed, session.axis) != 0;
        if (edge) {
            unsigned pass = session.stage - CLOCKWISE;
            if (!session.changes[pass]++) session.first_edge = now;
            session.duration_us[pass] = now - session.first_edge;
        }
        if (edge || now - last_eval >= 500) {
            uint8_t ba = level(sample, session.axis);
            contact_cal_feed(&calibration, ba, now);
            Contact *d = &decoder[session.axis];
            if (!d->input.overflow) contact_feed(d, ba, now);
            last_eval = now;
        }
        return;
    }
    for (unsigned i = 0; i < 2; ++i) {
        int n = contact_feed(&decoder[i], level(sample, i), now);
        if (decoder[i].input.overflow) {
            // 边沿队列溢出后以当前电平重新同步
            ContactParams p = decoder[i].input.params;
            contact_init(&decoder[i], p, level(sample, i), now);
            continue;
        }
        if (n) knob_output_step(&config[i], i, polarity(i) * n, gamepad);
    }
}

static uint8_t finish_calibration(void)
{
    ContactResult paired;
    bool fast = session.speed == FAST;
    if (!contact_cal_finish_pair(&calibration, last_sample, &session.result,
                                 session.speed == SINGLE ? NULL : &slow_scores,
                                 fast ? &paired : NULL)) return LOW_QUALITY;
    if (session.speed == SLOW) {
        slow_session = session;
        slow_session.stage = RESULT;
    } else if (fast) {
        for (unsigned i = 0; i < 2; ++i) {
            if (5ull * session.duration_us[i] > 4ull * slow_session.duration_us[i]) {
                session.result = (ContactResult){0};
                return TOO_SLOW;
            }
        }
        slow_session.result = paired;
    }
    return OK;
}

static uint8_t calibrate(uint8_t action, uint8_t axis, uint8_t turns, uint32_t owner, uint32_t now)
{
    if (action == QUERY) {
        session.heartbeat = now;
        return session.error;
    }
    if (action == CANCEL) {
        if (knobs_calibrating()) reset_output();
        clear_calibration();
        return OK;
    }
    if (action == READ_SLOW) return joint_ready() ? OK : BUSY;
    if (axis > 1 || turns < 1 || turns > 10 || action > READ_SLOW) return RANGE;
    uint8_t ba = level(pins, axis);
    if (action == BEGIN || action == BEGIN_SLOW || action == BEGIN_FAST) {
        if (knobs_calibrating()) return BUSY;
        if (action == BEGIN_FAST) {
            if (slow_session.stage != RESULT) return BUSY;
            if (slow_session.axis != axis || slow_session.turns != turns) return RANGE;
        } else {
            slow_session = (Session){0};
        }
        session = (Session){.stage = CLOCKWISE, .axis = axis, .turns = turns, .heartbeat = now, .owner = owner,
                            .speed = action == BEGIN_FAST ? FAST : action == BEGIN_SLOW ? SLOW : SINGLE};
        reset_output();
        contact_cal_start(&calibration, ba, last_sample, polarity(axis), turns);
        last_eval = last_sample;
        return OK;
    }
    if (session.error) return session.error;
    if (session.axis != axis || session.turns != turns) return RANGE;
    if (action == NEXT && session.stage == CLOCKWISE) {
        snapshot_pass(true);
        contact_init(&decoder[axis], decoder[axis].input.params, ba, last_sample);
        contact_cal_next(&calibration, ba, last_sample);
        last_eval = last_sample;
        session.stage = COUNTERCLOCKWISE;
        session.heartbeat = now;
        return OK;
    }
    if (action == FINISH && session.stage == COUNTERCLOCKWISE) {
        snapshot_pass(true);
        session.error = finish_calibration();
        session.stage = session.error ? FAILED : RESULT;
        reset_output();
        return session.error;
    }
    return BUSY;
}

static void report_session(uint8_t *out, const Session *s)
{
    if (knobs_calibrating()) snapshot_pass(false);
    out[4] = s->stage;
    out[5] = s->axis;
    out[6] = s->turns;
    out[7] = s->result.quality;
    memcpy(out + 8, s->changes, 8);
    memcpy(out + 16, &s->result.cw, 4);
    memcpy(out + 20, &s->result.ccw, 4);
    memcpy(out + 24, &s->result.params, 6);
    memcpy(out + 30, &s->result.wrong, 2);

    out[32] = 1; // 已保存参数的诊断数据版本
    out[33] = s->overflow;
    out[35] = s->speed;
    memcpy(out + 36, s->net, 8);
    memcpy(out + 44, s->wrong, 8);
    memcpy(out + 52, s->invalid, 8);
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t ms = s->duration_us[i] / 1000u;
        uint16_t duration = ms > UINT16_MAX ? UINT16_MAX : (uint16_t)ms;
        memcpy(out + 60 + 2*i, &duration, 2);
    }
}

// 换向验收仅使用本次快慢校准共同选出的参数
static void verify_command(const uint8_t *in, uint8_t *out, uint32_t now)
{
    out[2] = BUSY;
    if (!joint_ready()) {
        if (session.error) out[2] = session.error;
        return;
    }
    if (in[4] != session.axis || in[5] != session.turns ||
        memcmp(in + 8, &session.result.params, 6)) {
        out[2] = RANGE;
        return;
    }
    if (in[3] == BEGIN_VERIFY) {
        if (verifying) return;
        verifying = true;
        reset_output();
        knob_verify_begin(session.result.params, level(pins, session.axis),
                          last_sample, polarity(session.axis));
    } else if (!verifying) {
        return;
    }
    session.heartbeat = now;
    out[2] = OK;
    out[4] = VERIFYING;
    out[5] = session.axis;
    out[6] = session.turns;
    knob_verify_report(out, last_sample);
    if (in[3] == FINISH_VERIFY) {
        out[4] = VERIFIED;
        verifying = false;
        reset_output();
    }
}

static uint8_t save(const uint8_t *data)
{
    if (knobs_calibrating()) return BUSY;
    KnobConfig pair[2];
    memcpy(pair, data, sizeof(pair));
    if (!knob_config_valid(&pair[0]) || !knob_config_valid(&pair[1])) return RANGE;
    if (!memcmp(pair, config, sizeof(pair))) return OK;
    if (!knob_store_save(pair)) return WRITE_ERROR;
    memcpy(config, pair, sizeof(pair));
    clear_calibration();
    reset_output();
    return OK;
}

void knobs_command(const uint8_t *in, uint16_t len, uint8_t out[64], uint32_t now)
{
    knobs_poll(now);
    memset(out, 0, 64);
    out[0] = len ? in[0] : 0;
    out[1] = len > 1 ? in[1] : 0;
    out[2] = FORMAT;
    out[3] = VERSION;
    if (out[0] == KNOBS_CALIBRATE) out[34] = 1; // 支持快慢两段校准
    if (len != 64 || !in[1] || in[2] != VERSION) return;
    if (in[0] == KNOBS_CALIBRATE) {
        // 同一次校准共用会话 ID，旧协议为 0
        uint32_t owner;
        memcpy(&owner, in + 16, sizeof(owner));
        bool fresh = in[3] == BEGIN || in[3] == BEGIN_SLOW;
        if (session.stage != IDLE && (!fresh || knobs_calibrating())) {
            if (owner != session.owner) {
                out[2] = BUSY;
                return;
            }
            // 旧版查询和取消可省略轴号与圈数
            bool lookup = in[3] == QUERY || in[3] == CANCEL || in[3] == READ_SLOW;
            bool legacy = !owner && !in[4] && !in[5];
            if (lookup && !legacy && (in[4] != session.axis || in[5] != session.turns)) {
                out[2] = RANGE;
                return;
            }
        }
        if (in[3] == BEGIN_VERIFY || in[3] == FINISH_VERIFY ||
            (verifying && in[3] == QUERY)) {
            verify_command(in, out, now);
            return;
        }
        if (verifying && in[3] != CANCEL) {
            out[2] = BUSY;
            return;
        }
        out[2] = calibrate(in[3], in[4], in[5], owner, now);
        report_session(out, in[3] == READ_SLOW && out[2] == OK ? &slow_session : &session);
    } else if ((in[0] == KNOBS_READ || in[0] == KNOBS_SAVE) && in[3] == 0) {
        out[2] = in[0] == KNOBS_SAVE ? save(in + 4) : OK;
        memcpy(out + 4, config, sizeof(config));
    }
}
