#include "knob_store.h"
#include <stddef.h>
#include <string.h>

static const KnobConfig defaults[2] = {
    {1, 0, 0, 0, 60, 4, 1, 60, 1000, 25, 0, 0},
    {2, 0, 0, 0, 60, 4, 2, 60, 1000, 25, 0, 0}
};

static bool key_valid(uint8_t key)
{
    return !key || (key >= 4 && key <= 0x73);
}

bool knob_config_valid(const KnobConfig *p)
{
    return p->mouse_target <= 5 && p->invert <= 1 &&
           key_valid(p->cw_key) && key_valid(p->ccw_key) &&
           p->mouse_gain >= 1 && p->mouse_gain <= 120 &&
           p->divider >= 1 && p->divider <= 20 && p->gamepad_target <= 2 &&
           p->gamepad_gain >= 1 && p->gamepad_gain <= 127 &&
           p->close_us <= 25000 && p->pulse_us <= 500 && p->reverse_us <= 35000 &&
           p->reserved == 0;
}

#define KNOB_MAGIC 0x31424e4bu // KNB1
typedef struct {
    uint32_t magic, generation;
    KnobConfig pair[2];
    uint32_t checksum;
} Record;
_Static_assert(sizeof(Record) == 44, "Unexpected knob record layout");

static uint32_t checksum(const Record *record)
{
    // CRC-32 校验
    const uint8_t *data = (const uint8_t *)record;
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < offsetof(Record, checksum); ++i) {
        crc ^= data[i];
        for (int j = 0; j < 8; ++j)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

static bool valid(const Record *r)
{
    return r->magic == KNOB_MAGIC && r->checksum == checksum(r) &&
           knob_config_valid(&r->pair[0]) && knob_config_valid(&r->pair[1]);
}

static unsigned active_slot;
static uint32_t generation;

void knob_store_load(KnobConfig pair[2])
{
    Record a, b;
    knob_slot_read(0, &a, sizeof(a));
    knob_slot_read(1, &b, sizeof(b));
    bool va = valid(&a), vb = valid(&b);
    active_slot = vb && (!va || (int32_t)(b.generation - a.generation) > 0);
    const Record *latest = active_slot ? &b : &a;
    generation = va || vb ? latest->generation : 0;
    memcpy(pair, va || vb ? latest->pair : defaults, sizeof(defaults));
}

bool knob_store_save(const KnobConfig pair[2])
{
    Record record = {.magic = KNOB_MAGIC, .generation = generation + 1};
    memcpy(record.pair, pair, sizeof(record.pair));
    record.checksum = checksum(&record);
    unsigned slot = active_slot ^ 1u;
    if (!knob_slot_write(slot, &record, sizeof(record))) return false;
    Record saved;
    knob_slot_read(slot, &saved, sizeof(saved));
    if (memcmp(&saved, &record, sizeof(saved)) != 0) return false;
    active_slot = slot;
    generation = record.generation;
    return true;
}
