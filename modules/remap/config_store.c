#include "config_store.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include <string.h>

// Older firmware filled the page with zeros after the configuration
typedef struct {
    uint32_t magic;
    uint8_t payload[52];
    uint32_t tag, crc;
    uint8_t padding[FLASH_PAGE_SIZE - 68];
    uint32_t end;
} Page;

_Static_assert(sizeof(Page) == FLASH_PAGE_SIZE, "Configuration must fit in one page");
static Page staging;

static bool valid_offset(uint32_t offset)
{
    extern uint8_t __flash_binary_end;
    return !(offset % FLASH_SECTOR_SIZE) &&
           offset <= PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE &&
           (uintptr_t)&__flash_binary_end <= XIP_BASE + offset;
}

static uint32_t checksum(const Page *page)
{
    const uint8_t *bytes = (const uint8_t *)page;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < offsetof(Page, crc); ++i) {
        crc ^= bytes[i];
        for (int j = 0; j < 8; ++j)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

static const Page *read_page(uint32_t offset, size_t size, bool allow_legacy)
{
    const Page *page = (const Page *)(XIP_BASE + offset);
    if (page->magic != FLASH_CONFIG_MAGIC) return NULL;
    if (page->tag == (0x50480100u | size) && page->end == ~page->tag &&
        page->crc == checksum(page))
        return page;
    if (!allow_legacy) return NULL;
    const uint8_t *bytes = (const uint8_t *)page;
    for (size_t i = sizeof(page->magic) + size; i < sizeof(Page); ++i)
        if (bytes[i]) return NULL;
    return page;
}

static bool write_page(uint32_t offset, const void *value, size_t size)
{
    memset(&staging, 0, sizeof(staging));
    staging.magic = FLASH_CONFIG_MAGIC;
    memcpy(staging.payload, value, size);
    staging.tag = 0x50480100u | (uint32_t)size;
    staging.crc = checksum(&staging);
    staging.end = ~staging.tag;

    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
    flash_range_program(offset, (const uint8_t *)&staging, sizeof(staging));
    restore_interrupts(ints);
    return !memcmp((const void *)(XIP_BASE + offset), &staging, sizeof(staging));
}

bool config_store_load(uint32_t primary, uint32_t backup, void *value, size_t size)
{
    return config_store_load_versioned(primary, backup, value, size, NULL);
}

bool config_store_load_versioned(uint32_t primary, uint32_t backup, void *value,
                                 size_t size, bool *legacy)
{
    if (!size || size > sizeof(staging.payload) || primary == backup ||
        !valid_offset(primary) || !valid_offset(backup)) return false;
    const Page *page = read_page(primary, size, true);
    if (!page) page = read_page(backup, size, false);
    if (!page) return false;
    if (legacy) *legacy = page->tag == 0;
    memcpy(value, page->payload, size);
    return true;
}

bool config_store_save(uint32_t primary, uint32_t backup, const void *value, size_t size)
{
    if (!size || size > sizeof(staging.payload) || primary == backup ||
        !valid_offset(primary) || !valid_offset(backup)) return false;
    const Page *old = read_page(primary, size, true);
    if (old) {
        if (!memcmp(old->payload, value, size)) return true;
        // Back up the current configuration before erasing the primary sector
        const Page *copy = read_page(backup, size, false);
        if ((!copy || memcmp(copy->payload, old->payload, size)) &&
            !write_page(backup, old->payload, size)) return false;
    }
    return write_page(primary, value, size);
}
