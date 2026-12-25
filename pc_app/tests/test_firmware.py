"""The firmware code itself, running on the pretend board."""

import collections
import struct

import pytest
from a2c_cal import board as proto
from a2c_cal.image import LINEAR, SIZE, TABLE, Image

from conftest import Sim, build

BLANK = bytes([0xFF]) * 8192


def flash_with(img, area=0):
    out = [BLANK, BLANK]
    out[area] = img.pack() + BLANK[SIZE:]
    return out


def command(sim, cmd, offset=0, payload=bytes(4)):
    sim.frames()
    sim.c.sim_can_push(struct.pack("<BBH4s", cmd, 7, offset, payload))
    sim.run(0.004)
    reply = sim.last(0xF)
    assert reply[:2] == bytes([cmd, 7])
    return reply


def load(sim, img):
    command(sim, proto.UNLOCK, payload=proto.KEY)
    raw = img.pack()
    for o in range(0, SIZE, 4):
        command(sim, proto.WRITE, o, raw[o:o + 4])
    return command(sim, proto.APPLY)[2]


@pytest.fixture(scope="module")
def fsae(tmp_path_factory):
    return build(tmp_path_factory.mktemp("fsae"), config="config_fsae.c")


def rates(sim):
    sim.run(1)
    sim.frames()
    sim.run(2)
    n = collections.Counter(i - 0x6A0 for _, i, _ in sim.frames())
    return {offset: count / 2 for offset, count in sorted(n.items())}


def test_message_rates_rush(sim):
    """Analog 1 to 12 and the suspension are fast."""
    assert rates(sim) == {0: 500, 1: 500, 2: 500, 3: 10, 4: 10, 5: 10, 6: 500, 7: 100, 8: 10, 9: 10}


def test_message_rates_fsae(fsae, tmp_path):
    """Only analog 1 to 4 are fast."""
    assert rates(Sim(fsae, tmp_path)) == {
        0: 500, 1: 100, 2: 100, 3: 10, 4: 10, 5: 10, 7: 100, 8: 10, 9: 10}


@pytest.mark.parametrize("ch", [4, 11])
def test_slow_inputs_with_a_fast_filter_do_not_alias(fsae, tmp_path, ch):
    """90 Hz sampled at 100 Hz looks like 10 Hz, so it has to be weakened first."""
    offset = {4: 1, 11: 2}[ch]

    def amplitude(hz):
        sim = Sim(fsae, tmp_path)
        sim.c.sim_set_mv(ch, 2500)
        sim.c.sim_set_wave(ch, 1000, hz)
        sim.run(0.2)
        sim.frames()
        sim.run(1)
        v = [struct.unpack("<4h", d)[ch % 4] for _, i, d in sim.frames() if i == 0x6A0 + offset]
        assert sum(v) / len(v) == pytest.approx(2500, abs=3)
        return (max(v) - min(v)) / 2000

    # 10 ms average: sin(0.9 pi) / (0.9 pi) = 0.109. 53 Hz low-pass at 90 Hz: 0.535.
    assert amplitude(90) == pytest.approx(0.109 * 0.535, abs=0.005)
    assert amplitude(5) > 0.97


def test_uncalibrated_board_sends_millivolts(sim):
    inputs = [0, 500, 1000, 1490, 2480, 3300, 4500, 5000] + [300 * i for i in range(1, 9)]
    for ch, mv in enumerate(inputs):
        sim.c.sim_set_mv(ch, mv)
    sim.run(0.5)
    last = {i - 0x6A0: d for _, i, d in sim.frames()}
    raw = struct.unpack("<16H", b"".join(last[o] for o in (4, 5, 8, 9)))
    counts = struct.unpack("<16h", b"".join(last[o] for o in (0, 1, 2, 7)))
    for ch, mv in enumerate(inputs):
        assert raw[ch] * 0.1 == pytest.approx(mv, abs=0.4)
        assert counts[ch] == pytest.approx(mv, abs=1)
    a, b, channel_faults, board_faults, battery = struct.unpack("<HHHBB", last[3])
    assert (a, b) == (pytest.approx(5000, abs=1), pytest.approx(5000, abs=1))
    assert (channel_faults, board_faults & 0x7F, battery) == (0, 0, 126)


