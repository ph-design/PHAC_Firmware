#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "knobs.h"

void knob_output_reset(void);
void knob_output_discard(void); // 清空待发数据，保留手柄坐标
// steps 为反转设置生效前的物理步数，顺时针为正
void knob_output_step(const KnobConfig *cfg, unsigned axis, int steps, bool gamepad);
void knob_output_tick(void); // 每毫秒调用一次

// USB 发送成功后再调用对应的 sent 函数
// 鼠标报告顺序为 X、Y、垂直滚轮、水平滚轮
bool knob_mouse_peek(int8_t report[4]);
void knob_mouse_sent(const int8_t report[4]);

// 手柄轴坐标范围 -127 到 127，循环计数
void knob_gamepad_axes(int8_t *x, int8_t *y);
void knob_gamepad_sent(int8_t x, int8_t y);

// 将旋钮按键合并到键盘报告，空位填 0，返回 true 时需要发送
bool knob_keyboard_merge(uint8_t keys[6]);
bool knob_keyboard_merge_n(uint8_t *keys, unsigned capacity); // 1 到 10 个键位
void knob_keyboard_sent(void);
