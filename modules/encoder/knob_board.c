#include "knobs.h"
#include "knob_store.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/flash.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "config.h"
#include <string.h>

_Static_assert(ENCODER_Y_PIN_B == ENCODER_Y_PIN_A + 1 &&
               ENCODER_X_PIN_A == ENCODER_Y_PIN_A + 2 &&
               ENCODER_X_PIN_B == ENCODER_Y_PIN_A + 3, "Need four contiguous pins");

enum { RING_BITS = 14, WORDS = (1u << RING_BITS) / 4 };
// 每个字存 8 次 GP7~10 采样，低位在先
// 1 MHz 采样，16 KiB 环形缓冲区可存 32.768 ms
static volatile uint32_t ring[WORDS] __attribute__((aligned(1u << RING_BITS)));
static PIO pio;
static uint sm, dma, offset;
static uint32_t consumed, sample_us, previous;
static uint32_t stall_mask;

static uint8_t levels(void)
{
    return (gpio_get_all() >> ENCODER_Y_PIN_A) & 15u;
}

static void start_capture(void)
{
    pio_sm_clear_fifos(pio, sm);
    pio_sm_restart(pio, sm);
    pio_sm_exec(pio, sm, pio_encode_jmp(offset));
    pio->fdebug = stall_mask;
    consumed = 0;
    sample_us = 0;
    previous = levels() * 0x11111111u;
    dma_channel_set_write_addr(dma, ring, false);
    dma_channel_set_trans_count(dma, UINT32_MAX, true);
    pio_sm_set_enabled(pio, sm, true);
}

void knob_board_resync(void)
{
    pio_sm_set_enabled(pio, sm, false);
    dma_channel_abort(dma);
    start_capture();
    knobs_gap(previous & 15, sample_us);
}

void knob_board_init(void)
{
    const uint16_t instruction = pio_encode_in(pio_pins, 4);
    const struct pio_program program = {
        .instructions = &instruction, .length = 1, .origin = -1
    };
    bool ok = pio_claim_free_sm_and_add_program_for_gpio_range(
        &program, &pio, &sm, &offset, ENCODER_Y_PIN_A, 4, true);
    hard_assert(ok);
    for (uint pin = ENCODER_Y_PIN_A; pin <= ENCODER_X_PIN_B; ++pin) {
        pio_gpio_init(pio, pin);
        gpio_pull_up(pin);
    }
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_wrap(&cfg, offset, offset);
    sm_config_set_in_pins(&cfg, ENCODER_Y_PIN_A);
    sm_config_set_in_shift(&cfg, true, true, 32);
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&cfg, clock_get_hz(clk_sys) / 1000000.0f);
    pio_sm_init(pio, sm, offset, &cfg);
    stall_mask = 1u << (PIO_FDEBUG_RXSTALL_LSB + sm);
    dma = dma_claim_unused_channel(true);
    dma_channel_config channel = dma_channel_get_default_config(dma);
    channel_config_set_transfer_data_size(&channel, DMA_SIZE_32);
    channel_config_set_read_increment(&channel, false);
    channel_config_set_write_increment(&channel, true);
    channel_config_set_ring(&channel, true, RING_BITS);
    channel_config_set_dreq(&channel, pio_get_dreq(pio, sm, false));
    dma_channel_configure(dma, &channel, ring, &pio->rxf[sm], 0, false);
    start_capture();
    knobs_init(previous & 15, sample_us);
}

void knob_board_update(bool gamepad)
{
    knobs_poll(time_us_32());
    uint32_t remaining = dma_channel_hw_addr(dma)->transfer_count;
    uint32_t available = UINT32_MAX - remaining - consumed;
    // DMA 计数耗尽、缓冲区将满或 PIO 停顿时重新同步
    if (!remaining || available >= WORDS - 256 || (pio->fdebug & stall_mask)) {
        knob_board_resync();
        return;
    }
    // 限制每轮处理量，留出 USB 轮询时间
    if (available > 128) available = 128;
    __dmb();
    while (available--) {
        uint32_t word = ring[consumed++ & (WORDS - 1)];
        if (word != previous) {
            for (unsigned i = 0; i < 8; ++i, word >>= 4) {
                uint8_t pins = word & 15;
                if (pins == (previous & 15)) continue;
                previous = pins * 0x11111111u;
                knobs_sample(pins, sample_us + i, gamepad);
            }
        }
        sample_us += 8;
        // 只处理到当前字的最后一个采样点，下一点可能有换向边沿
        if (!(sample_us & 127)) knobs_sample(previous & 15, sample_us - 1u, gamepad);
    }
}

static uint32_t slot_offset(unsigned slot)
{
    return REMAP_CONFIG_OFFSET - (slot + 1) * FLASH_SECTOR_SIZE;
}

void knob_slot_read(unsigned slot, void *data, unsigned size)
{
    memcpy(data, (const void *)(XIP_BASE + slot_offset(slot)), size);
}

bool knob_slot_write(unsigned slot, const void *data, unsigned size)
{
    if (slot > 1 || size > FLASH_PAGE_SIZE) return false;
    extern uint8_t __flash_binary_end;
    if ((uintptr_t)&__flash_binary_end > XIP_BASE + slot_offset(1)) return false;
    uint8_t page[FLASH_PAGE_SIZE] = {0};
    memcpy(page, data, size);
    uint32_t offset_bytes = slot_offset(slot);
    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(offset_bytes, FLASH_SECTOR_SIZE);
    flash_range_program(offset_bytes, page, sizeof(page));
    restore_interrupts(ints);
    return true;
}
