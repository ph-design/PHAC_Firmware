#ifndef PHAC_CONTACT_H
#define PHAC_CONTACT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t close_us, pulse_us, reverse_us;
} ContactParams;

typedef struct {
    ContactParams params;
    int32_t cw, ccw;             // 顺时针为正，逆时针为负
    uint16_t wrong;              // 两段反向步数之和
    uint8_t quality;             // 0~100，校准失败为 0
} ContactResult;

enum { CONTACT_EDGES = 112, CONTACT_GAPS = 11, CONTACT_WAITS = 3 };

typedef struct {
    uint32_t edge[CONTACT_EDGES], from;
    uint8_t head, count;
    bool pending, fast;
} ContactPin;

typedef struct {
    uint32_t start[3];
    int8_t step[3];
    uint8_t pin_mask;         // 最近一次变化涉及的引脚
    uint8_t bounce_history;   // 最近三组的回跳标志
    uint8_t same_direction;   // 连续同向组计数
} ContactBurst;

typedef struct {
    ContactPin pin[2];
    ContactBurst burst;
    uint32_t history[4], invalid;
    int8_t step[4];
    uint8_t raw, filtered, used, clean_intervals;
    bool overflow;
    ContactParams params;
} ContactInput;

typedef struct {
    uint32_t positive, negative, last, deadline;
    int8_t direction, pending;
} ContactMotion;

typedef struct {
    ContactInput input;
    ContactMotion motion;
} Contact;

typedef struct {
    ContactInput input[CONTACT_GAPS];
    ContactMotion motion[CONTACT_GAPS][CONTACT_WAITS];
    uint32_t cw_positive[CONTACT_GAPS][CONTACT_WAITS];
    uint32_t cw_negative[CONTACT_GAPS][CONTACT_WAITS];
    uint32_t cw_invalid[CONTACT_GAPS];
    uint32_t target;
    int8_t sign;
    uint8_t stage;
} ContactCal;

// 慢速校准的候选参数评分
typedef struct {
    uint16_t cw, ccw, wrong, loss; // 步数取绝对值，cw 为 0 表示未达标
} ContactScore;

typedef struct {
    ContactScore score[CONTACT_GAPS][CONTACT_WAITS];
    uint32_t target;
} ContactScores;

// ba = A | (B << 1)，now 为微秒计数。电平不变时也要定期调用 contact_feed
void contact_init(Contact *s, ContactParams p, uint8_t ba, uint32_t now);
int contact_feed(Contact *s, uint8_t ba, uint32_t now);

// 先顺时针再逆时针，X 轴 sign 为 +1，Y 轴为 -1
void contact_cal_start(ContactCal *c, uint8_t ba, uint32_t now, int sign, unsigned turns);
void contact_cal_feed(ContactCal *c, uint8_t ba, uint32_t now);
void contact_cal_next(ContactCal *c, uint8_t ba, uint32_t now);
bool contact_cal_finish(ContactCal *c, uint32_t now, ContactResult *out);
// paired 为空时保存慢速评分，否则返回与快速段使用相同参数的慢速结果
bool contact_cal_finish_pair(ContactCal *c, uint32_t now, ContactResult *out,
                             ContactScores *slow, ContactResult *paired);

#endif
