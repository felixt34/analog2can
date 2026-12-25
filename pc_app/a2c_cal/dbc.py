"""Exports the DBC file that RaceStudio 3 imports as a custom protocol."""

import re

from .image import Image


def _name(text: str, fallback: str) -> str:
    name = re.sub(r"[^A-Za-z0-9_]+", "_", text).strip("_") or fallback
    return name if not name[0].isdigit() else f"_{name}"


def _signal(name, start, bits, signed, scale, unit):
    lo, hi = (-(2 ** (bits - 1)) + 1, 2 ** (bits - 1) - 1) if signed else (0, 2 ** bits - 1)
    unit = unit.replace('"', "")
    return (f' SG_ {name} : {start}|{bits}@1{"-" if signed else "+"} ({scale:.7g},0) '
            f'[{lo * scale:.7g}|{hi * scale:.7g}] "{unit}" Vector__XXX')


def export(img: Image, base_id: int = 0x6A0, suspension: bool = False) -> str:
    names = []
    for i, c in enumerate(img.channels):
        name = _name(c.name, f"Analog_{i + 1}")
        names.append(name if name not in names else f"{name}_{i + 1}")

    def analog(first):
        return [_signal(names[first + i], 16 * i, 16, True,
                        img.channels[first + i].count_size, img.channels[first + i].unit)
                for i in range(4)]

    def raw(first):
        return [_signal(f"Raw_{first + i + 1}", 16 * i, 16, False, 0.1, "mV") for i in range(4)]

    messages = [
        ("A2C_Analog_1_4", 0, analog(0)),
        ("A2C_Analog_5_8", 1, analog(4)),
        ("A2C_Analog_9_12", 2, analog(8)),
        ("A2C_Analog_13_16", 7, analog(12)),
        ("A2C_Status", 3, [
            _signal("Sensor_5V_A", 0, 16, False, 0.001, "V"),
            _signal("Sensor_5V_B", 16, 16, False, 0.001, "V"),
            _signal("Channel_Faults", 32, 16, False, 1, ""),
            _signal("Board_Faults", 48, 7, False, 1, ""),
            _signal("Board_Alive", 55, 1, False, 1, ""),
            _signal("Board_Battery", 56, 8, False, 0.1, "V"),
        ]),
        ("A2C_Raw_1_4", 4, raw(0)),
        ("A2C_Raw_5_8", 5, raw(4)),
        ("A2C_Raw_9_12", 8, raw(8)),
        ("A2C_Raw_13_16", 9, raw(12)),
    ]
    if suspension:
        messages.append(("A2C_Suspension", 6, [
            _signal("Front_Heave", 0, 16, True, 0.005, "mm"),
            _signal("Front_Roll", 16, 16, True, 0.0005, "deg"),
            _signal("Rear_Heave", 32, 16, True, 0.005, "mm"),
            _signal("Rear_Roll", 48, 16, True, 0.0005, "deg"),
        ]))
    out = ['VERSION ""', "", "NS_ :", "", "BS_:", "", "BU_: A2C", ""]
    for name, offset, signals in messages:
        out += [f"BO_ {base_id + offset} {name}: 8 A2C", *signals, ""]
    return "\n".join(out)
