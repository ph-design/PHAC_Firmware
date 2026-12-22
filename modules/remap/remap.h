#pragma once

#include "config_store.h"
#include "config.h"

#define REMAP_BACKUP_OFFSET (PICO_FLASH_SIZE_BYTES - 5 * FLASH_SECTOR_SIZE)

#define REMAP_CONFIG_SIZE sizeof(RemapConfig)

// START button protection time options
typedef enum
{
    START_PROTECTION_DISABLED = 0,
    START_PROTECTION_100MS = 100,
    START_PROTECTION_250MS = 250,
    START_PROTECTION_500MS = 500
} StartProtectionTime;

typedef struct
{
    uint8_t keymap_keyboard[BUTTON_COUNT];
    uint8_t keymap_gamepad[BUTTON_COUNT];
    RGBColor button_colors[BUTTON_COUNT];
    uint8_t reserved; // Alignment padding
    float brightness;
    uint16_t anim_speed;
    
    // START button protection settings
    uint16_t start_protection_ms;  // Protection time: 0/100/250/500
    bool start_macro_enabled;      // Enable START macro feature
    uint8_t start_macro_trigger_key;  // HID keycode for trigger key (any letter/number/symbol)
    uint8_t start_macro_password[4];  // 4 digits (0-9)
    uint8_t tail[2];
} RemapConfig;

_Static_assert(sizeof(RemapConfig) == 52 && offsetof(RemapConfig, brightness) == 36 &&
               offsetof(RemapConfig, start_macro_enabled) == 44,
               "Legacy Raw HID and flash configuration layout changed");

void remap_init(void);
const RemapConfig *remap_get_config(void);
// Save changes before updating the active configuration
bool remap_process_command(const uint8_t *data, uint16_t len);
void remap_get_raw_config(uint8_t *buffer, size_t max_len);
void remap_get_firmware_version(uint8_t *buffer, size_t max_len);
