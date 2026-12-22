#include "knob_output.h"
#include <limits.h>
#include <string.h>

enum { MOUSE_X = 1, MOUSE_Y, WHEEL, PAN, KEYBOARD };
enum { KEY_QUEUE = 64, PRESS_MS = 8, RELEASE_MS = 1, MAX_KEYS = 10 };

typedef struct {
    // 松键报告发送成功后出队，队满时丢弃新按键
    uint8_t keys[KEY_QUEUE], head, count, delay;
    bool active, proposed;
} Pulses;

static struct {
    int32_t pending[4], gamepad_pending[2];
    int8_t frame[2], gamepad[2], residue[2];
    Pulses pulse[2];
    uint8_t last_keys[MAX_KEYS], next_keys[MAX_KEYS], first;
} output;

void knob_output_reset(void)
{
    memset(&output, 0, sizeof(output));
}

void knob_output_discard(void)
{
    int8_t x = output.gamepad[0], y = output.gamepad[1];
    knob_output_reset();
    output.gamepad[0] = x;
    output.gamepad[1] = y;
}

static int32_t add_counts(int32_t current, int64_t delta)
{
    int64_t n = current + delta;
    return n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : (int32_t)n;
}

static int8_t clip(int32_t n)
{
    return n > 127 ? 127 : n < -127 ? -127 : (int8_t)n;
}

void knob_output_step(const KnobConfig *cfg, unsigned axis, int steps, bool gamepad)
{
    if (axis >= 2 || !steps) return;
    int64_t delta = cfg->invert ? -(int64_t)steps : steps;

    if (gamepad) {
        if (cfg->gamepad_target < 1 || cfg->gamepad_target > 2) return;
        int32_t *pending = &output.gamepad_pending[cfg->gamepad_target - 1];
        *pending = add_counts(*pending, delta * cfg->gamepad_gain);
        return;
    }

    unsigned target = cfg->mouse_target;
    if (target < MOUSE_X || target > KEYBOARD) return;
    if (target <= MOUSE_Y) {
        delta *= cfg->mouse_gain;
    } else {
        if (!cfg->divider || cfg->divider > 20) return;
        delta += output.residue[axis];
        output.residue[axis] = (int8_t)(delta % cfg->divider);
        delta /= cfg->divider;
        if (!delta) return;
    }
    if (target != KEYBOARD) {
        int32_t *pending = &output.pending[target - 1];
        *pending = add_counts(*pending, delta);
        return;
    }

    uint8_t code = delta > 0 ? cfg->cw_key : cfg->ccw_key;
    if (code < 4 || code > 0x73) return;
    Pulses *p = &output.pulse[axis];
    int64_t count = delta > 0 ? delta : -delta;
    while (count-- && p->count < KEY_QUEUE) {
        p->keys[(p->head + p->count) % KEY_QUEUE] = code;
        p->count++;
    }
}

void knob_output_tick(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        // 平滑后取整，剩余位移不足一步时仍发送一步
        int32_t n = output.pending[i];
        int32_t step = n / 6;
        if (n && (!step || n % 6 >= 3 || n % 6 <= -3))
            step += n > 0 ? 1 : -1;
        output.frame[i] = clip(step);
        if (output.pulse[i].delay) output.pulse[i].delay--;
    }
}

bool knob_mouse_peek(int8_t report[4])
{
    report[0] = output.frame[0];
    report[1] = output.frame[1];
    report[2] = clip(output.pending[2]);
    report[3] = clip(output.pending[3]);
    return report[0] || report[1] || report[2] || report[3];
}

void knob_mouse_sent(const int8_t report[4])
{
    for (unsigned i = 0; i < 4; ++i)
        output.pending[i] = add_counts(output.pending[i], -report[i]);
    output.frame[0] = output.frame[1] = 0;
}

// TinyUSB 手柄轴不含 -128，按 255 个位置计算最短有符号位移
static int8_t wrap_axis(int n)
{
    return (int8_t)(n > 127 ? n - 255 : n < -127 ? n + 255 : n);
}

void knob_gamepad_axes(int8_t *x, int8_t *y)
{
    *x = wrap_axis(output.gamepad[0] + clip(output.gamepad_pending[0]));
    *y = wrap_axis(output.gamepad[1] + clip(output.gamepad_pending[1]));
}

void knob_gamepad_sent(int8_t x, int8_t y)
{
    const int8_t sent[2] = {x,y};
    for (unsigned i = 0; i < 2; ++i) {
        int delta = wrap_axis(sent[i] - output.gamepad[i]);
        output.gamepad_pending[i] = add_counts(output.gamepad_pending[i], -delta);
        output.gamepad[i] = sent[i];
    }
}

bool knob_keyboard_merge_n(uint8_t *keys, unsigned capacity)
{
    if (!capacity || capacity > MAX_KEYS) return false;
    bool changed = false;
    // 优先保持已按下的键，两轴轮流发送新按键
    unsigned first = output.first;
    if (output.pulse[0].active != output.pulse[1].active)
        first = output.pulse[1].active;
    for (unsigned i = 0; i < 2; ++i) {
        Pulses *p = &output.pulse[first ^ i];
        p->proposed = false;
        if (!p->count) continue;
        uint8_t code = p->keys[p->head];
        // 同一键码需先上报松开才能再次按下
        bool present = memchr(keys, code, capacity) != NULL;
        bool start = !p->active && !p->delay && !present &&
                     !memchr(output.last_keys, code, MAX_KEYS);
        if (start || (p->active && p->delay)) {
            uint8_t *slot = memchr(keys, 0, capacity);
            if (!present && slot) *slot = code;
            p->proposed = present || slot;
        }
        changed |= p->proposed != p->active;
    }
    memset(output.next_keys, 0, MAX_KEYS);
    memcpy(output.next_keys, keys, capacity);
    return changed || memcmp(output.last_keys, output.next_keys, MAX_KEYS) != 0;
}

bool knob_keyboard_merge(uint8_t keys[6])
{
    return knob_keyboard_merge_n(keys, 6);
}

void knob_keyboard_sent(void)
{
    memcpy(output.last_keys, output.next_keys, MAX_KEYS);
    for (unsigned i = 0; i < 2; ++i) {
        Pulses *p = &output.pulse[i];
        if (p->active == p->proposed) continue;
        p->active = p->proposed;
        if (p->active) {
            p->delay = PRESS_MS;
            output.first = (uint8_t)(i ^ 1);
        } else {
            // 已上报的按键即使提前松开也只发送一次
            p->head = (uint8_t)((p->head + 1) % KEY_QUEUE);
            p->count--;
            p->delay = RELEASE_MS;
        }
    }
}
