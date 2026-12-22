#include "remap.h"
#include "hardware/flash.h"
#include "ws2812.h"
#include <string.h>

static RemapConfig current_config;

static void default_macro(RemapConfig *cfg)
{
    cfg->start_macro_enabled = false;
    cfg->start_macro_trigger_key = HID_KEY_TAB;
    for (unsigned i = 0; i < 4; ++i)
        cfg->start_macro_password[i] = (uint8_t)(i + 1);
}

static void defaults(RemapConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->keymap_keyboard, default_keymap_keyboard_mode, sizeof(cfg->keymap_keyboard));
    memcpy(cfg->keymap_gamepad, default_keymap_gamepad_mode, sizeof(cfg->keymap_gamepad));
    memcpy(cfg->button_colors, default_button_colors, sizeof(cfg->button_colors));
    cfg->brightness = (float)DEFAULT_BRIGHTNESS;
    cfg->anim_speed = DEFAULT_ANIM_SPEED;
    default_macro(cfg);
}

static bool valid_protection(uint16_t ms)
{
    return ms == 0 || ms == 100 || ms == 250 || ms == 500;
}

static bool valid_digits(const uint8_t digits[4])
{
    for (unsigned i = 0; i < 4; ++i)
        if (digits[i] > 9) return false;
    return true;
}

static void load_config(RemapConfig *cfg)
{
    uint8_t raw[sizeof(*cfg)];
    bool legacy;
    if (!config_store_load_versioned(REMAP_CONFIG_OFFSET, REMAP_BACKUP_OFFSET, raw,
                                     sizeof(raw), &legacy) ||
        raw[offsetof(RemapConfig, start_macro_enabled)] > 1) {
        defaults(cfg);
        return;
    }
    // Clear legacy padding
    memcpy(cfg, raw, sizeof(*cfg));
    cfg->reserved = 0;
    memset(cfg->tail, 0, sizeof(cfg->tail));
    if (!(cfg->brightness >= 0 && cfg->brightness <= 1))
        cfg->brightness = (float)DEFAULT_BRIGHTNESS;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i)
        if (cfg->keymap_gamepad[i] >= 32)
            cfg->keymap_gamepad[i] = default_keymap_gamepad_mode[i];
    if (!valid_protection(cfg->start_protection_ms)) cfg->start_protection_ms = 0;
    // Firmware 1.0.0 had no macro settings
    if ((legacy && !cfg->start_macro_enabled && !cfg->start_macro_trigger_key &&
         !memcmp(cfg->start_macro_password, "\0\0\0\0", 4)) ||
        !valid_digits(cfg->start_macro_password))
        default_macro(cfg);
    if (!cfg->start_macro_trigger_key) cfg->start_macro_trigger_key = HID_KEY_TAB;
}

void remap_init(void)
{
    load_config(&current_config);
    ws2812_set_brightness(current_config.brightness);
}

const RemapConfig *remap_get_config(void)
{
    return &current_config;
}

void remap_get_raw_config(uint8_t *buffer, size_t max_len)
{
    size_t n = sizeof(current_config);
    if (n > max_len) n = max_len;
    memcpy(buffer, &current_config, n);
    memset(buffer + n, 0, max_len - n);
}

void remap_get_firmware_version(uint8_t *buffer, size_t max_len)
{
    static const char version[] = FIRMWARE_VERSION "-" COMPILE_TIMESTAMP;
    size_t n = sizeof(version) - 1;
    if (n > max_len) n = max_len;
    memcpy(buffer, version, n);
    memset(buffer + n, 0, max_len - n);
}

bool remap_process_command(const uint8_t *data, uint16_t len)
{
    if (len < 2 || len < 2 + data[1]) return false;
    const uint8_t *p = data + 2;
    uint8_t n = data[1];
    RemapConfig next = current_config;
    switch (data[0]) {
    case 0x01:
        if (n != BUTTON_COUNT) return false;
        memcpy(next.keymap_keyboard, p, n);
        break;
    case 0x02:
        if (n != BUTTON_COUNT) return false;
        for (unsigned i = 0; i < n; ++i)
            if (p[i] >= 32) return false;
        memcpy(next.keymap_gamepad, p, n);
        break;
    case 0x03:
        if (n != sizeof(next.button_colors)) return false;
        memcpy(next.button_colors, p, n);
        break;
    case 0x04:
        if (n != 1) return false;
        next.brightness = p[0] / 255.0f;
        break;
    case 0x05:
        if (n != 2) return false;
        next.anim_speed = (uint16_t)((p[0] << 8) | p[1]);
        break;
    case 0x06:
        if (n) return false;
        defaults(&next);
        break;
    case 0x07:
        if (n) return false;
        break;
    case 0x08:
        if (n != 2) return false;
        next.start_protection_ms = (uint16_t)((p[0] << 8) | p[1]);
        if (!valid_protection(next.start_protection_ms)) return false;
        break;
    case 0x09:
        if (n != 6 || p[0] > 1 || !valid_digits(p + 2)) return false;
        next.start_macro_enabled = p[0] != 0;
        next.start_macro_trigger_key = p[1] ? p[1] : HID_KEY_TAB;
        memcpy(next.start_macro_password, p + 2, 4);
        break;
    default:
        return false;
    }

    if (!config_store_save(REMAP_CONFIG_OFFSET, REMAP_BACKUP_OFFSET, &next, sizeof(next)))
        return false;
    current_config = next;
    ws2812_set_brightness(current_config.brightness);
    return true;
}
