// RAM-only PH-AC logic capture. No remap, Flash writes or game input reports.
#include <string.h>
#include "bsp/board_api.h"
#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "config.h"
#include "usb_descriptors.h"

#if !PICO_NO_FLASH
#error "The encoder scope must run from RAM"
#endif
_Static_assert(ENCODER_Y_PIN_B == ENCODER_Y_PIN_A + 1 &&
               ENCODER_X_PIN_A == ENCODER_Y_PIN_A + 2 &&
               ENCODER_X_PIN_B == ENCODER_Y_PIN_A + 3, "Need four contiguous pins");

// Single producer on core 1, single consumer on core 0.
#define RING_SIZE (1u << 15)
#define GAP 0x10u
static uint32_t ring[RING_SIZE];
static volatile uint32_t head, tail, dropped, stalls;

typedef struct {
    char magic[4];
    uint16_t sequence;
    uint8_t count, reserved;
    uint32_t dropped, stalls;
    uint32_t samples[12]; // [31:5] microseconds, [4] gap, [3:0] XB XA YB YA
} ScopeReport;
_Static_assert(sizeof(ScopeReport) == CFG_TUD_HID_EP_BUFSIZE, "Bad Raw HID size");

static void capture(void)
{
    // One IN per microsecond. Shift right so the oldest sample is the low nibble.
    PIO pio = pio0;
    const uint sm = 0;
    const uint16_t instruction = pio_encode_in(pio_pins, 4);
    const struct pio_program program = {
        .instructions = &instruction, .length = 1, .origin = -1
    };
    uint offset = pio_add_program(pio, &program);
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_wrap(&cfg, offset, offset);
    sm_config_set_in_pins(&cfg, ENCODER_Y_PIN_A);
    sm_config_set_in_shift(&cfg, true, true, 32);
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&cfg, clock_get_hz(clk_sys) / 1000000.0f);
    pio_sm_init(pio, sm, offset, &cfg);
    uint32_t tick = 0, last = 0, gap = GAP;
    const uint32_t stall_mask = 1u << (PIO_FDEBUG_RXSTALL_LSB + sm);
    pio_sm_set_enabled(pio, sm, true);
    for (;;) {
        uint32_t word = pio_sm_get_blocking(pio, sm);
        if (pio->fdebug & stall_mask) {
            pio->fdebug = stall_mask;
            stalls++;
            gap = GAP;
        }
        for (int i = 0; i < 8; i++, tick++, word >>= 4) {
            uint32_t pins = word & 15;
            bool changed = pins != last;
            last = pins;
            // Include a baseline and periodic snapshots, even when completely idle.
            if (!changed && !gap && (tick & 0x3fff)) continue;
            uint32_t pos = head;
            if (pos - tail == RING_SIZE) {
                if (changed) dropped++;
                gap = GAP;
                continue;
            }
            __dmb();
            ring[pos & (RING_SIZE - 1)] = (tick << 5) | gap | pins;
            __dmb();
            head = pos + 1;
            gap = 0;
        }
    }
}

static void stream(void)
{
    static uint16_t sequence;
    if (!tud_hid_n_ready(INTERFACE_RAWHID)) return;
    uint32_t start = tail;
    uint32_t n = head - start;
    if (!n) return;
    __dmb();
    ScopeReport report = {
        .magic = "PHR1", .sequence = sequence, .dropped = dropped, .stalls = stalls
    };
    report.count = MIN(n, count_of(report.samples));
    for (uint i = 0; i < report.count; i++)
        report.samples[i] = ring[(start + i) & (RING_SIZE - 1)];
    if (tud_hid_n_report(INTERFACE_RAWHID, 0, &report, sizeof(report))) {
        __dmb();
        tail = start + report.count;
        sequence++;
    }
}

uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t id, hid_report_type_t type,
                               uint8_t *buffer, uint16_t len)
{
    return 0;
}

void tud_hid_set_report_cb(uint8_t itf, uint8_t id, hid_report_type_t type,
                           const uint8_t *data, uint16_t len)
{
    if (itf == INTERFACE_RAWHID && type == HID_REPORT_TYPE_OUTPUT &&
        len >= 8 && !memcmp(data, "PHR1EXIT", 8)) {
        tud_disconnect();
        watchdog_reboot(0, 0, 100);
        while (true) tight_loop_contents();
    }
}

int main(void)
{
    board_init();
    for (uint pin = ENCODER_Y_PIN_A; pin <= ENCODER_X_PIN_B; pin++) {
        pio_gpio_init(pio0, pin);
        gpio_pull_up(pin);
    }
    tusb_rhport_init_t dev = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO};
    tusb_init(BOARD_TUD_RHPORT, &dev);
    if (board_init_after_tusb) board_init_after_tusb();
    multicore_launch_core1(capture);
    for (;;) {
        tud_task();
        stream();
    }
}
