# PH-AC configuration and test notes

## Raw HID

Use report ID 0 on interface 3, VID 5048, PID 4010 (hex). Send and receive
64 bytes, including zero padding. Some Windows hosts discard short input
reports. Commands 01–09 still return status in byte 0 (0 accepted, 1 rejected).
A successful setting change is already persistent. A second 07 save is
unnecessary. Command 06 restores button, lighting and START defaults only.

Read 81 for the version, then 82 for the mode and settings. In v1.1 and later,
the absolute offsets in an 82 input report are as follows.

| Bytes | Value |
| --- | --- |
| 0, 1 | 82 hex, mode 1 keyboard or 2 gamepad |
| 2–8, 9–15 | Keyboard usages, gamepad button indices 0–31 |
| 16–36 | Seven RGB triples in key order |
| 37 | Reserved |
| 38–41 | Brightness as a little-endian float, 0 to 1 |
| 42–43, 44–45 | Speed and START hold time, little-endian uint16 |
| 46, 47, 48–51 | Macro enabled, trigger usage and four decimal digits |

For 05 and 08 output reports, send the two-byte value **big-endian**. For 09,
send length 6, enable, trigger and four digits 0–9. The firmware emits keypad
usages 59–61 hex for 1–9 and 62 hex for zero. Mode command 83 returns 83,
status and current mode, except mode 0 which enters BOOTSEL immediately.

In 1.2.0_final the keyboard has a 12-byte input report without a report ID,
with a modifier byte, a reserved byte and ten key slots. A zero trigger
is normalized to Tab. Command 05 changes the background refresh rate in Hz
(default 100 for zero, maximum effective rate 200). The black background
has no visible animation. Button LEDs react independently.

## Knobs

Requests 84–86 have the command, a nonzero token, protocol version 1 and an
action in bytes 0–3. Replies echo the command and token followed by status
and version 1. Status codes 0 through 6 mean success, format error, invalid
value, busy, poor calibration, write failure and capture timeout or data loss.

84 reads both axes. 85 writes both as one record and returns the verified
values. Action is 0. Bytes 4–19 and 20–35 hold the X and Y profiles.

| Relative byte | Field |
| --- | --- |
| 0 | 0 off, 1 mouse X, 2 mouse Y, 3 wheel, 4 pan, 5 keyboard |
| 1 | Invert both output modes |
| 2, 3 | Clockwise and counterclockwise keys, 0 or 04–73 hex |
| 4, 5 | Mouse gain 1–120, steps per scroll or tap 1–20 |
| 6, 7 | Gamepad 0 off, 1 X, 2 Y and gain 1–127 |
| 8, 10, 12 | Gap, pulse, reverse delay in µs as little-endian uint16 |
| 14–15 | Zero |

86 actions are 0 poll, 1 clockwise, 2 counterclockwise, 3 evaluate and 4
cancel. Send axis 0 or 1 and turns 1–10 (default 3) in bytes 4–5.
From 1.2.0_final, send a nonzero random little-endian uint32 owner ID at bytes
16–19. Start a new ID with action 1 or 5. Keep the same ID, axis and turn
count through polling, scoring, retries, verification and cancellation.
The token in byte 1 still changes on every request. A different owner
receives status 3 and cannot refresh or cancel an active session. ID 0 is
reserved for older clients and cannot identify individual legacy windows.

The configurator polls every 250 ms while sampling.
Fifteen seconds without a heartbeat aborts active capture. Responses have
stage (idle, CW, CCW, result, failed), axis, turns and quality in bytes 4–7,
raw transition counts at 8/12, signed net steps at 16/20, and suggested gap,
pulse, reverse and wrong-step count at 24/26/28/30. Counts and net steps use
32 bits. Fields at bytes 24–31 use 16 bits. All are little-endian.
A successful result is a suggestion. Only 85 writes it to Flash.

Firmware 1.2.0_final supports a parallel decoder for the saved filter. Read this
extension only if byte 32 is 1. Older boards only provide raw transitions
during capture. Each pair below reports clockwise first, then counterclockwise.

| Bytes | Value |
| --- | --- |
| 33 | Overflow flags, bits 0 and 1. Disregard the affected baseline. |
| 36, 40 | Signed net steps (int32), clockwise positive before output inversion |
| 44, 48 | Steps opposite the requested direction (uint32) |
| 52, 56 | Invalid two-bit transitions after filtering (uint32) |

Compare the saved and proposed filters on the same two passes. Net steps
are estimates of progress, not an index signal. Always stop at the physical
mark. A weak contact may miss counts and a bouncing contact may add them.

### Two-speed calibration and independent check (1.2.0_final)

In a normal 86 response, byte 34 is 1 on boards with two-speed calibration.
Byte 35 is 0 for a classic single pair, 1 for slow and 2 for fast. Bytes
60 and 62 hold unsigned 16-bit milliseconds from first to last raw edge,
saturated to 65535. Use the same axis and turn count throughout.

1. Send action 5 to start slow clockwise, 2 to reverse and 3 to score.
   The slow-only recommendation is provisional.
2. Send 6, 2, 3 for a faster pair. Each direction must use at most 80% of
   its slow time. Status 7 indicates insufficient speed separation. Retry
   from action 6. Only candidates valid on all four passes can win.
   Rank by combined count error plus twice the invalid transitions and
   three times the wrong steps. Break ties by the delay penalty.
3. The final action 3 returns the fast metrics for the joint winner.
   Action 7 reads the slow metrics for that same filter.
4. Send 8 to start verification, 0 to poll and 9 to finish. Include the
   selected six filter bytes at offsets 8–13 on each of these requests.
   This separate gesture always uses one turn out and one turn back.
   Stage 5 means active, stage 6 means finished. The 8–63 payload is now
   the [verification report](../modules/encoder/knob_verify.h), replacing
   the normal fields. Status 0 means the command succeeded. Require a
   completed check with zero error flags before accepting the draft.

The check expects a peak of 80 ± 4 steps and a return within ±4 of the
start. Turnaround must take at most 300 ms, with at most two backtracking
steps and no invalid transitions. Hold for at least one second. Further
movement after a 100 ms pause near the origin counts as residual motion.
Repeat from action 8 to retry this check. Action 4 cancels and clears the
session. Calibration and verification never issue a Flash write.

## Storage and tests

Keep the original SDK board setting. Relative to the configured Flash end,
sectors −1 and −2 are the legacy mode and button settings. Sectors −3/−4 hold
alternating knob records. Sectors −5/−6 protect the button and mode settings.
Boot accepts valid legacy records. New saves validate the complete page before
changing active settings.

Run the host tests from the firmware root with Python and a native C11
compiler. Use the MSVC developer prompt on Windows. The second command
also replays a pair of saved recordings, when available.

```sh
python tools/test_firmware.py
python tools/test_firmware.py --recordings build/scope/uniform-174517.csv build/scope/validation-Y.csv
```
