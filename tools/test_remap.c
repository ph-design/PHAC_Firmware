// cc -std=c11 -I. -Itools/test_remap_stubs tools/test_remap.c modules/remap/{remap,config_store}.c -o test_remap
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "modules/remap/remap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SYSTEM_BACKUP (PICO_FLASH_SIZE_BYTES - 6 * FLASH_SECTOR_SIZE)
_Alignas(4) uint8_t test_flash[PICO_FLASH_SIZE_BYTES];
uint8_t *test_binary_end = test_flash + 0x10000;
static unsigned writes, fail_offset, limit;
static bool interrupts_disabled;
static float led;

void ws2812_set_brightness(float brightness) { led = brightness; }
uint32_t save_and_disable_interrupts(void)
{
    assert(!interrupts_disabled);
    interrupts_disabled = true;
    return 123;
}
void restore_interrupts(uint32_t saved)
{
    assert(interrupts_disabled && saved == 123);
    interrupts_disabled = false;
}
void flash_range_erase(uint32_t offset, size_t size)
{
    assert(interrupts_disabled && size == FLASH_SECTOR_SIZE);
    assert(offset == REMAP_CONFIG_OFFSET || offset == REMAP_BACKUP_OFFSET ||
           offset == SYSTEM_CONFIG_OFFSET || offset == SYSTEM_BACKUP);
    memset(test_flash + offset, 0xff, size);
    ++writes;
}
void flash_range_program(uint32_t offset, const uint8_t *data, size_t size)
{
    assert(interrupts_disabled && size == FLASH_PAGE_SIZE);
    size_t written = offset == fail_offset ? limit : size;
    memcpy(test_flash + offset, data, written);
}

static void fresh(void)
{
    memset(test_flash, 0xff, sizeof(test_flash));
    writes = fail_offset = 0;
    remap_init();
    assert(remap_get_config()->start_macro_trigger_key == HID_KEY_TAB);
    assert(led == (float)DEFAULT_BRIGHTNESS);
}

static void send(const uint8_t *cmd, uint16_t n, bool ok)
{
    assert(remap_process_command(cmd, n) == ok);
    assert(!interrupts_disabled);
}

static void legacy(void)
{
    fresh();
    uint8_t *page = test_flash + REMAP_CONFIG_OFFSET;
    const uint32_t magic = FLASH_CONFIG_MAGIC;
    memset(page, 0, FLASH_SECTOR_SIZE);
    memcpy(page, &magic, 4);
    RemapConfig old = *remap_get_config();
    old.keymap_keyboard[0] = 0xe4;
    old.brightness = .625f;
    old.anim_speed = 0x1234;
    memcpy(page + 4, &old, 44); // 1.0.0
    remap_init();
    assert(!memcmp(&old, remap_get_config(), 52));
    assert(led == .625f);
    old.start_protection_ms = 500;
    old.start_macro_enabled = true;
    old.start_macro_trigger_key = 0xe2;
    old.start_macro_password[1] = 0;
    memcpy(page + 4, &old, 52); // 1.1.0
    remap_init();
    assert(!memcmp(&old, remap_get_config(), 52));
    assert(!writes);
    const uint8_t cmd[] = {5,2,0x45,0x67};
    send(cmd, sizeof(cmd), true);
    old.anim_speed = 0x4567;
    assert(!memcmp(page, &magic, 4) && !memcmp(page + 4, &old, 52));
    // A downgrade writes a fresh legacy sector. It overrides the backup.
    memset(page + 4 + 52, 0, FLASH_SECTOR_SIZE - 56);
    page[4] = 17;
    remap_init();
    assert(remap_get_config()->keymap_keyboard[0] == 17);
}

static void commands(void)
{
    fresh();
    uint8_t save[] = {7,0};
    send(save, 2, true);
    assert(writes == 1);
    const uint8_t cmds[][64] = {
        {1,7,0xe0,0xe7,4,5,6,7,8}, {2,7,31,30,4,3,2,1,0},
        {3,21,11,22,33}, {4,1,128}, {5,2,0xaa,0x55}, {8,2,0,250},
        {9,6,1,0xe2,9,8,0,1}
    };
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); ++i) {
        send(cmds[i], 64, true);
        unsigned before = writes;
        send(cmds[i], 64, true);
        send(save, 2, true);
        assert(writes == before);
    }
    remap_init();
    uint8_t wire[64];
    remap_get_raw_config(wire, 64);
    assert(!memcmp(wire, cmds[0]+2, 7) && !memcmp(wire+7, cmds[1]+2, 7));
    assert(!memcmp(wire+14, cmds[2]+2, 21));
    assert(wire[35] == 0 && led == 128.0f / 255);
    assert(wire[40] == 0x55 && wire[41] == 0xaa && wire[42] == 250 && !wire[43]);
    assert(!memcmp(wire+44, cmds[6]+2, 6));
    for (unsigned i = 50; i < 64; ++i) assert(!wire[i]);
    unsigned before = writes;
    const uint8_t bad[][64] = {
        {9,6,0,4,1,2,3,10}, {9,6,2,4,0,0,0,0}, {8,2,0,111}, {2,7,2,2,3,4,5,6,32},
        {1,6}, {3,20}, {4,2}, {5,3}, {6,1}, {7,1}, {9,7}, {0x42,1}
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        send(bad[i], 64, false);
    for (uint16_t n = 0; n < 8; ++n) send(cmds[6], n, false);
    send(save, 2, true);
    assert(before == writes && !memcmp(wire, remap_get_config(), 52));
    const uint8_t restore[] = {6,0};
    send(restore, 2, true);
    remap_init();
    assert(!remap_get_config()->start_macro_enabled);
    assert(remap_get_config()->anim_speed == DEFAULT_ANIM_SPEED);
    assert(led == (float)DEFAULT_BRIGHTNESS);
}

