# Calibration app

Shows what the board measures and calibrates its sensors. The calibration is kept on
the board, so the logger receives millimetres or bar, not volts.

## Install on Windows

Install [Python](https://www.python.org/downloads/windows/) 3.10 or newer with "Add
python.exe to PATH" ticked, then in this folder:

```
py -m pip install .
py -m a2c_cal
```

One .exe file for a PC without Python: `py -m pip install pyinstaller`, then
`py -m PyInstaller --onefile --windowed --name a2c-cal --collect-submodules can --copy-metadata python-can run_app.py`.
The file lands in `dist`. This step has not been tried on Windows yet.

## Connect

| Choice | Hardware | Port |
|---|---|---|
| USB cable to the Nucleo (or J1 serial) | Only the Nucleo's USB cable. On the real board, a 3.3 V USB-serial cable on J1. | COM port |
| CANable type, slcan | CANable-type adapter with slcan firmware | COM port |
| CANable type, candleLight | The same adapters with candleLight firmware | 0 |
| PEAK PCAN-USB | PEAK adapter and its driver | PCAN_USBBUS1 |

On Windows, candleLight also needs the libusb-1.0 DLL, so slcan is the simpler choice.
The first one was tested against the firmware on an emulated Nucleo. The three adapter types have not been tried
with real adapters yet. Bit rate and base ID must match the car's file in `../firmware/config`.
Over the USB cable they do not matter, except the base ID.

## Calibrate a sensor

1. Select the channel. Type a name, a unit and the resolution. 0.01 mm covers ±327 mm.
2. Tick "Follows the 5 V supply" for potentiometers and ratiometric sensors, before
   recording points.
3. Move the sensor to a known position, type the true value, hold still, press Record point.
   It averages 1 s. Repeat: 2 points make a line, 3 or more show how straight the sensor is.
4. If the errors are too large, choose Table (16 points at most). Beyond its end points a
   table holds the end value and reports a fault.
5. Set zero here shifts the calibration, so that the present position reads the value typed
   (0 if empty). Handy for ride height.
6. Try on board uses it until power-off. Save to board keeps it, then reads it back to check.
7. Export the DBC file and import it in RaceStudio 3 again whenever a name, unit or
   resolution changes.

Save file keeps the calibration and its points on the PC, one file per car.

## Tests

`py -m pip install .[dev]`, then `py -m pytest`. They compile the firmware for the PC, so they
need gcc and Linux (WSL works).
