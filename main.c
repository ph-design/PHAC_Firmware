#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "bsp/board_api.h"
#include "tusb.h"
#include "modules/usb/usb_descriptors.h"
#include "hardware/gpio.h"
#include "pico/bootrom.h"
#include "hardware/flash.h"
#include "modules/encoder/knob_output.h"
#include "modules/encoder/knobs.h"
#include "modules/debounce/debounce.h"
#include "modules/rgb/ws2812.h"
#include "modules/remap/remap.h"
#include "modules/remap/config_store.h"
#include "ws2812.pio.h"
#include "config.h"

//--------------------------------------------------------------------+
// Hardware Configuration
//--------------------------------------------------------------------+

// System operation modes
typedef enum
{
	MODE_BOOTLOADER,
	MODE_KEYBOARD,
	MODE_GAMEPAD
} SystemMode;

typedef struct
{
	DebounceState debounce;
	uint8_t button_pins[BUTTON_COUNT];
} AppState;

typedef struct
{
	uint t;
	int dir;
	uint pattern_index;
	uint32_t last_update;
	bool pattern_changed;
} AnimationState;

// USB interface IDs
enum
{
	ITF_KEYBOARD = 0,
	ITF_MOUSE = 1,
	ITF_GAMEPAD = 2,
	ITF_GENERIC = 3,
};

// LED blink rates
enum
{
	BLINK_KEYBOARD_MODE = 500,
	BLINK_GAMEPAD_MODE = 200,
	BLINK_NOT_MOUNTED = 250,
	BLINK_MOUNTED = 1000,
	BLINK_SUSPENDED = 2500,
};


static uint32_t blink_interval_ms = BLINK_NOT_MOUNTED;
static bool led_state = false;
static PhacKeyboardReport last_keyboard;
static bool keyboard_dirty = true;
static bool release_keyboard, release_gamepad;

void led_blinking_task(void);

// Raw HID response queue
_Static_assert(sizeof(RemapConfig) == 52, "Unexpected PH-AC config ABI");
_Static_assert(CFG_TUD_HID_EP_BUFSIZE == 64, "Unexpected Raw HID size");
enum { REPLY_COUNT = 8 };
static uint8_t replies[REPLY_COUNT][CFG_TUD_HID_EP_BUFSIZE];
static unsigned reply_head, reply_count;

//--------------------------------------------------------------------+
// Globals
//--------------------------------------------------------------------+

// Application state and keymap
static AppState app = {
	.button_pins = {
		BTN_BTA,
		BTN_BTB,
		BTN_BTC,
		BTN_BTD,
		BTN_FXL,
		BTN_START,
		BTN_FXR}};

static SystemMode current_mode = MODE_KEYBOARD;

// START button protection and macro state
typedef struct
{
	uint32_t press_start_time, last_click_time, macro_step_time, macro_started, tap_time;
	uint8_t click_count, macro_step, pending_taps, taps_left;
	bool is_pressed, consumed, macro_executing, tap_held;
} StartButtonState;

static StartButtonState start_state;

#define START_MASK (1u << 5)
#define START_INDEX 5
#define CLICK_INTERVAL_MS 300
#define MACRO_TRIGGER_CLICKS 3
#define MACRO_STEP_DELAY_MS 50
#define MACRO_STEP_TIMEOUT_MS 200
#define MACRO_TIMEOUT_MS 1000
#define TAP_HOLD_MS 24u
#define TAP_GAP_MS 12u
#define MACRO_STEPS 10 // Press and release for trigger and 4 digits

static AnimationState anim_state = {
	.t = 0,
	.dir = 1,
	.pattern_index = 0,
	.last_update = 0,
	.pattern_changed = true};

typedef void (*pattern_func)(uint t);

static const int button_led_map[BUTTON_COUNT] = {
	1, // A -> LED1
	2, // B -> LED2
	3, // C -> LED3
	4, // D -> LED4
	6, // fxL -> LED6
	0, // START -> LED0
	5  // fxR -> LED5
};

const struct
{
	pattern_func pat;
	const char *name;
} pattern_table[] = {
	//{pattern_rainbow, "Rainbow"},
	{pattern_black, "Black"},
};
const uint pattern_count = sizeof(pattern_table) / sizeof(pattern_table[0]);

//--------------------------------------------------------------------+
// HID tasks
void hid_task(void);
static void cancel_start_macro(void);

SystemMode load_system_mode(void);
bool save_system_mode(SystemMode mode);

