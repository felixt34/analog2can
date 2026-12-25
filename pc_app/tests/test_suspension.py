"""Heave and roll in the RUSH firmware."""

import math
import struct

import pytest
from a2c_cal.image import LINEAR, TABLE, Image

from conftest import FIRMWARE, Sim, build
from test_firmware import flash_with

FRONT, REAR = 1400, 1300  # test values, not RUSH's


@pytest.fixture(scope="module")
def library(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("rush")
    text = (FIRMWARE / "config" / "config_rush.c").read_text()
    for track in (FRONT, REAR):
        text = text.replace("track_mm = 1900", f"track_mm = {track}", 1)
    config = tmp / "config.c"
    config.write_text(text.replace(".right = 4, .track_mm = 1300, .mm_per_unit = 1",
                                   ".right = 4, .track_mm = 1300, .mm_per_unit = 0.5"))
    return build(tmp, config=config)


def image():
    """Pots at 2500 mV read 0; 100 mV is 1 unit. Rear left is a table."""
    img = Image()
    for c in img.channels[:4]:
        c.type, c.gain, c.offset, c.count_size = LINEAR, 0.01, -25, 0.01
        c.limits, c.lo_mv, c.hi_mv = True, 200, 4800
    img.channels[2].type, img.channels[2].table = TABLE, [[500, -20], [2500, 0], [4500, 20]]
    return img


def read(sim):
    return struct.unpack("<4h", sim.last(6))


def put(sim, *units):
    for ch, u in enumerate(units):
        sim.c.sim_set_mv(ch, 2500 + 100 * u)
    sim.run(0.05)


def test_heave_roll_and_back_to_the_wheels(library, tmp_path):
    sim = Sim(library, tmp_path, flash_with(image()))
    for wheels in ((10, 10, 10, 10), (0, 20, 0, 20), (15, -5, -8, 12)):
        put(sim, *wheels)
        fh, fr, rh, rr = read(sim)
        for heave, roll, left, right, track in (
                (fh, fr, wheels[0], wheels[1], FRONT),
                (rh, rr, wheels[2] * 0.5, wheels[3] * 0.5, REAR)):
            assert heave * 0.005 == pytest.approx((left + right) / 2, abs=0.02)
            assert roll * 0.0005 == pytest.approx(
                math.degrees(math.atan((right - left) / track)), abs=0.003)
            half = track / 2 * math.tan(math.radians(roll * 0.0005))
            assert heave * 0.005 - half == pytest.approx(left, abs=0.05)
            assert heave * 0.005 + half == pytest.approx(right, abs=0.05)


def test_a_bad_pot_invalidates_only_its_axle(library, tmp_path):
    sim = Sim(library, tmp_path, flash_with(image()))
    put(sim, 5, 5, 5, 5)
    sim.c.sim_set_mv(1, 0)  # wire off
    sim.run(0.05)
    assert read(sim) == (-32768, -32768, pytest.approx(500, abs=4), pytest.approx(0, abs=6))


def test_nothing_is_made_up_without_calibration_or_track(sim, make_sim, tmp_path):
    put(sim, 0, 0, 0, 0)
    assert read(sim) == (-32768,) * 4
    text = (FIRMWARE / "config" / "config_rush.c").read_text()
    config = tmp_path / "no_track.c"
    config.write_text(text.replace("track_mm = 1900", "track_mm = 0"))
    known = Sim(build(tmp_path, config=config), tmp_path, flash_with(image()))
    put(known, 10, 0, 0, 0)
    heave, roll, _, _ = read(known)
    assert heave == pytest.approx(1000, abs=4) and roll == -32768


def test_rush_as_shipped(make_sim):
    sim = make_sim(flash_with(image()))
    put(sim, -10, 10, 10, -10)
    heave, front, _, rear = read(sim)
    assert heave == pytest.approx(0, abs=4)
    # atan(20 / 1900) = 0.6031 deg
    assert front * 0.0005 == pytest.approx(0.6031, abs=0.003)
    assert rear * 0.0005 == pytest.approx(-0.6031, abs=0.003)
