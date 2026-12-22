#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { KNOBS_READ = 0x84, KNOBS_SAVE = 0x85, KNOBS_CALIBRATE = 0x86 };

// 单轴配置，Raw HID 按小端传输
typedef struct {
    uint8_t mouse_target, invert, cw_key, ccw_key;
    uint8_t mouse_gain, divider, gamepad_target, gamepad_gain;
    uint16_t close_us, pulse_us, reverse_us, reserved;
} KnobConfig;
_Static_assert(sizeof(KnobConfig) == 16, "Unexpected knob configuration layout");

// PIO 和 DMA 采集
void knob_board_init(void);
void knob_board_update(bool gamepad);
void knob_board_resync(void);

// pins 从低位到高位为 YA、YB、XA、XB，sample_us 为采样时间
void knobs_init(uint8_t pins, uint32_t sample_us);
void knobs_sample(uint8_t pins, uint32_t sample_us, bool gamepad);
void knobs_gap(uint8_t pins, uint32_t sample_us);

// 校准心跳使用系统时间 (µs)
void knobs_poll(uint32_t now);
bool knobs_calibrating(void);
void knobs_command(const uint8_t *request, uint16_t len, uint8_t response[64], uint32_t now);