static void handle_rawhid_response(void);
static uint32_t read_buttons(void);
void init_animation(void);
void update_animation(uint32_t btn_state);
void update_button_leds(uint32_t btn_state);

//--------------------------------------------------------------------+
// Main application
//---------------------------------------------------------------------
int main(void)
{
	// Hardware initialization
	board_init();
	tusb_rhport_init_t dev_init = {
		.role = TUSB_ROLE_DEVICE,
		.speed = TUSB_SPEED_AUTO};
	tusb_init(BOARD_TUD_RHPORT, &dev_init);
	if (board_init_after_tusb)
	{
		board_init_after_tusb();
	}
	current_mode = load_system_mode();

	// Initialize buttons with debouncing
	debounce_init(&app.debounce, app.button_pins);
	debounce_set_mode(&app.debounce, ASYM_EAGER_DEFER_PK);

	sleep_ms(10); // Initial debounce delay
	bool mode_changed = false;
	SystemMode new_mode = current_mode;

	if (!gpio_get(BTN_START))
	{
		reset_usb_boot(0, 0); // Enter bootloader without saving
	}
	else
	{
		// Check mode selection buttons
		if (!gpio_get(BTN_BTA))
		{
			new_mode = MODE_KEYBOARD;
			mode_changed = true;
		}
		else if (!gpio_get(BTN_BTB))
		{
			new_mode = MODE_GAMEPAD;
			mode_changed = true;
		}

		if (mode_changed && new_mode != current_mode)
		{
			if (save_system_mode(new_mode)) current_mode = new_mode;
		}
	}

	knob_board_init();

	// Initialize ws2812
	ws2812_init();
	remap_init();
	init_animation();

	while (1)
	{
		knob_board_update(current_mode == MODE_GAMEPAD);
		tud_task();
		handle_rawhid_response();
		led_blinking_task();
		debounce_update(&app.debounce);
		hid_task();

		update_animation(read_buttons());
		ws2812_service();
	}
}

//--------------------------------------------------------------------+
// HID implementation
//---------------------------------------------------------------------
static uint32_t read_buttons(void)
{
	return debounce_get_states(&app.debounce);
}

//--------------------------------------------------------------------+
// START Button Protection and Macro Implementation
//---------------------------------------------------------------------

static void cancel_start_macro(void)
{
	// Wait for START release
	bool pressed = start_state.is_pressed;
	start_state = (StartButtonState){.is_pressed = pressed, .consumed = pressed};
	keyboard_dirty = true;
}

static uint32_t process_start_button(uint32_t btn)
{
	const RemapConfig *config = remap_get_config();
	uint32_t now = board_millis();
	bool pressed = (btn & START_MASK) != 0;
	bool enabled = current_mode == MODE_KEYBOARD && config->start_macro_enabled &&
		config->start_macro_trigger_key;
	StartButtonState *s = &start_state;

	// Check timeout even when USB is busy
	if (s->macro_executing && (now - s->macro_step_time >= MACRO_STEP_TIMEOUT_MS ||
								now - s->macro_started >= MACRO_TIMEOUT_MS))
		cancel_start_macro();
	if (s->taps_left && now - s->tap_time >= MACRO_STEP_TIMEOUT_MS)
	{
		// Keep the new click count
		s->taps_left = 0;
		s->tap_held = false;
		keyboard_dirty = true;
	}

	if (!pressed && s->is_pressed)
	{
		if (!s->consumed && s->click_count && config->keymap_keyboard[START_INDEX] &&
			now - s->press_start_time >= config->start_protection_ms)
			++s->pending_taps;
		s->is_pressed = s->consumed = false;
	}

	// Send pending START clicks after the triple-click interval
	if (s->click_count && now - s->last_click_time >= CLICK_INTERVAL_MS)
	{
		s->taps_left = s->pending_taps;
		s->pending_taps = s->click_count = 0;
		s->tap_time = now - TAP_GAP_MS;
		s->tap_held = false;
	}

	if (pressed && !s->is_pressed)
	{
		s->is_pressed = true;
		s->press_start_time = now;
		s->consumed = s->macro_executing;
		if (enabled && !s->consumed)
		{
			s->last_click_time = now;
			if (++s->click_count == MACRO_TRIGGER_CLICKS)
			{
				s->pending_taps = s->taps_left = s->click_count = 0;
				s->tap_held = false;
				s->consumed = s->macro_executing = true;
				s->macro_step = 0;
				s->macro_started = s->macro_step_time = now;
			}
		}
	}

	if (s->consumed || s->click_count || s->taps_left ||
		now - s->press_start_time < config->start_protection_ms)
		return btn & ~START_MASK;
	return btn;
}

