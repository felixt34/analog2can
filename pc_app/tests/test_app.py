"""The PC app's own code, and the app talking to the firmware code."""

import json
import os
import pty
import struct
import threading
import time
import tty

import cantools
import pytest
from a2c_cal import dbc, fit
from a2c_cal.board import Board, BoardError, open_bus
from a2c_cal.image import LINEAR, SIZE, TABLE, Channel, Image

from conftest import SimBus


def example():
    img = Image(car="RUSH")
    c = img.channels[0]
    c.name, c.unit, c.count_size = "Shock FL", "mm", 0.01
    fit.apply_points(c, [(500, 0), (2480, 50)], LINEAR)
    t = img.channels[4]
    t.name, t.unit, t.count_size, t.ratiometric = "Oil temp", "°C", 0.1, True
    t.type, t.table = TABLE, fit.ntc_table(2000, 3500, 0, 150)
    return img


def test_image_round_trips():
    img = example()
    assert len(img.pack()) == SIZE
    assert Image.unpack(img.pack()).pack() == img.pack()
    assert Image.from_json(img.to_json()).pack() == img.pack()
    damaged = bytearray(img.pack())
    damaged[200] ^= 1
    with pytest.raises(ValueError, match="checksum"):
        Image.unpack(bytes(damaged))


def test_long_accented_text_still_fits():
    img = Image(car="é" * 40)
    img.channels[0].name, img.channels[0].unit = "Pression d'huile", "°C" * 9
    back = Image.unpack(img.pack())
    assert back.car == "é" * 7
    assert (back.channels[0].name, back.channels[0].unit) == ("Pression d'", "°C°C")


def test_line_fit():
    assert fit.fit_line([(500, 0), (2480, 50)]) == pytest.approx((0.0252525, -12.62626), rel=1e-5)
    c = Channel()
    points = [(1000, 10.1), (2000, 19.9), (3000, 30.1), (4000, 39.9)]
    fit.apply_points(c, points, LINEAR)
    assert (c.gain, c.offset) == pytest.approx((0.00996, 0.1))
    assert sum(fit.errors(c, points)) == pytest.approx(0, abs=1e-9)
    for bad in ([(1, 1)], [(5, 1), (5, 2)]):
        with pytest.raises(ValueError):
            fit.apply_points(c, bad, LINEAR)
        with pytest.raises(ValueError):
            fit.apply_points(c, bad, TABLE)


def test_zero():
    c = Channel()
    fit.apply_points(c, [(500, 0), (2480, 50)], LINEAR)
    fit.zero(c, 1490)
    assert c.convert(1490) == pytest.approx(0) and c.convert(2480) == pytest.approx(25)
    fit.apply_points(c, [(500, 0), (1000, 20), (2000, 30)], TABLE)
    fit.zero(c, 1000, 5)
    assert [y for _, y in c.table] == [-15, 5, 15]


def test_ntc_table_matches_hand_calculation():
    # 25 C: 2000 ohm || 82,900 ohm = 1952.9; 5000 * 1952.9 / (1952.9 + 2490) = 2197.8 mV
    table = fit.ntc_table(2000, 3500, 25, 100)
    assert table[-1] == pytest.approx([2197.8, 25], abs=0.1)
    assert table[0][1] == 100


def test_dbc_is_valid_and_decodes():
    db = cantools.database.load_string(dbc.export(example(), suspension=True), "dbc")
    assert db.get_message_by_name("A2C_Analog_1_4").decode(
        (2500).to_bytes(2, "little") + bytes(6))["Shock_FL"] == pytest.approx(25.0)
    assert db.get_message_by_name("A2C_Analog_5_8").get_signal_by_name("Oil_temp").unit == "°C"
    assert sorted(m.frame_id for m in db.messages) == [0x6A0 + i for i in range(10)]
    decoded = db.get_message_by_name("A2C_Suspension").decode(struct.pack("<4h", 2500, -3000, 0, 0))
    assert (decoded["Front_Heave"], decoded["Front_Roll"]) == pytest.approx((12.5, -1.5))


