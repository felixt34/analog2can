"""Drives the real window against the simulated board. Needs a display."""

import time
import tkinter as tk

import pytest

from a2c_cal import gui
from a2c_cal.image import LINEAR, TABLE
from conftest import SimBus


@pytest.fixture
def app(sim, monkeypatch):
    try:
        root = tk.Tk()
    except tk.TclError:
        pytest.skip("no display")
    shown = []
    monkeypatch.setattr(gui, "open_bus", lambda *a: SimBus(sim))
    monkeypatch.setattr(gui.messagebox, "showerror", lambda t, text, **k: shown.append(text))
    monkeypatch.setattr(gui.messagebox, "askyesno", lambda *a, **k: True)
    a = gui.App(root)
    a.errors = shown
    yield a
    a.close()


def spin(app, seconds=0.0, until=lambda: False, limit=20):
    end = time.monotonic() + (seconds or limit)
    while time.monotonic() < end and not until():
        app.root.update()
        time.sleep(0.01)


def test_calibrate_a_shock_pot_from_start_to_finish(app, sim, tmp_path, monkeypatch):
    app.guard(app.record)
    assert app.errors == ["connect to the board first"]
    app.errors.clear()

    app.port.set("COM3")
    app.connect_button.invoke()
    spin(app, until=lambda: app.board)
    assert app.message.get() == "Connected to RUSH, firmware 1"

    app.name.set("Shock FL")
    app.unit.set("mm")
    app.count.set("0,01")
    app.ratio.set(True)
    for mv, truth in ((500, "0"), (2480, "50,0"), (4460, "100")):
        sim.c.sim_set_mv(0, mv)
        spin(app, 1.6)
        app.truth.set(truth)
        app.guard(app.record)
    assert app.errors == []
    channel = app.image.channels[0]
    assert channel.type == LINEAR and channel.gain == pytest.approx(100 / 3960, rel=1e-3)

    app.board_buttons[2].invoke()
    spin(app, until=lambda: app.message.get().startswith("Saved"))
    assert not app.unsent
    spin(app, 0.5)
    assert app.board.counts[0] == pytest.approx(10000, abs=5)
    assert float(app.tree.set("0", "value")) == pytest.approx(100, abs=0.05)

    # A file keeps the points as well.
    path = str(tmp_path / "rush.json")
    monkeypatch.setattr(gui.filedialog, "asksaveasfilename", lambda **k: path)
    monkeypatch.setattr(gui.filedialog, "askopenfilename", lambda **k: path)
    app.save_file()
    points = app.points
    app.load(gui.Image())
    app.open_file()
    assert app.points == points and app.image.channels[0].name == "Shock FL"


def test_one_point_keeps_the_calibration_and_bad_numbers_are_refused(app, sim):
    app.port.set("COM3")
    app.connect_button.invoke()
    spin(app, until=lambda: app.board)
    c = app.current
    c.type, c.gain, c.offset = LINEAR, 0.02, -5.0
    sim.c.sim_set_mv(0, 1000)
    spin(app, 1.6)
    app.truth.set("16")
    app.record()
    assert (c.type, c.gain, c.offset) == (LINEAR, 0.02, -5.0)
    app.truth.set("0")
    app.zero()
    assert c.convert(1000) == pytest.approx(0, abs=0.01)

    app.count.set("abc")
    app.tree.selection_set("1")
    spin(app, 0.2)
    assert app.channel == 0 and "not a number" in app.errors[0]
    app.count.set("1")
    app.tree.selection_set("4")
    spin(app, 0.2)
    assert app.channel == 4 and app.editor["text"] == "Analog 5"
    app.points[4] = [(1000.0, 90.0), (2000.0, 50.0), (3000.0, 30.0)]
    app.kind_name.set("Table")
    app.on_kind()
    assert app.current.type == TABLE and len(app.current.table) == 3