def test_no_garbage_in_the_first_messages(make_sim):
    img = Image()
    img.channels[0].type, img.channels[0].gain, img.channels[0].ratiometric = LINEAR, 1.0, True
    sim = make_sim(flash_with(img))
    sim.c.sim_set_mv(0, 2500)
    sim.run(0.1)
    values = [struct.unpack("<4h", d)[0] for _, i, d in sim.frames() if i == 0x6A0]
    assert len(values) == 50
    assert all(v == pytest.approx(2500, abs=2) for v in values[0:])


def test_shock_pot_example_from_the_plan(make_sim):
    img = Image()
    c = img.channels[0]
    c.type, c.count_size = LINEAR, 0.01
    c.gain = 50 / 1980
    c.offset = -500 * c.gain
    sim = make_sim(flash_with(img))
    for mv, mm in ((500, 0), (1490, 25), (2480, 50)):
        sim.c.sim_set_mv(0, mv)
        sim.run(0.2)
        assert sim.analog()[0] * 0.01 == pytest.approx(mm, abs=0.02)


def test_table_limits_and_saturation(make_sim):
    img = Image()
    t, n = img.channels[4], img.channels[5]
    t.type, t.table, t.count_size = TABLE, [[1000, 100], [2000, 50], [4000, -20]], 0.1
    n.limits, n.lo_mv, n.hi_mv = True, 200, 4800
    img.channels[6].count_size = 0.1  # 5000 mV would be 50,000 counts
    sim = make_sim(flash_with(img))
    sim.c.sim_set_mv(5, 1000)
    for mv, value, fault in ((1500, 75, 0), (3000, 15, 0), (500, 100, 1), (4500, -20, 1)):
        sim.c.sim_set_mv(4, mv)
        sim.run(0.5)
        assert sim.analog()[4] * 0.1 == pytest.approx(value, abs=0.15)
        sim.run(0.2)
        assert sim.faults() == fault << 4
    sim.c.sim_set_mv(4, 1500)
    sim.c.sim_set_mv(5, 0)      # broken wire
    sim.c.sim_set_mv(6, 5000)
    sim.run(0.5)
    assert sim.analog()[6] == 32767
    sim.run(0.2)
    assert sim.faults() == 1 << 5 | 1 << 6


@pytest.mark.parametrize("ch, supply, fault", [(0, 17, 17), (7, 17, 17), (8, 18, 18), (15, 18, 18)])
def test_supply_correction_and_supply_faults(make_sim, ch, supply, fault):
    """Analog 1 to 8 follow the 5 V of plug A, 9 to 16 that of plug B."""
    img = Image()
    img.channels[ch].ratiometric = True
    sim = make_sim(flash_with(img))
    sim.c.sim_set_mv(supply, 4900)
    sim.c.sim_set_mv(ch, 2450)
    sim.run(0.5)
    assert sim.analog()[ch] == pytest.approx(2500, abs=1)
    sim.c.sim_set_mv(supply, 1000)   # shorted: no correction, flag set, still sending
    sim.c.sim_set_mv(16, 11000)
    sim.run(0.5)
    assert sim.analog()[ch] == pytest.approx(2450, abs=1)
    sim.run(0.2)
    assert sim.faults() == 1 << 16 | 1 << fault


def test_commands_need_unlock_and_good_data(sim):
    assert command(sim, proto.WRITE)[2] == 1
    assert command(sim, proto.SAVE)[2] == 1
    assert command(sim, proto.UNLOCK, payload=b"nope")[2] == 1
    assert command(sim, proto.UNLOCK, payload=proto.KEY)[2] == 0
    for offset in (2, SIZE, 0xFFFC):
        assert command(sim, proto.WRITE, offset)[2] == 2
        assert command(sim, proto.READ, offset)[2] == 2
    command(sim, proto.WRITE, 100, b"\x01\x02\x03\x04")
    assert command(sim, proto.APPLY)[2] == 3
    assert command(sim, 99)[2] == 7
    sim.run(61)
    assert command(sim, proto.WRITE)[2] == 1