@pytest.mark.parametrize("lose_every", [0, 101])
def test_app_calibrates_the_firmware(sim, make_sim, lose_every):
    for ch, mv in ((0, 1490), (4, 2000)):
        sim.c.sim_set_mv(ch, mv)
    b = Board(SimBus(sim, lose_every))
    try:
        assert b.hello() == 2
        assert b.read().channels[0].name == "Analog 1"
        img = example()
        b.save(img)
        assert b.read().same_calibration(img)
        time.sleep(0.3)
        assert b.average_mv(0)[0] == pytest.approx(1490, abs=0.5)
        assert b.counts[0] == pytest.approx(2500, abs=2)
        assert b.counts[4] * 0.1 == pytest.approx(img.channels[4].convert(2000), abs=0.2)
        assert b.status.faults == [] and b.status.battery_v == pytest.approx(12.6, abs=0.05)
    finally:
        b.close()
    again = make_sim(sim.flash())  # power off and on
    again.c.sim_set_mv(0, 2480)
    again.run(0.1)
    assert again.analog()[0] == pytest.approx(5000, abs=2)


def test_points_follow_the_5v_supply_like_the_firmware(sim):
    """A line fitted at 4.90 V must give the same value on the board."""
    sim.c.sim_set_mv(17, 4900)
    b = Board(SimBus(sim))
    try:
        points = []
        for mv, truth in ((980, 10), (3920, 40)):
            sim.c.sim_set_mv(0, mv)
            time.sleep(1.5)
            points.append((b.average_mv(0, ratiometric=True)[0], truth))
        assert points[0][0] == pytest.approx(1000, abs=1)
        img = b.read()
        img.channels[0].ratiometric, img.channels[0].count_size = True, 0.01
        fit.apply_points(img.channels[0], points, LINEAR)
        b.apply(img)
        sim.c.sim_set_mv(17, 5100)
        sim.c.sim_set_mv(0, 2550)  # half of the supply
        time.sleep(0.5)
        assert b.counts[0] * 0.01 == pytest.approx(25, abs=0.03)
    finally:
        b.close()


def test_silent_board_gives_a_clear_error():
    class Dead:
        def send(self, m): pass
        def recv(self, t): time.sleep(0.01)
        def shutdown(self): pass
    b = Board(Dead())
    with pytest.raises(BoardError, match="does not answer"):
        b.hello()
    with pytest.raises(BoardError, match="no fresh data"):
        b.average_mv(0)
    b.close()


def test_through_a_real_serial_port_with_slcan(sim):
    """python-can's own SLCAN driver against the firmware's serial code."""
    import ctypes
    master, slave = pty.openpty()
    tty.setraw(slave)
    os.set_blocking(master, False)
    running, sent = True, [0]

    def pump():
        out = (ctypes.c_uint8 * (1 << 20))()
        while running:
            try:
                for byte in os.read(master, 1000):
                    sim.c.sim_uart_push(byte)
            except BlockingIOError:
                pass
            sim.run(0.01)
            n = sim.c.sim_uart_take(out)
            sent[0] += n
            os.write(master, bytes(out[:n]))
            time.sleep(0.01)

    thread = threading.Thread(target=pump)
    thread.start()
    try:
        b = Board(open_bus("nucleo", os.ttyname(slave), 1000000))
        time.sleep(0.5)
        start, t0 = sent[0], time.monotonic()
        time.sleep(1.5)
        assert (sent[0] - start) / (time.monotonic() - t0) < 0.6 * 11520  # room left at 115200
        assert b.read().channels[0].unit == "mV"
        img = example()
        b.apply(img)
        assert b.read().same_calibration(img)
        assert b.raw_mv[0] is not None and b.counts[0] is not None
        b.close()
    finally:
        running = False
        thread.join()
        os.close(master)
        os.close(slave)


def test_files_from_the_8_input_version_still_open():
    data = json.loads(example().to_json())
    data["channels"] = data["channels"][:8]
    img = Image.from_json(json.dumps(data))
    assert len(img.channels) == 16 and img.channels[15].name == "Analog 16"
    assert img.channels[0] == example().channels[0]
