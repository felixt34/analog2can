"""The calibration image: the same bytes the firmware keeps in flash.

The layout must match firmware/app/cal.h.
"""

import json
import struct
import zlib
from dataclasses import asdict, dataclass, field

CHANNELS = 16
POINTS = 16
MAGIC = 0x31433241
VERSION = 2

NONE, LINEAR, TABLE = 0, 1, 2
TYPE_NAMES = {NONE: "none", LINEAR: "linear", TABLE: "table"}
RATIOMETRIC = 0x01
LIMITS = 0x02

_HEADER = struct.Struct("<IHHI16s")
_CHANNEL = struct.Struct("<BBBB5f12s8s16f16f")
SIZE = _HEADER.size + CHANNELS * _CHANNEL.size + 4


def _text(raw: bytes) -> str:
    return raw.split(b"\0")[0].decode("utf-8", "replace")


def _fixed(text: str, size: int) -> bytes:
    """UTF-8, cut to fit without splitting a character, always NUL-terminated."""
    return text.encode()[: size - 1].decode("utf-8", "ignore").encode()


@dataclass
class Channel:
    name: str = ""
    unit: str = "mV"
    type: int = NONE
    count_size: float = 1.0
    gain: float = 0.0
    offset: float = 0.0
    ratiometric: bool = False
    limits: bool = False
    lo_mv: float = 0.0
    hi_mv: float = 0.0
    table: list = field(default_factory=list)  # [mV, value] pairs, rising mV

    def convert(self, mv: float) -> float:
        """What the board computes for this many millivolts."""
        if self.type == LINEAR:
            return self.gain * mv + self.offset
        if self.type == TABLE:
            if mv <= self.table[0][0]:
                return self.table[0][1]
            for (x0, y0), (x1, y1) in zip(self.table, self.table[1:]):
                if mv <= x1:
                    return y0 + (mv - x0) / (x1 - x0) * (y1 - y0)
            return self.table[-1][1]
        return mv


@dataclass
class Image:
    car: str = ""
    sequence: int = 0
    channels: list = field(
        default_factory=lambda: [Channel(name=f"Analog {i + 1}") for i in range(CHANNELS)]
    )

    def pack(self) -> bytes:
        out = bytearray(
            _HEADER.pack(MAGIC, VERSION, SIZE, self.sequence, _fixed(self.car, 16))
        )
        for c in self.channels:
            if len(c.table) > POINTS:
                raise ValueError(f"{c.name}: at most {POINTS} table points")
            mv = [p[0] for p in c.table] + [0.0] * (POINTS - len(c.table))
            value = [p[1] for p in c.table] + [0.0] * (POINTS - len(c.table))
            flags = RATIOMETRIC * c.ratiometric | LIMITS * c.limits
            out += _CHANNEL.pack(
                c.type, len(c.table), flags, 0,
                c.count_size, c.gain, c.offset, c.lo_mv, c.hi_mv,
                _fixed(c.name, 12), _fixed(c.unit, 8), *mv, *value,
            )
        return bytes(out + struct.pack("<I", zlib.crc32(out)))

    @classmethod
    def unpack(cls, raw: bytes) -> "Image":
        if len(raw) != SIZE:
            raise ValueError(f"expected {SIZE} bytes, got {len(raw)}")
        magic, version, size, sequence, car = _HEADER.unpack_from(raw)
        if magic != MAGIC or version != VERSION or size != SIZE:
            raise ValueError("not a calibration this app understands")
        if struct.unpack_from("<I", raw, SIZE - 4)[0] != zlib.crc32(raw[:-4]):
            raise ValueError("calibration checksum is wrong")
        channels = []
        for i in range(CHANNELS):
            f = _CHANNEL.unpack_from(raw, _HEADER.size + i * _CHANNEL.size)
            n = min(f[1], POINTS)
            channels.append(Channel(
                type=f[0], ratiometric=bool(f[2] & RATIOMETRIC), limits=bool(f[2] & LIMITS),
                count_size=f[4], gain=f[5], offset=f[6], lo_mv=f[7], hi_mv=f[8],
                name=_text(f[9]), unit=_text(f[10]),
                table=[list(p) for p in zip(f[11:11 + n], f[27:27 + n])],
            ))
        return cls(car=_text(car), sequence=sequence, channels=channels)

    def same_calibration(self, other: "Image") -> bool:
        """Equal apart from the save counter."""
        blank = [bytearray(x.pack()[:-4]) for x in (self, other)]
        for b in blank:
            b[8:12] = bytes(4)
        return blank[0] == blank[1]

    def to_json(self) -> str:
        return json.dumps({"format": "a2c-calibration-1", **asdict(self)}, indent=2)

    @classmethod
    def from_json(cls, text: str) -> "Image":
        data = json.loads(text)
        if data.pop("format", None) != "a2c-calibration-1":
            raise ValueError("this is not a calibration file")
        data["channels"] = [Channel(**c) for c in data["channels"]]
        if len(data["channels"]) > CHANNELS:
            raise ValueError(f"expected {CHANNELS} channels")
        # Files from before the board had 16 inputs hold 8.
        for i in range(len(data["channels"]), CHANNELS):
            data["channels"].append(Channel(name=f"Analog {i + 1}"))
        return cls(**data)
