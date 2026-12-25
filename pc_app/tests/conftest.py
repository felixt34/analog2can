"""Compiles the real firmware code into a library and wraps it as a fake board."""

import ctypes
import pathlib
import queue
import shutil
import struct
import subprocess
import threading

import can
import pytest

FIRMWARE = pathlib.Path(__file__).parents[2] / "firmware"


def build(tmp, defines=(), config="config_rush.c"):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("needs gcc or clang to compile the firmware code")
    lib = tmp / "sim.so"
    # -Bsymbolic: otherwise our crc32() would be replaced by the one in Python's zlib.
    subprocess.run(
        [compiler, "-shared", "-fPIC", "-O1", "-g", "-Wl,-Bsymbolic", "-Wall", "-Wextra", "-Werror",
         "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
         *defines, f"-I{FIRMWARE}/app", f"-I{FIRMWARE}/bsp",
         *map(str, sorted((FIRMWARE / "app").glob("*.c"))),
         str(FIRMWARE / "config" / config), str(FIRMWARE / "tests" / "sim.c"),
         "-lm", "-o", str(lib)], check=True)
    return lib


@pytest.fixture(scope="session")
def sim_library(tmp_path_factory):
    return build(tmp_path_factory.mktemp("sim"))


class Sim:
    """One power-up of the board. Each instance loads its own copy of the
    library, so all its variables start fresh."""

    copies = 0

    def __init__(self, library, folder, flash=None):
        Sim.copies += 1
        path = folder / f"sim{Sim.copies}.so"
        shutil.copy(library, path)
        self.c = ctypes.CDLL(str(path))
        self.c.sim_set_mv.argtypes = [ctypes.c_uint, ctypes.c_double]
        self.c.sim_set_wave.argtypes = [ctypes.c_uint, ctypes.c_double, ctypes.c_double]
        self.c.sim_cut_power_after.argtypes = [ctypes.c_long]
        self.c.sim_flash.restype = ctypes.POINTER(ctypes.c_uint8)
        self.c.sim_flash_blank()
        if flash:
            for area in range(2):
                ctypes.memmove(self.c.sim_flash(area), flash[area], 8192)
        self.c.sim_init()

    def flash(self):
        return [ctypes.string_at(self.c.sim_flash(a), 8192) for a in range(2)]

    def run(self, seconds):
        self.c.sim_run(round(seconds * 500))

    def frames(self):
        out = []
        ms, ident, data = ctypes.c_uint32(), ctypes.c_uint16(), (ctypes.c_uint8 * 8)()
        for i in range(self.c.sim_frame_count()):
            self.c.sim_frame(i, ctypes.byref(ms), ctypes.byref(ident), data)
            out.append((ms.value, ident.value, bytes(data)))
        self.c.sim_clear_frames()
        return out

    def last(self, offset):
        return [f for f in self.frames() if f[1] == 0x6A0 + offset][-1][2]

    def analog(self):
        frames = self.frames()
        d = [[f for f in frames if f[1] == 0x6A0 + o][-1][2] for o in (0, 1, 2, 7)]
        return list(struct.unpack("<16h", b"".join(d)))

    def faults(self):
        return int.from_bytes(self.last(3)[4:7], "little") & 0x7FFFFF


class SimBus:
    """The part of a python-can bus that Board uses, wired to a Sim."""

    def __init__(self, sim, lose_every=0):
        self.sim, self.lose_every, self.sent = sim, lose_every, 0
        self.lock, self.rx = threading.Lock(), queue.Queue()

    def _step(self):
        self.sim.run(0.01)
        for _, ident, data in self.sim.frames():
            self.rx.put(can.Message(arbitration_id=ident, data=data, is_extended_id=False))

    def send(self, msg):
        self.sent += 1
        if self.lose_every and self.sent % self.lose_every == 0:
            return
        with self.lock:
            self.sim.c.sim_can_push(bytes(msg.data))
            self._step()

    def recv(self, timeout):
        try:
            return self.rx.get(timeout=0.001)
        except queue.Empty:
            with self.lock:
                self._step()
            return None

    def shutdown(self):
        pass


@pytest.fixture
def make_sim(sim_library, tmp_path):
    return lambda flash=None: Sim(sim_library, tmp_path, flash)


@pytest.fixture
def sim(make_sim):
    return make_sim()
