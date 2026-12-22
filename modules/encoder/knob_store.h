#pragma once
#include <stdbool.h>
#include "knobs.h"

bool knob_config_valid(const KnobConfig *config);
void knob_store_load(KnobConfig pair[2]);
bool knob_store_save(const KnobConfig pair[2]);

// 两份配置分别存放在独立的 Flash 扇区
void knob_slot_read(unsigned slot, void *data, unsigned size);
bool knob_slot_write(unsigned slot, const void *data, unsigned size);
