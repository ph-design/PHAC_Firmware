#include "contact.h"
#include <string.h>

// 正交解码表，索引为上次 BA * 4 + 当前 BA
static const int8_t step[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
static const uint16_t gaps[CONTACT_GAPS] = {0,500,1000,2000,3500,5000,7500,10000,13500,18000,22000};
static const uint16_t waits[CONTACT_WAITS] = {0,10000,25000};
enum {
    CLEAN_INTERVALS = 8,
    REST_US = 100000,
    BURST_US = 600, // 同相回跳归组窗口
    // 最快额定转速下相邻真实步仍大于 600 us，允许用短回跳归组恢复方向。
    FAST_EDGE_MIN_US = 600,
};

static unsigned index_at(const ContactPin *p, unsigned offset)
{
    unsigned i = p->head + offset;
    return i < CONTACT_EDGES ? i : i - CONTACT_EDGES;
}

static void push(ContactInput *in, ContactPin *p, uint32_t now)
{
    if (p->count == CONTACT_EDGES) {
        in->overflow = true;
        return;
    }
    p->edge[index_at(p, p->count)] = now;
    ++p->count;
}

// 两相连续同向跳变时保留短开路区间，允许各相宽度不等
static bool clean_fast(const ContactInput *in, const ContactPin *p)
{
    const uint32_t *t = in->history;
    const int8_t *d = in->step;
    if (in->used < 3 || !p->count || t[1] != p->edge[index_at(p, p->count - 1)] ||
        !d[1] || d[1] != d[2] || d[1] != d[3]) return false;
    if (in->clean_intervals == CLEAN_INTERVALS) return true;
    // 抖动期间额外检查相邻边沿的时间间隔
    bool initial = in->used == 3 || t[1] - t[0] >= 2u * in->params.close_us;
    if (!initial && d[0] != d[1]) return false;
    uint32_t a = t[2] - t[1], b = t[3] - t[2], c = initial ? a : t[1] - t[0];
    uint32_t min = a < b ? a : b, max = a > b ? a : b;
    if (c < min) min = c;
    if (c > max) max = c;
    return min >= 300 && max <= 3u * min;
}

// 同相 600 us 内的一次回跳按净方向判定，不改变原始边沿
static void group_step(ContactInput *in, uint8_t changed, uint32_t now)
{
    ContactBurst *b = &in->burst;
    int8_t d = in->step[3];
    if (changed == b->pin_mask && now - b->start[2] <= BURST_US) {
        b->step[2] = b->step[2] ? 0 : d;
        if ((b->bounce_history & 1u) && !b->step[2]) b->same_direction = 0;
        b->bounce_history |= 1;
        return;
    }
    // 密集抖动后等待静止或两个完整同向周期
    if (!d) b->same_direction = 0;
    else if (!in->used || now - in->history[2] >= REST_US) b->same_direction = CLEAN_INTERVALS;
    else if (!b->step[2] || now - b->start[2] < BURST_US) b->same_direction = 0;
    else if (b->same_direction < CLEAN_INTERVALS) {
        b->same_direction = b->step[2] == d ? b->same_direction + 1 : 0;
    }
    for (unsigned i = 0; i < 2; ++i) {
        b->start[i] = b->start[i + 1];
        b->step[i] = b->step[i + 1];
    }
    b->start[2] = now;
    b->step[2] = d;
    b->pin_mask = changed;
    b->bounce_history = (uint8_t)((b->bounce_history << 1) & 7u);
}

// 三次连续同向正交跳变，且首次跳变对应当前待合并的开路边沿
static bool grouped_fast(const ContactBurst *burst, const ContactPin *p)
{
    const int8_t *d = burst->step;
    if (burst->same_direction < CLEAN_INTERVALS || !burst->bounce_history || !p->count ||
        !d[0] || d[0] != d[1] || d[0] != d[2]) return false;
    const uint32_t *t = burst->start;
    uint32_t release = p->edge[index_at(p, p->count - 1)];
    // 无符号差值同时覆盖 32 位时间回绕；release 早于 t[0] 会得到大值而被拒绝。
    uint32_t release_age = release - t[0];
    uint32_t a = t[1] - t[0], b = t[2] - t[1];
    uint32_t small = a < b ? a : b, large = a > b ? a : b;
    return release_age <= BURST_US && small >= FAST_EDGE_MIN_US && large <= 3u * small;
}

// 低电平达到最小脉宽后，合并同一相的短暂断开
static void close_pin(ContactInput *in, ContactPin *p)
{
    p->pending = false;
    if (!p->fast && p->count &&
        p->from - p->edge[index_at(p, p->count - 1)] < in->params.close_us) {
        --p->count;
    } else {
        push(in, p, p->from);
    }
}

static void sample(ContactInput *in, uint8_t ba, uint32_t now)
{
    uint8_t changed = in->raw ^ ba;
    if (changed) {
        for (unsigned i = 0; i < 3; ++i) {
            in->history[i] = in->history[i + 1];
            in->step[i] = in->step[i + 1];
        }
        in->history[3] = now;
        in->step[3] = step[4 * in->raw + ba];
        // 较短合并窗已由普通去抖处理；较长合并窗才需要按回跳组恢复方向。
        if (in->params.close_us > BURST_US) group_step(in, changed, now);
        // 两相同时跳变或间隔过短后，静止或连续两个同向正交周期可恢复
        uint32_t dt = now - in->history[2];
        if (!in->step[3]) in->clean_intervals = 0;
        else if (!in->used || dt >= REST_US) in->clean_intervals = CLEAN_INTERVALS;
        else if (dt < in->params.pulse_us) in->clean_intervals = 0;
        else if (in->clean_intervals < CLEAN_INTERVALS) {
            if (in->step[3] != in->step[2]) in->clean_intervals = 0;
            else ++in->clean_intervals;
        }
        if (in->used < 4) ++in->used;
        in->raw = ba;
    }
    for (unsigned i = 0; i < 2; ++i) {
        ContactPin *p = &in->pin[i];
        if (p->pending && now - p->from >= in->params.pulse_us) close_pin(in, p);
        if (!(changed & (1u << i))) continue;
        if (ba & (1u << i)) {
            if (!p->pending) push(in, p, now);
            p->pending = false;
        } else {
            p->pending = true;
            p->from = now;
            p->fast = clean_fast(in, p) || grouped_fast(&in->burst, p);
            if (!in->params.pulse_us) close_pin(in, p);
        }
    }
}

static void accept(ContactMotion *m, int8_t d, uint32_t t)
{
    if (d > 0) ++m->positive;
    else ++m->negative;
    m->last = t;
    m->direction = d;
}

static void motion_step(ContactMotion *m, int8_t d, uint32_t t, uint16_t wait)
{
    if (m->pending) {
        int8_t saved = m->pending;
        m->pending = 0;
        bool in_time = t - (m->deadline - wait) <= wait;
        if (in_time && d == -saved) return;
        accept(m, saved, in_time ? t : m->deadline);
    }
    if (!d) return;
    if (wait && d == -m->direction && t - m->last <= wait) {
        m->pending = d;
        m->deadline = t + wait;
    } else {
        accept(m, d, t);
    }
}

// 两相延迟相同，按采样时间顺序解码
static void feed(ContactInput *in, ContactMotion *m, unsigned n,
                 const uint16_t *wait, uint8_t ba, uint32_t now)
{
    sample(in, ba & 3u, now);
    ContactPin *a = &in->pin[0], *b = &in->pin[1];
    uint32_t delay = in->params.close_us + in->params.pulse_us;
    for (;;) {
        uint32_t ta = a->count ? now - a->edge[a->head] : 0;
        uint32_t tb = b->count ? now - b->edge[b->head] : 0;
        uint32_t age = ta > tb ? ta : tb;
        if (age < delay || (!a->count && !b->count)) break;
        uint8_t prev = in->filtered;
        if (a->count && ta == age) {
            a->head = (uint8_t)index_at(a, 1);
            --a->count;
            in->filtered ^= 1;
        }
        if (b->count && tb == age) {
            b->head = (uint8_t)index_at(b, 1);
            --b->count;
            in->filtered ^= 2;
        }
        int8_t d = step[4 * prev + in->filtered];
        if (!d) ++in->invalid;
        for (unsigned i = 0; i < n; ++i)
            motion_step(&m[i], d, now - age + delay, wait[i]);
    }
    for (unsigned i = 0; i < n; ++i) {
        if (m[i].pending && now - (m[i].deadline - wait[i]) >= wait[i]) {
            accept(&m[i], m[i].pending, m[i].deadline);
            m[i].pending = 0;
        }
        if (now - m[i].last > wait[i]) m[i].direction = 0;
    }
}

static void baseline(ContactInput *in, ContactParams p, uint8_t ba, uint32_t now)
{
    in->params = p;
    in->raw = in->filtered = ba & 3u;
    in->history[3] = now;
}

void contact_init(Contact *s, ContactParams p, uint8_t ba, uint32_t now)
{
    memset(s, 0, sizeof(*s));
    baseline(&s->input, p, ba, now);
}

int contact_feed(Contact *s, uint8_t ba, uint32_t now)
{
    uint32_t pos = s->motion.positive, neg = s->motion.negative;
    feed(&s->input, &s->motion, 1, &s->input.params.reverse_us, ba, now);
    return (int)(s->motion.positive - pos) - (int)(s->motion.negative - neg);
}

static void begin_pass(ContactCal *c, uint8_t ba, uint32_t now)
{
    memset(c->input, 0, sizeof(c->input));
    memset(c->motion, 0, sizeof(c->motion));
    for (unsigned i = 0; i < CONTACT_GAPS; ++i) {
        ContactParams p = {gaps[i], 25, 0};
        baseline(&c->input[i], p, ba, now);
    }
}

void contact_cal_start(ContactCal *c, uint8_t ba, uint32_t now, int sign, unsigned turns)
{
    c->stage = 0;
    if ((sign != 1 && sign != -1) || !turns || turns > 255) return;
    c->target = turns * 80u;
    c->sign = (int8_t)sign;
    c->stage = 1;
    begin_pass(c, ba, now);
}

void contact_cal_feed(ContactCal *c, uint8_t ba, uint32_t now)
{
    if (!c->stage) return;
    for (unsigned i = 0; i < CONTACT_GAPS; ++i)
        feed(&c->input[i], c->motion[i], CONTACT_WAITS, waits, ba, now);
}

// 校准分段结束时按静止电平结算剩余边沿
static void end_pass(ContactCal *c, uint32_t now)
{
    contact_cal_feed(c, c->input[0].raw, now + gaps[CONTACT_GAPS-1] + 25u + waits[CONTACT_WAITS-1]);
}

void contact_cal_next(ContactCal *c, uint8_t ba, uint32_t now)
{
    if (c->stage != 1) {
        c->stage = 0;
        return;
    }
    contact_cal_feed(c, ba, now);
    end_pass(c, now);
    for (unsigned i = 0; i < CONTACT_GAPS; ++i) {
        c->cw_invalid[i] = c->input[i].overflow ? UINT32_MAX : c->input[i].invalid;
        for (unsigned k = 0; k < CONTACT_WAITS; ++k) {
            c->cw_positive[i][k] = c->motion[i][k].positive;
            c->cw_negative[i][k] = c->motion[i][k].negative;
        }
    }
    begin_pass(c, ba, now);
    c->stage = 2;
}

static uint32_t distance_u32(uint32_t a, uint32_t b)
{
    return a > b ? a - b : b - a;
}

static ContactResult result_for(ContactScore s, ContactParams params, uint32_t target)
{
    return (ContactResult){
        .params = params, .cw = s.cw, .ccw = -(int32_t)s.ccw, .wrong = s.wrong,
        .quality = (uint8_t)(100 - (s.loss * 50u + target/2) / target)
    };
}

bool contact_cal_finish_pair(ContactCal *c, uint32_t now, ContactResult *out,
                             ContactScores *slow, ContactResult *paired)
{
    memset(out, 0, sizeof(*out));
    if (paired) memset(paired, 0, sizeof(*paired));
    else if (slow) memset(slow, 0, sizeof(*slow));
    if (c->stage != 2) return false;
    end_pass(c, now);
    c->stage = 0;
    const uint32_t target = c->target;
    if (paired && (!slow || slow->target != target)) return false;
    if (slow && !paired) slow->target = target;
    uint32_t best = UINT32_MAX, best_delay = UINT32_MAX;
    for (unsigned i = 0; i < CONTACT_GAPS; ++i) {
        if (c->input[i].overflow || c->cw_invalid[i] > target/8 ||
            c->input[i].invalid > target/8) continue;
        uint32_t invalid = c->cw_invalid[i] + c->input[i].invalid;
        for (unsigned k = 0; k < CONTACT_WAITS; ++k) {
            const ContactMotion *m = &c->motion[i][k];
            uint32_t forward = c->sign > 0 ? c->cw_positive[i][k] : c->cw_negative[i][k];
            uint32_t wrong1 = c->sign > 0 ? c->cw_negative[i][k] : c->cw_positive[i][k];
            uint32_t backward = c->sign > 0 ? m->negative : m->positive;
            uint32_t wrong2 = c->sign > 0 ? m->positive : m->negative;
            if (forward <= wrong1 || backward <= wrong2 ||
                wrong1 > target/10 || wrong2 > target/10) continue;
            uint32_t cw = forward - wrong1, ccw = backward - wrong2;
            uint32_t e1 = distance_u32(cw, target), e2 = distance_u32(ccw, target);
            if (e1 > target/5 || e2 > target/5 || distance_u32(cw,ccw) > target/5) continue;
            // 步数误差、非法跳变、反向步数的权重分别为 1、2、3
            uint32_t wrong = wrong1 + wrong2;
            uint32_t loss = e1 + e2 + 2 * invalid + 3 * wrong;
            if (loss > target/2) continue;
            ContactScore current = {(uint16_t)cw, (uint16_t)ccw, (uint16_t)wrong, (uint16_t)loss};
            uint32_t delay = gaps[i] + waits[k]/5u;
            uint32_t score;
            if (paired) {
                // 快慢两段都要达标，总误差相同时优先低延迟
                const ContactScore *prior = &slow->score[i][k];
                if (!prior->cw) continue;
                score = loss + prior->loss;
                if (score > best || (score == best && delay >= best_delay)) continue;
            } else {
                if (slow) slow->score[i][k] = current;
                score = 1000 * loss + target * delay / 1000;
                if (score >= best) continue;
            }
            best = score;
            best_delay = delay;
            ContactParams params = c->input[i].params;
            params.reverse_us = waits[k];
            *out = result_for(current, params, target);
            if (paired) *paired = result_for(slow->score[i][k], params, target);
        }
    }
    return best != UINT32_MAX;
}

bool contact_cal_finish(ContactCal *c, uint32_t now, ContactResult *out)
{
    return contact_cal_finish_pair(c, now, out, NULL, NULL);
}
