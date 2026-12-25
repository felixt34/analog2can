"""Talks to the board. Works over any python-can bus: a USB-CAN adapter, or the
Nucleo's own USB port, which the firmware presents as an SLCAN adapter."""

import queue
import struct
import threading
import time
from dataclasses import dataclass

import can

from . import image

HELLO, UNLOCK, READ, WRITE, APPLY, SAVE, RELOAD = range(1, 8)
KEY = b"A2CU"
PROTOCOL = 1
INVALID = -32768
# Message offset: first channel in it (firmware/app/messages.h)
ANALOG = {0: 0, 1: 4, 2: 8, 7: 12}
RAW = {4: 0, 5: 4, 8: 8, 9: 12}
ERRORS = {
    1: "the board is locked",
    2: "bad address",
    3: "the calibration arrived damaged",
    4: "the board refused the calibration values",
    5: "battery too low to save (9 V needed)",
    6: "the board could not write its memory",
    7: "command not known by this firmware",
}
FAULTS = [f"Analog {i}" for i in range(1, 17)] + [
    "Low battery", "Sensor 5 V, plug A", "Sensor 5 V, plug B", "No valid calibration",
    "Restarted by watchdog", "CAN bus-off happened", "ADC overrun happened",
]


class BoardError(Exception):
    pass


@dataclass
class Status:
    battery_v: float
    sensor_a_v: float
    sensor_b_v: float
    faults: list


class Board:
    def __init__(self, bus, base_id: int = 0x6A0):
        self.bus = bus
        self.base = base_id
        self.raw_mv = [None] * 16
        self.counts = [None] * 16
        self.status = None
        self.suspension = None  # front heave mm, front roll deg, rear heave, rear roll
        self.last_rx = 0.0
        self.error = None
        self._mv_log = []  # (time, [16 mV], supply corrections) for averaging
        self._raw = {}  # first mV of each raw message of the present round
        self._tag = 0
        self._replies = queue.Queue()
        self._lock = threading.Lock()
        self._running = True
        self._thread = threading.Thread(target=self._receive, daemon=True)
        self._thread.start()

    def close(self):
        self._running = False
        self._thread.join(2)
        self.bus.shutdown()

    # ---- receiving ----
    def _receive(self):
        while self._running:
            try:
                msg = self.bus.recv(0.1)
            except (can.CanError, OSError) as e:
                self.error = str(e)
                return
            if msg is None or msg.is_error_frame or msg.is_extended_id or len(msg.data) != 8:
                continue
            self._on_frame(msg.arbitration_id - self.base, bytes(msg.data))

    def _on_frame(self, offset, d):
        if not 0 <= offset <= 0xF:
            return
        self.last_rx = time.monotonic()
        if offset in ANALOG:
            first = ANALOG[offset]
            self.counts[first:first + 4] = struct.unpack("<4h", d)
        elif offset == 3:
            a, b, channels, board, battery = struct.unpack("<HHHBB", d)
            flags = channels | board << 16
            self.status = Status(
                battery / 10, a / 1000, b / 1000,
                [name for i, name in enumerate(FAULTS) if flags >> i & 1])
        elif offset in RAW:
            self._raw[RAW[offset]] = [n * 0.1 for n in struct.unpack("<4H", d)]
            if offset == max(RAW):  # the board sends all of them together, this one last
                if len(self._raw) == len(RAW):
                    self._on_raw([v for first in sorted(self._raw) for v in self._raw[first]])
                self._raw = {}
        elif offset == 6:
            self.suspension = [None if n == INVALID else n * k for n, k in
                               zip(struct.unpack("<4h", d), (0.005, 0.0005) * 2)]
        elif offset == 0xF:
            self._replies.put(d)

    def supply_correction(self, channel: int) -> float:
        """What the firmware multiplies a ratiometric channel by (measure() in app.c)."""
        s = self.status
        plug = "A" if channel < 8 else "B"
        if s is None or s.sensor_a_v == 0 or f"Sensor 5 V, plug {plug}" in s.faults:
            return 1.0  # not measured (Nucleo) or out of range
        return 5.0 / (s.sensor_a_v if channel < 8 else s.sensor_b_v)

    def _on_raw(self, mv):
        self.raw_mv = mv
        with self._lock:
            self._mv_log = self._mv_log[-99:] + [
                (self.last_rx, mv, [self.supply_correction(i) for i in range(16)])]

    def average_mv(self, channel: int, ratiometric=False, seconds: float = 1.0) -> tuple:
        """Mean and spread (max - min) of the last seconds, in the millivolts that
        the firmware feeds to the calibration."""
        since = time.monotonic() - seconds
        with self._lock:
            values = [mv[channel] * (k[channel] if ratiometric else 1)
                      for t, mv, k in self._mv_log if t >= since]
        if len(values) < 3:
            raise BoardError("no fresh data from the board")
        return sum(values) / len(values), max(values) - min(values)

    # ---- commands ----
    def request(self, command: int, offset: int = 0, payload: bytes = bytes(4),
                timeout: float = 0.3, tries: int = 4) -> bytes:
        self._tag = (self._tag + 1) & 0xFF
        frame = struct.pack("<BBH4s", command, self._tag, offset, payload)
        for _ in range(tries):
            self.bus.send(can.Message(
                arbitration_id=self.base + 0xE, data=frame, is_extended_id=False))
            deadline = time.monotonic() + timeout
            while (left := deadline - time.monotonic()) > 0:
                try:
                    d = self._replies.get(timeout=left)
                except queue.Empty:
                    break
                if d[0] == command and d[1] == self._tag:
                    if d[2]:
                        raise BoardError(ERRORS.get(d[2], f"error {d[2]}"))
                    return d
        raise BoardError("the board does not answer")

    def hello(self) -> int:
        """Check that this app and the board fit together. Returns the firmware version."""
        d = self.request(HELLO)
        if d[3] != PROTOCOL or d[5] | d[6] << 8 != image.SIZE:
            raise BoardError("this firmware needs another version of the app")
        return d[4]

    def _read_working_copy(self) -> bytes:
        return b"".join(self.request(READ, o)[4:] for o in range(0, image.SIZE, 4))

    def read(self) -> image.Image:
        """The calibration in use."""
        self.hello()
        self.request(RELOAD)
        return image.Image.unpack(self._read_working_copy())

    def apply(self, img: image.Image) -> None:
        """Use a calibration now. It is lost at power-off until save()."""
        self.hello()
        self.request(UNLOCK, payload=KEY)
        raw = img.pack()
        for o in range(0, image.SIZE, 4):
            self.request(WRITE, o, raw[o:o + 4])
        self.request(APPLY)

    def save(self, img: image.Image) -> None:
        """Apply, store in the board's memory, read back and compare."""
        self.apply(img)
        # The Nucleo's flash takes up to 2 s to erase. No repeat: one save is enough.
        self.request(SAVE, timeout=6.0, tries=1)
        if not self.read().same_calibration(img):
            raise BoardError("the board read back a different calibration")


def open_bus(kind: str, channel: str, bitrate: int):
    """kind: 'nucleo' or 'slcan' (serial port), 'gs_usb' or 'pcan'."""
    if kind in ("nucleo", "slcan"):
        return can.Bus(interface="slcan", channel=channel, bitrate=bitrate)
    if kind == "gs_usb":
        return can.Bus(interface="gs_usb", channel=0, index=int(channel or 0), bitrate=bitrate)
    if kind == "pcan":
        return can.Bus(interface="pcan", channel=channel or "PCAN_USBBUS1", bitrate=bitrate)
    raise ValueError(kind)
