# PHAC Firmware
## Key Features

####  Dual-Mode Operation
- **Keyboard/Mouse Mode**: 7 customizable buttons + dual-knob mouse control
- **Gamepad Mode**: HID gamepad with dual analog axes

####  Advanced Features
- **Key Remapping**: Online configuration via web tool ([https://keymapper.phdesign.cc/](https://keymapper.phdesign.cc/))
- **START Button Protection**: Configurable protection time (100ms/250ms/500ms) to prevent accidental presses
- **Macro Support**: Triple-click START to trigger custom macro sequences
- **RGB Lighting**: Independent RGB control for each button

####  Hardware Features
- **Dual Rotary Encoders**: High-precision quadrature decoding with PIO
- **Button Debouncing**: Hardware-level debouncing with multiple modes
- **WS2812B RGB**: DMA-driven efficient RGB LED control
- **USB HID**: Multi-interface device (Keyboard + Mouse + Gamepad + Raw HID)


>  Modify pin assignments in `config.h` to match your hardware

###  Quick Start

#### Prerequisites

1. **Install Pico SDK**
   ```bash
   # Recommended: Use VS Code Raspberry Pi Pico extension
   # It automatically installs SDK, toolchain, and picotool
   ```

2. **Clone Repository**
   ```bash
   git clone https://github.com/ph-design/PHAC_Firmware.git
   cd PHAC_Firmware
   ```

#### Build Firmware

**Method 1: VS Code (Recommended)**
1. Install "Raspberry Pi Pico" extension
2. Open project folder
3. Press `Ctrl+Shift+P`, select `Raspberry Pi Pico: Compile Project`
4. Find `build/PHAC-Firmware.uf2` after compilation

#### Flash Firmware

**Method 1: UF2 Upload (Easiest)**
1. Hold BOOTSEL button on Pico
2. Connect USB cable to PC
3. Pico appears as USB storage device
4. Drag `PHAC-Firmware.uf2` to the device
5. Automatically reboots when complete

###  Key Mapping Configuration

Use [PHAC Keymapper](https://keymapper.phdesign.cc/) to configure:

- ✅ Keyboard mode key mapping
- ✅ Gamepad mode button mapping
- ✅ Custom RGB colors
- ✅ START button protection time
- ✅ Macro configuration
- ✅ One-click save to device

### PH-AC 1.2.0_final

The USB keyboard supports ten simultaneous non-modifier usages plus the
modifier byte. Both knobs and the START macro have room even while the
physical keys are held. A gamepad axis now accumulates movement and sends
at most 127 counts per accepted report. Changing lighting preserves the
last acknowledged position. The LED driver waits for the final pixel and
a reset interval before starting a frame.

Use a matching build of `keymapper_flutter` for the new controls. Select
**VOL-L** (X, GP9/10) or **VOL-R** (Y, GP7/8) in the controller drawing to
change that knob's output. Mouse movement, vertical or horizontal scroll,
separate clockwise and counterclockwise keys, and gamepad X/Y are supported.
The editor follows the controller mode. Keyboard mode offers mouse axes,
scrolling or a key for each direction. Gamepad mode offers X, Y or off.
Saving or resetting one mode leaves the other mode and both filters intact.

**Knob calibration** is separate from mapping. Mark the starting angle on
the knob and the panel. Both knob outputs pause during each recording.

1. Turn the selected knob slowly, three turns clockwise and then three
   counterclockwise. Stop at the mark and advance after each direction.
2. Repeat at a faster pace. Each direction must take at most 80% of its
   previous time. You can retry this pair without repeating the slow pair.
3. Test the selected filter on a new motion. Turn one revolution clockwise,
   immediately reverse to the mark and stop for at least one second.
4. Review the comparison, apply the suggestion to the draft and save.

Advanced settings allow 1–10 turns per direction at each speed. A 20 PPR
encoder produces 80 quadrature steps per turn. Count physical turns by the
mark even when the displayed count is off. Live counts use the saved filter.
The firmware compares 11 gap windows and three reversal delays across both
speeds, with a 25 µs minimum pulse. A failed check does not overwrite settings.
The final gesture checks decoded motion within a tolerance. It cannot
distinguish hand motion from contact bounce or measure remaining service life.

In keyboard mode, three START presses can send the selected trigger followed
by four **numeric keypad** usages. Enable Num Lock for applications that
interpret those usages as digits. The stored digits remain 0–9. The macro is
cancelled on USB suspend, mode change or a change to its settings.
When enabled, allow 300 ms after the last START press to distinguish a
single or double press from a triple press. A triple press emits only the
macro. A blocked macro step expires after 200 ms, with a one-second limit
for the full sequence. Disabling the macro removes the extra gesture delay.
The four digits are readable via the configuration interface. Use this
feature only for a game code, never for a sensitive password.

See the [protocol and regression tests](tools/phac_settings.md).

### Mode Switching

**Boot-time Mode Selection**:
- Hold **Button A** + plug USB → Keyboard/Mouse mode
- Hold **Button B** + plug USB → Gamepad mode
- Hold **START** + plug USB → BOOTSEL (flash mode)

**Runtime Switching**:
- Use web configuration tool to switch modes online

###  Project Structure

```
PHAC_Firmware/
├── main.c                  # Main program entry
├── config.h                # Hardware config & defaults
├── CMakeLists.txt          # CMake build config
├── modules/                # Function modules
│   ├── debounce/          # Button debouncing
│   ├── encoder/           # PIO/DMA capture, contact filtering and knob mapping
│   ├── remap/             # Key mapping & config
│   ├── rgb/               # WS2812 RGB control
│   └── usb/               # USB HID descriptors
├── generated/             # PIO generated headers
└── build/                 # Build output
```

### 🗺️ Roadmap

- [x] Basic USB HID communication
- [x] Button debouncing
- [x] PIO encoder driver
- [x] WS2812 RGB support
- [x] Key remapping
- [x] Web configuration tool
- [x] START button protection
- [x] Macro support
- [ ] Key combination mapping
- [ ] More RGB animation modes
- [ ] OLED display support

### Encoder diagnostics on RP2040

The optional [RAM encoder scope](tools/encoder_scope.md) captures both quadrature inputs at 1 MHz and displays them in a local web page. Unplug and reconnect to run the existing Flash firmware.

###  License
This project is licensed under the MIT License - see [LICENSE.TXT](LICENSE.TXT)

###  Contributing

Issues and Pull Requests are welcome!
