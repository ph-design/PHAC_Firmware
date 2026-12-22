#ifndef WS2812_H
#define WS2812_H

#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "ws2812.pio.h"

#ifndef NUM_PIXELS
#define NUM_PIXELS 150
#endif

#ifndef WS2812_PIN
#define WS2812_PIN 11
#endif

void ws2812_init(void);
void ws2812_cleanup(void);

void set_button_color(uint index, uint8_t r, uint8_t g, uint8_t b);
void ws2812_set_brightness(float brightness);
void clear_pixels(void);

// Non-blocking LED update
void ws2812_service(void);

void pattern_rainbow(uint t);
void pattern_black(uint t);


#endif
