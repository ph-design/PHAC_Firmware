#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FLASH_CONFIG_MAGIC 0x55AA1234u

// The primary sector keeps the original configuration layout
bool config_store_load(uint32_t primary, uint32_t backup, void *value, size_t size);
// Check the page tag for legacy settings
bool config_store_load_versioned(uint32_t primary, uint32_t backup, void *value,
                                 size_t size, bool *legacy);
bool config_store_save(uint32_t primary, uint32_t backup, const void *value, size_t size);