static uint8_t modifier_bit(uint8_t key)
{
	return key >= 0xe0 && key <= 0xe7 ? (uint8_t)(1u << (key - 0xe0)) : 0;
}

static bool keyboard_contains(const PhacKeyboardReport *report, uint8_t key)
{
	uint8_t bit = modifier_bit(key);
	return bit ? (report->modifiers & bit) != 0 :
		memchr(report->keys, key, sizeof(report->keys)) != NULL;
}

static bool keyboard_add(PhacKeyboardReport *report, uint8_t key)
{
	if (!key || keyboard_contains(report, key)) return false;
	uint8_t bit = modifier_bit(key);
	if (bit) report->modifiers |= bit;
	else
	{
		uint8_t *slot = memchr(report->keys, 0, sizeof(report->keys));
		if (!slot) return false;
		*slot = key;
	}
	return true;
}

// Wait for release if the same key is already pressed
static bool overlay_key(PhacKeyboardReport *report, uint8_t key, bool held, bool due)
{
	if (keyboard_contains(report, key)) return false;
	if (held)
	{
		if (due) return true;
		keyboard_add(report, key);
		return false;
	}
	if (!due || keyboard_contains(&last_keyboard, key)) return false;
	return keyboard_add(report, key);
}

static bool update_start_macro(PhacKeyboardReport *report, uint32_t now)
{
	if (!start_state.macro_executing) return false;
	const RemapConfig *config = remap_get_config();
	unsigned index = start_state.macro_step / 2;
	uint8_t key = config->start_macro_trigger_key;
	if (index)
	{
		uint8_t digit = config->start_macro_password[index - 1];
		key = digit ? HID_KEY_KEYPAD_1 + digit - 1 : HID_KEY_KEYPAD_0;
	}
	return overlay_key(report, key, (start_state.macro_step & 1) != 0,
		now - start_state.macro_step_time >= MACRO_STEP_DELAY_MS);
}

static void send_keyboard_report(uint32_t btn)
{
	if (!tud_hid_n_ready(ITF_KEYBOARD)) return;
	const RemapConfig *config = remap_get_config();
	PhacKeyboardReport report = {0};
	for (unsigned i = 0; i < BUTTON_COUNT; ++i)
		if (btn & (1u << i)) keyboard_add(&report, config->keymap_keyboard[i]);

	uint32_t now = board_millis();
	bool advance = update_start_macro(&report, now);
	bool replay = start_state.taps_left && overlay_key(&report, config->keymap_keyboard[START_INDEX],
		start_state.tap_held, now - start_state.tap_time >= (start_state.tap_held ? TAP_HOLD_MS : TAP_GAP_MS));
	bool force = knob_keyboard_merge_n(report.keys, sizeof(report.keys));
	if (!advance && !replay && !force && !keyboard_dirty &&
		!memcmp(&last_keyboard, &report, sizeof(report))) return;
	if (!tud_hid_n_report(ITF_KEYBOARD, 0, &report, sizeof(report))) return;

	last_keyboard = report;
	keyboard_dirty = false;
	knob_keyboard_sent();
	if (replay)
	{
		start_state.tap_time = now;
		if (start_state.tap_held) --start_state.taps_left;
		start_state.tap_held = !start_state.tap_held;
	}
	if (advance)
	{
		start_state.macro_step_time = now;
		if (++start_state.macro_step == MACRO_STEPS)
		{
			start_state.macro_executing = false;
			start_state.macro_step = 0;
		}
	}
}

static void handle_keyboard_mouse_mode(uint32_t btn_state)
{
	send_keyboard_report(process_start_button(btn_state));

	int8_t frame[4];
	if (tud_hid_n_ready(ITF_MOUSE) && knob_mouse_peek(frame) &&
		tud_hid_n_mouse_report(ITF_MOUSE, 0, 0, frame[0], frame[1], frame[2], frame[3]))
		knob_mouse_sent(frame);
}