static void zero_trigger(void)
{
    fresh();
    const uint8_t on[] = {9,6,1,0,1,2,3,4};
    const uint8_t off[] = {9,6,0,0,0,0,0,0};
    send(on, sizeof(on), true);
    remap_init();
    const RemapConfig *cfg = remap_get_config();
    assert(cfg->start_macro_enabled && cfg->start_macro_trigger_key == HID_KEY_TAB);
    send(off, sizeof(off), true);
    assert(!cfg->start_macro_enabled && cfg->start_macro_trigger_key == HID_KEY_TAB);
    assert(!memcmp(cfg->start_macro_password, off + 4, 4));
    RemapConfig expected = *cfg;
    remap_init();
    assert(!memcmp(cfg, &expected, sizeof(expected)));

    // A tagged 1.2.2 record with a zero trigger and four zeros is valid.
    // Only untagged, zero-filled 1.0 padding should acquire default digits.
    RemapConfig old = expected;
    old.start_macro_trigger_key = 0;
    assert(config_store_save(REMAP_CONFIG_OFFSET, REMAP_BACKUP_OFFSET, &old, sizeof(old)));
    unsigned before = writes;
    remap_init();
    assert(!memcmp(cfg, &expected, sizeof(expected)) && writes == before);
    old.start_macro_enabled = true;
    assert(config_store_save(REMAP_CONFIG_OFFSET, REMAP_BACKUP_OFFSET, &old, sizeof(old)));
    remap_init();
    assert(cfg->start_macro_enabled && cfg->start_macro_trigger_key == HID_KEY_TAB);
    assert(!memcmp(cfg->start_macro_password, off + 4, 4));
}

static void power_loss(void)
{
    fresh();
    const uint8_t old[] = {4,1,80}, next[] = {4,1,200};
    send(old, sizeof(old), true);
    RemapConfig initial = *remap_get_config();
    uint8_t page[FLASH_PAGE_SIZE];
    memcpy(page, test_flash + REMAP_CONFIG_OFFSET, sizeof(page));
    for (unsigned slot = 0; slot < 2; ++slot) {
        fail_offset = slot ? REMAP_CONFIG_OFFSET : REMAP_BACKUP_OFFSET;
        for (limit = 0; limit < FLASH_PAGE_SIZE; ++limit) {
            memcpy(test_flash + REMAP_CONFIG_OFFSET, page, sizeof(page));
            memset(test_flash + REMAP_BACKUP_OFFSET, 0xff, sizeof(page));
            send(next, sizeof(next), false);
            assert(!memcmp(&initial, remap_get_config(), sizeof(initial)));
            assert(led == initial.brightness);
            remap_init();
            assert(!memcmp(&initial, remap_get_config(), sizeof(initial)));
        }
    }
    fail_offset = 0;
    send(next, sizeof(next), true);
    remap_init();
    assert(led == 200.0f / 255);
    test_flash[REMAP_CONFIG_OFFSET + 4] ^= 8; // CRC mismatch
    remap_init();
    assert(!memcmp(&initial, remap_get_config(), sizeof(initial)));
    test_flash[REMAP_BACKUP_OFFSET + 4] ^= 8;
    remap_init();
    assert(led == (float)DEFAULT_BRIGHTNESS);
}

static void mode(void)
{
    fresh();
    const uint32_t keyboard = 1, gamepad = 2;
    uint32_t loaded = 0;
    assert(!config_store_load(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &loaded, 4));
    assert(config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &gamepad, 4));
    fail_offset = SYSTEM_CONFIG_OFFSET;
    limit = 80;
    assert(!config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &keyboard, 4));
    assert(config_store_load(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &loaded, 4));
    assert(loaded == gamepad);
    fail_offset = 0;
    assert(config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &keyboard, 4));
    assert(config_store_load(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &loaded, 4));
    assert(loaded == keyboard);
    assert(!config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_CONFIG_OFFSET, &gamepad, 4));
    assert(!config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &gamepad, 53));
    test_binary_end = test_flash + SYSTEM_BACKUP + 1;
    assert(!config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP, &gamepad, 4));
}

int main(void)
{
    legacy();
    commands();
    zero_trigger();
    power_loss();
    mode();
    puts("PASS: legacy upgrades, 0x01..09, no-op saves, mode, CRC and 512 interrupted writes");
    return 0;
}
