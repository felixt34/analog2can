# Analog to CAN firmware

Reads the 16 analog inputs, applies the calibrations stored on the
board and sends everything on CAN. Two targets share all the code in `app/`:

| Target | Chip | Status |
|---|---|---|
| `nucleo_f446` | NUCLEO-F446RE, for debugging | Compiles. Start-up, calibration, saving and restart checked on an emulated chip with a simulated ADC. Not yet run on a real Nucleo. |
| `board_u535` | STM32U535RBT6, the real board | Compiles. Never run: test every item in "First test" on it. |

## Build on Windows

1. Install [STM32CubeCLT](https://www.st.com/en/development-tools/stm32cubeclt.html)
   (compiler, CMake, Ninja and the programmer in one installer) and
   [Git](https://git-scm.com/download/win). Open a new terminal afterwards.
2. In this folder:

   ```
   cmake --preset nucleo_f446-rush
   cmake --build --preset nucleo_f446-rush
   ```

   The first command downloads ST's drivers from GitHub, so it needs internet once.
   Presets: `nucleo_f446-rush`, `nucleo_f446-fsae`, `board_u535-rush`, `board_u535-fsae`.
3. Flash through the ST-LINK:

   ```
   STM32_Programmer_CLI -c port=SWD -w build/nucleo_f446-rush/analog2can-nucleo_f446-rush.elf -v -rst
   ```

   Flashing does not erase a saved calibration, unless you ask for a full chip erase.

VS Code with ST's STM32 extension opens this folder as it is, for debugging.
STM32CubeMX is not used. The clocks and pins are at the top of each `bsp.c`.

## Nucleo wiring

**The Nucleo has none of the board's protection. Never put more than 3.3 V on an
analog pin.** The firmware expects the board's divider on every analog input: 33 kΩ
from the sensor, 49.9 kΩ to ground, the pin in the middle (gain 49.9 / 82.9 = 0.602).
Without a divider the reading is 82.9 / 49.9 = 1.661 times too high: 3.3 V reads 5482 mV.

| Signal | Pin | Header |
|---|---|---|
| Analog 1 | PA0 | A0 |
| Analog 2 | PA1 | A1 |
| Analog 3 | PC0 | A5 |
| Analog 4 | PC1 | A4 |
| Analog 5 | PC2 | CN7 pin 35 |
| Analog 6 | PC3 | CN7 pin 37 |
| Analog 7 | PA6 | D12 |
| Analog 8 | PA7 | D11 |
| Analog 9 | PC4 | CN10 pin 34 |
| Analog 10 | PC5 | CN10 pin 6 |
| Analog 11 | PB0 | A3 |
| Analog 12 | PB1 | CN10 pin 24 |
| Analog 13 | PA4 | A2 |
| Analog 14 to 16 | none left | always read 0 mV |
| CAN RX, CAN TX | PA11, PA12 | CN10 pin 14, CN10 pin 12 |
| Fault LED (optional, 330 Ω to ground) | PC10 | CN7 pin 1 |

CAN needs a transceiver with 3.3 V logic (TCAN3413, SN65HVD230) and a 120 Ω
resistor at each end of the bus. The PC app needs neither: it uses the USB cable.

## First test

1. Flash. The green LED blinks once a second. Both LEDs flashing fast means that the
   8 MHz clock from the ST-LINK is missing (some old boards marked MB1136 C-01).
2. Start the PC app (`../pc_app`), choose the USB cable and connect.
3. Potentiometer between 3.3 V and ground, wiper on A0: "Input mV" goes from 0 to about
   5482 and does not jump. Unconnected inputs float and show anything.
4. Compare with a multimeter at three positions: pin volts × 1661 = displayed mV, within
   about 1 % (the Nucleo's 3.3 V supply is the reference, so its tolerance shows here).
5. Calibrate one channel, save, unplug, plug back in: the calibration is still there.
   Saving stops the Nucleo for 1 to 2 s (one large flash sector). The real board has
   small pages and only skips a few messages.
6. With a transceiver and a CAN adapter: the messages below arrive at their rates, also
   after shorting CAN H to CAN L for a few seconds.

## CAN messages

11-bit IDs, 8 bytes, little-endian. Base ID 0x6A0 and 1 Mbit/s by default, set per car
in `config/`. Export the DBC file from the PC app, so that names and scales match the
calibration.

| ID | Rate | Content |
|---|---|---|
| base + 0 | 500 Hz | Analog 1 to 4, calibrated, int16 |
| base + 1 | 100 Hz, RUSH 500 Hz | Analog 5 to 8, calibrated, int16 |
| base + 2 | 100 Hz, RUSH 500 Hz | Analog 9 to 12, calibrated, int16 |
| base + 7 | 100 Hz | Analog 13 to 16, calibrated, int16 |
| base + 3 | 10 Hz | Sensor 5 V A and B (uint16, mV), faults (24 bits, see `app/messages.h`), battery (0.1 V) |
| base + 4, + 5, + 8, + 9 | 10 Hz | Analog 1 to 16 before calibration, uint16, 0.1 mV per count |
| base + 6 (RUSH only) | 500 Hz | Front heave, front roll, rear heave, rear roll, int16, 0.005 mm and 0.0005° per count |
| base + E, + F | on request | PC app commands and replies |

An analog value of -32768 means that no valid calibration exists. Heave and roll of an
axle are -32768 when one of its pots is faulty or not calibrated.

`fast_inputs` in `config/` sets how many inputs are fast: 12 on RUSH, 4 on FSAE. Analog 5 to 12
have the 243 Hz filter on the board in both cars. Where they are sent at 100 Hz, the firmware
adds a 53 Hz low-pass and a 10 ms average, so that vibration does not show up as slow movement.

A frame is at most 135 bits. FSAE sends 500 + 3 x 100 + 5 x 10 = 850 frames/s. RUSH sends
3 x 500 + 500 (heave and roll) + 100 + 5 x 10 = 2150 frames/s:

| Bus | FSAE (114.8 kbit/s) | RUSH (290.3 kbit/s) |
|---|---|---|
| 1 Mbit/s | 11.5 % | 29.0 % |
| 500 kbit/s | 23.0 % | 58.1 %, or 31.1 % with `fast_divider = 2` (fast messages at 250 Hz) |
| 250 kbit/s, `fast_divider = 2` | 32.4 % | 62.1 %: do not use |

A calibration saved by firmware version 1 (8 inputs) is not read by version 2: the board
reports "No valid calibration". Open the car's file in the app and save it to the board again.

## Heave and roll on RUSH

One rotary pot per rocker, on analog 1 to 4. In `config/config_rush.c`, set which input is
left and right on each axle, and the track widths (1900 mm front and rear; with 0, roll is
sent as -32768).

Calibrate each pot directly in millimetres of wheel travel, positive in bump: move the wheel to
known heights, record up to 16 points and choose Table. The table then contains the rocker
and pushrod geometry, so no motion ratio is needed. If a pot is calibrated in another unit
with a constant ratio, put that ratio in `mm_per_unit`.

    heave = (zL + zR) / 2
    roll  = atan((zR - zL) / track)          positive = right side lower

Back to the wheels in the AiM, with roll in degrees (T = track in mm):

    zL = heave - T / 2 x tan(roll)     or, for small angles,  heave - roll x T x 0.0087266
    zR = heave + T / 2 x tan(roll)                            heave + roll x T x 0.0087266

At the 1900 mm track, the small-angle form is 0.05 mm off at 3° and one roll count is 0.008 mm
at the wheel. All of this is the chassis relative to the wheels: tyre deflection is not included.

## Changing things

- Bit rate, base ID, rates, supply limits: `config/config_<car>.c`.
- Hardware: `bsp/bsp.h` is the list of what a target must provide.
- After any change to `app/`, run the tests in `../pc_app`. They run this same code on a PC.
