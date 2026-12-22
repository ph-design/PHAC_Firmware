#pragma once
#include "contact.h"

// 顺时针一圈 (80 步)，立即反转回到起点并静止 1 秒
enum {
    KNOB_VERIFY_INCOMPLETE = 1u << 0,
    KNOB_VERIFY_WRONG_START = 1u << 1,
    KNOB_VERIFY_BAD_PEAK = 1u << 2,
    KNOB_VERIFY_BAD_RETURN = 1u << 3,
    KNOB_VERIFY_UNSETTLED = 1u << 4,
    KNOB_VERIFY_OVERFLOW = 1u << 5,
    KNOB_VERIFY_INVALID = 1u << 6,
    KNOB_VERIFY_BACKTRACK = 1u << 7,
    KNOB_VERIFY_DRIFT = 1u << 8,
    KNOB_VERIFY_SLOW_TURN = 1u << 9
};

// 采样时序同 contact_feed，now 单位为 µs，顺时针方向 X 为 +1、Y 为 -1
void knob_verify_begin(ContactParams params, uint8_t ba, uint32_t now, int sign);
void knob_verify_feed(uint8_t ba, uint32_t now);

// 验收报告字节偏移，小端，时间单位为 ms
// 8 版本，9 阶段 (0 等待，1 正转，2 反转，3 回到起点附近)，10 错误位图 (uint16)
// 以下字段为 32 位，峰值和净步数有符号
// 12 顺时针步数，16 逆时针步数，20 峰值，24 净步数，28 静止时间
// 32 停止后余步，36 非法跳变，40 反向误步，44 原始边沿数
// 48 正转时间，52 反转时间，56 换向时间，60 停止后净步数
void knob_verify_report(uint8_t out[64], uint32_t now);
