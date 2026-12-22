#pragma once
#include <stdint.h>
#include <stddef.h>
#define PICO_FLASH_SIZE_BYTES (2u << 20)
#define FLASH_PAGE_SIZE 256u
#define FLASH_SECTOR_SIZE (1u << 12)
extern uint8_t *test_binary_end;
extern uint8_t test_flash[PICO_FLASH_SIZE_BYTES];
#define XIP_BASE ((uintptr_t)test_flash)
#define __flash_binary_end (*test_binary_end)
void flash_range_erase(uint32_t offset, size_t size);
void flash_range_program(uint32_t offset, const uint8_t *data, size_t size);