static void handle_gamepad_mode(uint32_t btn_state)
{
	btn_state = process_start_button(btn_state);
	uint32_t gamepad_buttons = 0;
	const RemapConfig *config = remap_get_config();
	for (int i = 0; i < BUTTON_COUNT; i++)
	{
		if ((btn_state & (1u << i)) && config->keymap_gamepad[i] < 32)
		{
			gamepad_buttons |= (1u << config->keymap_gamepad[i]);
		}
	}

	int8_t axis_x, axis_y;
	knob_gamepad_axes(&axis_x, &axis_y);

	if (tud_hid_n_ready(ITF_GAMEPAD) &&
		tud_hid_n_gamepad_report(ITF_GAMEPAD, 0, axis_x, axis_y, 0, 0, 0, 0, 0, gamepad_buttons))
		knob_gamepad_sent(axis_x, axis_y);
}

static void handle_rawhid_response(void)
{
	if (!reply_count || !tud_hid_n_ready(ITF_GENERIC)) return;
	// Windows requires a full 64-byte report
	if (tud_hid_n_report(ITF_GENERIC, 0, replies[reply_head], sizeof(replies[0])))
	{
		reply_head = (reply_head + 1) % REPLY_COUNT;
		--reply_count;
	}
}

void hid_task(void)
{
	static uint32_t last_us;
	uint32_t now = time_us_32();
	if (now - last_us < 1000) return;
	last_us = (now - last_us < 2000) ? last_us + 1000 : now;

	const uint32_t btn_state = read_buttons();

	if (tud_suspended())
	{
		if (btn_state)
			tud_remote_wakeup();
		return;
	}

	// Release keys and buttons from the previous mode
	static const PhacKeyboardReport released = {0};
	if (release_keyboard && tud_hid_n_ready(ITF_KEYBOARD) &&
		tud_hid_n_report(ITF_KEYBOARD, 0, &released, sizeof(released)))
		release_keyboard = false;
	if (release_gamepad && tud_hid_n_ready(ITF_GAMEPAD) &&
		tud_hid_n_gamepad_report(ITF_GAMEPAD, 0, 0, 0, 0, 0, 0, 0, 0, 0))
		release_gamepad = false;

	knob_output_tick();
	switch (current_mode)
	{
	case MODE_KEYBOARD:
		handle_keyboard_mouse_mode(btn_state);
		break;
	case MODE_GAMEPAD:
		handle_gamepad_mode(btn_state);
		break;
	default:
		break;
	}
}

//--------------------------------------------------------------------+
// Flash storage operations
//---------------------------------------------------------------------
#define SYSTEM_BACKUP_OFFSET (PICO_FLASH_SIZE_BYTES - 6 * FLASH_SECTOR_SIZE)

SystemMode load_system_mode(void)
{
	uint32_t mode;
	if (config_store_load(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP_OFFSET, &mode, sizeof(mode))
		&& (uint8_t)mode == MODE_GAMEPAD) return MODE_GAMEPAD;
	return MODE_KEYBOARD;
}

bool save_system_mode(SystemMode mode)
{
	const uint32_t value = mode;
	return config_store_save(SYSTEM_CONFIG_OFFSET, SYSTEM_BACKUP_OFFSET, &value, sizeof(value));
}

static bool switch_mode(uint8_t mode)
{
	if (mode != MODE_KEYBOARD && mode != MODE_GAMEPAD) return false;
	if (mode == current_mode) return true;
	if (knobs_calibrating() || !save_system_mode((SystemMode)mode)) return false;
	if (current_mode == MODE_KEYBOARD) release_keyboard = true;
	else release_gamepad = true;
	cancel_start_macro();
	start_state = (StartButtonState){0};
	current_mode = (SystemMode)mode;
	knob_output_reset();
	knob_board_resync();
	return true;
}

//--------------------------------------------------------------------+
// USB HID callbacks
//---------------------------------------------------------------------
void tud_mount_cb(void)
{
	blink_interval_ms = BLINK_MOUNTED;
	reply_count = 0;
	cancel_start_macro();
	knob_output_reset();
	knob_board_resync();
}
void tud_umount_cb(void)
{
	reply_count = 0;
	cancel_start_macro();
	knob_output_reset();
	knob_board_resync();
}
void tud_suspend_cb(bool remote_wakeup_en)
{
	(void)remote_wakeup_en;
	cancel_start_macro();
	knob_output_reset();
}
void tud_resume_cb(void)
{
	keyboard_dirty = true;
	knob_output_reset();
	knob_board_resync();
}

uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t report_id,
							   hid_report_type_t report_type, uint8_t *buffer,
							   uint16_t reqlen)
{
	(void)itf;
	(void)report_id;
	(void)report_type;
	(void)buffer;
	(void)reqlen;
	return 0;
}