@pytest.mark.parametrize("break_it", [
    lambda c: setattr(c, "count_size", 0.0),
    lambda c: setattr(c, "count_size", float("nan")),
    lambda c: setattr(c, "gain", float("inf")),
    lambda c: setattr(c, "type", 3),
    lambda c: (setattr(c, "type", TABLE), setattr(c, "table", [[1, 1]])),
    lambda c: (setattr(c, "type", TABLE), setattr(c, "table", [[1, 1], [1, 2]])),
    lambda c: setattr(c, "limits", True),
])
def test_unusable_values_are_refused(sim, break_it):
    img = Image()
    img.channels[3].type = LINEAR
    break_it(img.channels[3])
    assert load(sim, img) == 4
    sim.c.sim_set_mv(3, 1000)
    sim.run(0.1)
    assert sim.analog()[3] == pytest.approx(1000, abs=1)  # the old one is still in use


def test_low_battery_blocks_saving(sim):
    assert load(sim, Image()) == 0
    sim.c.sim_set_mv(16, 8900)
    sim.run(0.1)
    assert command(sim, proto.SAVE)[2] == 5
    assert sim.flash() == [BLANK, BLANK]


def test_power_cut_during_save_keeps_the_previous_calibration(make_sim):
    """Cuts the power at 60 places spread over the erase and the write."""
    flash = None
    for generation in (1, 2, 3):  # so that both areas get overwritten
        sim = make_sim(flash)
        assert load(sim, Image(car=f"gen {generation}")) == 0
        assert command(sim, proto.SAVE)[2] == 0
        flash = sim.flash()

    total = 8192 + SIZE
    kept = collections.Counter()
    for cut in [round(i * total / 59) for i in range(60)] + [total - 1]:
        sim = make_sim(flash)
        assert load(sim, Image(car="new")) == 0
        sim.c.sim_cut_power_after(cut)
        status = command(sim, proto.SAVE)[2]
        after = make_sim(sim.flash())
        raw = b"".join(command(after, proto.READ, o)[4:] for o in range(0, SIZE, 4))
        car = Image.unpack(raw).car
        assert car == ("new" if cut == total else "gen 3"), cut
        assert (status == 0) == (cut == total)
        after.run(0.3)
        assert after.faults() == 0
        kept[car] += 1
    assert kept == {"gen 3": 60, "new": 1}


def test_damaged_storage_is_flagged_and_raw_keeps_flowing(make_sim):
    sim = make_sim([b"\x55" * 8192, BLANK])
    sim.c.sim_set_mv(0, 2500)
    sim.run(0.5)
    frames = sim.frames()
    last = {i - 0x6A0: d for _, i, d in frames}
    assert struct.unpack("<4h", last[0]) == (-32768,) * 4
    assert struct.unpack("<4H", last[4])[0] == pytest.approx(25000, abs=4)
    assert last[3][6] & 0x7F == 1 << 3
    assert load(sim, Image()) == 0   # the app can repair it
    sim.run(0.3)
    assert sim.faults() == 0


def test_bus_off_retries_and_no_stale_frames(sim):
    sim.run(0.1)
    sim.c.sim_set_bus_off(True)
    sim.run(1)
    assert 8 <= sim.c.sim_restarts() <= 10
    sim.frames()
    sim.c.sim_set_bus_off(False)
    sim.run(0.02)
    assert min(ms for ms, _, _ in sim.frames()) >= 1100
    sim.run(0.2)
    assert sim.faults() == 1 << 21
    feeds = sim.c.sim_feeds()
    sim.c.sim_set_disconnected(True)
    sim.run(1)
    assert sim.c.sim_feeds() == feeds + 500 and sim.c.sim_aborts() >= 8


def test_slower_rate_for_a_slow_bus(tmp_path):
    config = (tmp_path / "config_slow.c")
    from conftest import FIRMWARE
    config.write_text((FIRMWARE / "config/config_rush.c").read_text()
                      .replace("fast_divider = 1", "fast_divider = 2"))
    sim = Sim(build(tmp_path, config=str(config)), tmp_path)
    sim.c.sim_set_mv(0, 2500)
    sim.run(1)
    fast = [struct.unpack("<4h", d)[0] for _, i, d in sim.frames() if i == 0x6A0]
    assert len(fast) == 250 and set(fast) == {2500}
