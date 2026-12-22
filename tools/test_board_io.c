// Run with python tools/test_firmware.py. Mock clock, PIO FIFO and DMA only.
#include "modules/usb/usb_descriptors.h"
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned uint;
typedef unsigned PIO;
enum { TUSB_DESC_STRING = 3, BUTTON_COUNT = 7, NUM_PIXELS = 150, DEFAULT_ANIM_SPEED = 100 };
typedef struct { uint8_t r, g, b; } RGBColor;
typedef struct {
    uint16_t anim_speed;
    RGBColor button_colors[BUTTON_COUNT];
} RemapConfig;
static RemapConfig cfg;
static const RemapConfig *remap_get_config(void) { return &cfg; }
static void update_button_leds(uint32_t buttons);

static size_t board_usb_get_serial(uint16_t *str, size_t cap)
{
    assert(cap >= 1);
    str[0] = 'X';
    return 1;
}

static bool busy, empty;
static uint32_t clock_us;
static unsigned transfers;
static const uint32_t *in_flight;
static uint32_t time_us_32(void) { return clock_us; }
static bool dma_channel_is_busy(int channel) { (void)channel; return busy; }
static bool pio_sm_is_tx_fifo_empty(PIO unit, uint machine)
{
    (void)unit;
    (void)machine;
    return empty;
}
static void dma_channel_set_read_addr(int channel, const void *src, bool trigger)
{
    (void)channel;
    assert(!busy && trigger);
    ++transfers;
    in_flight = src;
    busy = true;
    empty = false;
}

#include "board_impl.h"

static void usb(void)
{
    for (uint8_t i = 0; i <= STRID_HID_RAWHID; ++i) {
        const uint16_t *s = tud_descriptor_string_cb(i, 0x409);
        assert(s && s[0] >> 8 == TUSB_DESC_STRING && (s[0] & 255) > 2);
    }
    assert(!tud_descriptor_string_cb(8, 0x409));
    assert(!tud_descriptor_string_cb(255, 0x409));
    const char *saved = string_desc_arr[STRID_HID_MOUSE];
    string_desc_arr[STRID_HID_MOUSE] = NULL;
    assert(!tud_descriptor_string_cb(STRID_HID_MOUSE, 0x409));
    string_desc_arr[STRID_HID_MOUSE] = saved;

    // Parse the short report items and independently count both directions.
    unsigned count = 0, size = 0, in = 0, out = 0;
    for (size_t i = 0; i < sizeof(desc_hid_keyboard);) {
        uint8_t tag = desc_hid_keyboard[i++];
        unsigned n = tag & 3;
        assert(n < 3 && i + n <= sizeof(desc_hid_keyboard));
        if (tag == 0x75) size = desc_hid_keyboard[i];
        if (tag == 0x95) count = desc_hid_keyboard[i];
        if (tag == 0x81) in += count * size;
        if (tag == 0x91) out += count * size;
        assert(tag != 0x85);
        i += n;
    }
    assert(in == sizeof(PhacKeyboardReport) * 8 && in == 96 && out == 8);
}

static void leds(void)
{
    (void)offset;
    clock_us = UINT32_MAX - 100;
    clear_pixels();
    ws2812_service();
    assert(transfers == 1 && in_flight[1] == 0);
    set_button_color(1, 255, 0, 0);
    ws2812_service();
    assert(transfers == 1 && in_flight[1] == 0);
    busy = false;
    ws2812_service();
    assert(transfers == 1 && in_flight[1] == 0);
    empty = true;
    ws2812_service();
    clock_us += 349;
    set_button_color(1, 0, 255, 0);
    ws2812_service();
    assert(transfers == 1 && in_flight[1] == 0);
    clock_us++;
    ws2812_service();
    assert(transfers == 2 && in_flight[1] == 0xff000000u);

    init_animation();
    cfg.anim_speed = 10;
    cfg.button_colors[0].r = 255;
    update_animation(1);
    assert(pixel_buffer[1] == 0x00ff0000u);
    clock_us += 5000;
    update_animation(0);
    assert(!pixel_buffer[1] && !anim_state.t);
    clock_us += 95000;
    update_animation(0);
    assert(anim_state.t);
    uint t = anim_state.t;
    cfg.anim_speed = 0;
    clock_us += 9999;
    update_animation(0);
    assert(anim_state.t == t);
    ++clock_us;
    update_animation(0);
    assert(anim_state.t != t);
}

int main(void)
{
    usb();
    leds();
    puts("PASS: USB names, keyboard bit counts, DMA isolation, latch timing and LEDs");
    return 0;
}