void tud_hid_set_report_cb(
	uint8_t itf,
	uint8_t report_id,
	hid_report_type_t report_type,
	uint8_t const *buffer,
	uint16_t bufsize)
{
	if (itf != ITF_GENERIC || report_id || report_type != HID_REPORT_TYPE_OUTPUT ||
		!bufsize || bufsize > 64 || reply_count == REPLY_COUNT) return;

	// Reserve a response slot before applying changes
	uint8_t *out = replies[(reply_head + reply_count) % REPLY_COUNT];
	memset(out, 0, sizeof(replies[0]));
	++reply_count;
	out[0] = buffer[0];

	switch (buffer[0])
	{
	case 0x81:
		remap_get_firmware_version(out + 1, 63);
		break;
	case 0x82:
		out[1] = (uint8_t)current_mode;
		remap_get_raw_config(out + 2, 62);
		break;
	case 0x83:
		if (bufsize >= 2 && buffer[1] == MODE_BOOTLOADER)
		{
			cancel_start_macro();
			reset_usb_boot(0, 0);
			return;
		}
		out[1] = (bufsize >= 2 && switch_mode(buffer[1])) ? 0 : 1;
		out[2] = (uint8_t)current_mode;
		break;
	case KNOBS_READ:
	case KNOBS_SAVE:
	case KNOBS_CALIBRATE:
		knobs_command(buffer, bufsize, out, time_us_32());
		if (buffer[0] == KNOBS_SAVE && out[2] == 0) knob_board_resync();
		break;
	default:
	{
		bool ok = !knobs_calibrating() && remap_process_command(buffer, bufsize);
		if (ok)
		{
			if (buffer[0] == 0x01 || buffer[0] == 0x06 || buffer[0] == 0x08 || buffer[0] == 0x09)
				cancel_start_macro();
			if (buffer[0] >= 0x03 && buffer[0] <= 0x06) anim_state.pattern_changed = true;
			knob_board_resync();
		}
		out[0] = ok ? 0 : 1;
		break;
	}
	}
}

void tud_hid_report_complete_cb(uint8_t itf, uint8_t const *report, uint16_t len)
{
	(void)itf;
	(void)report;
	(void)len;
}

void led_blinking_task(void)
{
	static uint32_t start_ms = 0;

	if (board_millis() - start_ms < blink_interval_ms)
		return;
	start_ms = board_millis();

	board_led_write(led_state);
	led_state = !led_state;
}

void init_animation(void)
{
	anim_state.t = 0;
	anim_state.dir = (rand() >> 30) & 1 ? 1 : -1;
	anim_state.pattern_index = rand() % pattern_count;
	anim_state.last_update = time_us_32();
	anim_state.pattern_changed = true;
}

// Update animation and button LEDs
void update_animation(uint32_t btn_state)
{
	static uint32_t previous_buttons;
	uint32_t now = time_us_32();
	unsigned hz = remap_get_config()->anim_speed;
	if (!hz) hz = DEFAULT_ANIM_SPEED;
	if (hz > 200) hz = 200; // 150 LEDs, about 5 ms per frame
	bool tick = now - anim_state.last_update >= 1000000u / hz;
	if (!tick && !anim_state.pattern_changed && btn_state == previous_buttons) return;
	if (tick)
	{
		anim_state.last_update = now;
		if (anim_state.t % 1000 == 0)
		{
			anim_state.pattern_index = (anim_state.pattern_index + 1) % pattern_count;
			anim_state.dir = (rand() >> 30) & 1 ? 1 : -1;
		}
		anim_state.t += anim_state.dir;
	}
	previous_buttons = btn_state;
	anim_state.pattern_changed = false;
	pattern_table[anim_state.pattern_index].pat(anim_state.t);
	update_button_leds(btn_state);
}

void update_button_leds(uint32_t btn_state)
{
	for (int BUTTON_INDEX = 0; BUTTON_INDEX < BUTTON_COUNT; BUTTON_INDEX++)
	
	{
		const int LED_INDEX = button_led_map[BUTTON_INDEX];
		// fix for under c99,do not use static const

		const RemapConfig *config = remap_get_config();
		if (btn_state & (1 << BUTTON_INDEX))
		{
			RGBColor color = config->button_colors[BUTTON_INDEX];
			set_button_color(LED_INDEX, color.r, color.g, color.b);
		}
	}
}
