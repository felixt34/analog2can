"""The calibration window."""

import json
import queue
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from serial.tools import list_ports

from . import dbc, fit
from .board import Board, BoardError, open_bus
from .image import LINEAR, NONE, POINTS, TABLE, Channel, Image

CONNECTIONS = {
    "USB cable to the Nucleo (or J1 serial)": "nucleo",
    "CANable type adapter, serial (slcan)": "slcan",
    "CANable type adapter, candleLight": "gs_usb",
    "PEAK PCAN-USB": "pcan",
}
SERIAL = ("nucleo", "slcan")
BITRATES = ["1000000", "500000", "250000", "125000"]
STEADY_MV = 20  # recording warns when the signal moved more than this
KINDS = {"Not calibrated (sends mV)": NONE, "Straight line": LINEAR, "Table": TABLE}


def number(text: str, what: str) -> float:
    try:
        return float(text.strip().replace(",", "."))  # a French decimal comma is fine
    except ValueError:
        raise ValueError(f"{what}: “{text}” is not a number") from None


def show(value, digits, unit):
    return "not valid" if value is None else f"{value:.{digits}f} {unit}"


class App:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.board = None
        self.image = Image()
        self.points = [[] for _ in range(8)]  # recorded (mV, true value), per channel
        self.channel = 0
        self.busy = False
        self.unsent = False
        self.results = queue.Queue()
        root.title("Analog-to-CAN calibration")
        root.minsize(1000, 640)
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.columnconfigure(1, weight=1)
        root.rowconfigure(1, weight=1)
        self._build_connection()
        self._build_live()
        self._build_editor()
        self._build_actions()
        self.show_channel()
        self.refresh()

    # ---- layout ----
    def _build_connection(self):
        f = ttk.Frame(self.root, padding=8)
        f.grid(row=0, column=0, columnspan=2, sticky="ew")
        self.kind = tk.StringVar(value=next(iter(CONNECTIONS)))
        self.port, self.bitrate = tk.StringVar(), tk.StringVar(value=BITRATES[0])
        self.base = tk.StringVar(value="6A0")
        ttk.Label(f, text="Connection").pack(side="left")
        kind = ttk.Combobox(f, textvariable=self.kind, values=list(CONNECTIONS),
                            state="readonly", width=38)
        kind.pack(side="left", padx=4)
        kind.bind("<<ComboboxSelected>>", lambda _: self.list_ports())
        ttk.Label(f, text="Port").pack(side="left")
        self.port_box = ttk.Combobox(f, textvariable=self.port, width=14,
                                     postcommand=self.list_ports)
        self.port_box.pack(side="left", padx=4)
        ttk.Label(f, text="Bit rate").pack(side="left")
        ttk.Combobox(f, textvariable=self.bitrate, values=BITRATES, width=9).pack(
            side="left", padx=4)
        ttk.Label(f, text="Base ID (hex)").pack(side="left")
        ttk.Entry(f, textvariable=self.base, width=5).pack(side="left", padx=4)
        self.connect_button = ttk.Button(f, text="Connect", command=self.toggle_connection)
        self.connect_button.pack(side="left", padx=8)
        self.list_ports()

    def _build_live(self):
        f = ttk.LabelFrame(self.root, text="Live", padding=8)
        f.grid(row=1, column=0, sticky="nsew", padx=8)
        f.rowconfigure(0, weight=1)
        columns = {"n": ("", 25), "name": ("Name", 110), "mv": ("Input mV", 80),
                   "value": ("Value", 90), "unit": ("Unit", 60)}
        self.tree = ttk.Treeview(f, columns=list(columns), show="headings", height=8,
                                 selectmode="browse")
        for key, (title, width) in columns.items():
            self.tree.heading(key, text=title)
            self.tree.column(key, width=width, anchor="e" if key in ("mv", "value") else "w")
        for i in range(8):
            self.tree.insert("", "end", iid=str(i))
        self.tree.tag_configure("fault", foreground="#b00020")
        self.tree.grid(row=0, column=0, sticky="nsew")
        self.tree.bind("<<TreeviewSelect>>", self.on_select)
        self.frequency_text, self.supply_text = tk.StringVar(), tk.StringVar()
        self.fault_text, self.suspension_text = tk.StringVar(), tk.StringVar()
        ttk.Label(f, textvariable=self.frequency_text).grid(row=1, column=0, sticky="w", pady=(8, 0))
        ttk.Label(f, textvariable=self.supply_text).grid(row=2, column=0, sticky="w")
        ttk.Label(f, textvariable=self.fault_text, foreground="#b00020", wraplength=360).grid(
            row=4, column=0, sticky="w")
        ttk.Label(f, textvariable=self.suspension_text).grid(row=3, column=0, sticky="w")

    def _build_editor(self):
        f = self.editor = ttk.LabelFrame(self.root, padding=8)
        f.grid(row=1, column=1, sticky="nsew", padx=(0, 8))
        f.columnconfigure(3, weight=1)
        f.rowconfigure(4, weight=1)
        self.name, self.unit, self.count = tk.StringVar(), tk.StringVar(), tk.StringVar()
        self.lo, self.hi = tk.StringVar(), tk.StringVar()
        self.ratio, self.limits = tk.BooleanVar(), tk.BooleanVar()
        self.kind_name, self.truth = tk.StringVar(), tk.StringVar()
        self.range_text, self.result_text = tk.StringVar(), tk.StringVar()

        def entry(row, column, text, var, width=12):
            ttk.Label(f, text=text).grid(row=row, column=column, sticky="w", pady=2)
            e = ttk.Entry(f, textvariable=var, width=width)
            e.grid(row=row, column=column + 1, sticky="w", padx=4)
            return e

        entry(0, 0, "Name", self.name, 14)
        entry(0, 2, "Unit", self.unit, 8)
        entry(1, 0, "Resolution on CAN", self.count, 14)
        ttk.Label(f, textvariable=self.range_text, foreground="#555").grid(
            row=1, column=2, columnspan=2, sticky="w")
        ttk.Checkbutton(f, variable=self.ratio, command=self.on_ratio,
                        text="Follows the 5 V supply (potentiometers, most pressure sensors)"
                        ).grid(row=2, column=0, columnspan=4, sticky="w")
        row = ttk.Frame(f)
        row.grid(row=3, column=0, columnspan=4, sticky="w", pady=(0, 6))
        ttk.Checkbutton(row, variable=self.limits,
                        text="Report a sensor fault outside").pack(side="left")
        ttk.Entry(row, textvariable=self.lo, width=7).pack(side="left", padx=4)
        ttk.Label(row, text="to").pack(side="left")
        ttk.Entry(row, textvariable=self.hi, width=7).pack(side="left", padx=4)
        ttk.Label(row, text="mV").pack(side="left")

        points = ttk.LabelFrame(f, text="Points", padding=6)
        points.grid(row=4, column=0, columnspan=4, sticky="nsew")
        points.columnconfigure(0, weight=1)
        points.rowconfigure(1, weight=1)
        top = ttk.Frame(points)
        top.grid(row=0, column=0, sticky="ew", pady=(0, 4))
        ttk.Label(top, text="True value now").pack(side="left")
        e = ttk.Entry(top, textvariable=self.truth, width=10)
        e.pack(side="left", padx=4)
        e.bind("<Return>", lambda _: self.guard(self.record))
        ttk.Button(top, text="Record point", command=lambda: self.guard(self.record)).pack(
            side="left")
        ttk.Button(top, text="Delete point", command=self.delete_point).pack(side="left", padx=4)
        ttk.Button(top, text="Set zero here", command=lambda: self.guard(self.zero)).pack(
            side="left")
        ttk.Button(top, text="NTC table…", command=self.ntc_dialog).pack(side="left", padx=4)
        self.point_tree = ttk.Treeview(points, columns=("mv", "true", "error"), show="headings",
                                       height=8)
        for key, title in (("mv", "Input mV"), ("true", "True value"), ("error", "Error")):
            self.point_tree.heading(key, text=title)
            self.point_tree.column(key, width=100, anchor="e")
        self.point_tree.grid(row=1, column=0, sticky="nsew")

        row = ttk.Frame(f)
        row.grid(row=5, column=0, columnspan=4, sticky="ew", pady=(6, 0))
        ttk.Label(row, text="Calibration").pack(side="left")
        box = ttk.Combobox(row, textvariable=self.kind_name, values=list(KINDS), state="readonly",
                           width=26)
        box.pack(side="left", padx=4)
        box.bind("<<ComboboxSelected>>", lambda _: self.guard(self.on_kind))
        ttk.Label(f, textvariable=self.result_text, wraplength=560).grid(
            row=6, column=0, columnspan=4, sticky="w", pady=(4, 0))
        for var in (self.name, self.unit, self.count):
            var.trace_add("write", lambda *_: self.show_range())

    def _build_actions(self):
        f = ttk.Frame(self.root, padding=8)
        f.grid(row=2, column=0, columnspan=2, sticky="ew")
        self.board_buttons = [
            ttk.Button(f, text="Read from board", command=lambda: self.guard(self.read_board)),
            ttk.Button(f, text="Try on board", command=lambda: self.guard(self.try_board)),
            ttk.Button(f, text="Save to board", command=lambda: self.guard(self.save_board)),
        ]
        for b in self.board_buttons:
            b.pack(side="left", padx=(0, 4))
        for text, command in (("Export DBC…", self.export_dbc), ("Save file…", self.save_file),
                              ("Open file…", self.open_file)):
            ttk.Button(f, text=text, command=lambda c=command: self.guard(c)).pack(
                side="right", padx=(4, 0))
        self.message = tk.StringVar(value="Not connected")
        ttk.Label(self.root, textvariable=self.message, padding=(8, 0, 8, 8)).grid(
            row=3, column=0, columnspan=2, sticky="w")

    # ---- helpers ----
    def guard(self, action):
        """Run a button's action and show what went wrong, if anything."""
        try:
            action()
        except (ValueError, BoardError, OSError) as e:
            messagebox.showerror("Analog-to-CAN calibration", str(e), parent=self.root)

    def in_background(self, text, work, done):
        """Talking to the board takes seconds: keep the window alive meanwhile."""
        if self.busy:
            return
        self.busy = True
        self.message.set(text)

        def run():
            try:
                self.results.put((done, work(), None))
            except Exception as e:  # shown to the user, whatever it is
                self.results.put((done, None, e))

        threading.Thread(target=run, daemon=True).start()

    @property
    def current(self) -> Channel:
        return self.image.channels[self.channel]

    # ---- connection ----
    def list_ports(self):
        kind = CONNECTIONS[self.kind.get()]
        if kind in SERIAL:
            found = list_ports.comports()
            values = [p.device for p in found]
            # The ST-LINK on a Nucleo has ST's USB vendor ID.
            best = [p.device for p in found if p.vid == 0x0483 and kind == "nucleo"]
        else:
            values, best = (["0"] if kind == "gs_usb" else ["PCAN_USBBUS1"]), []
        self.port_box["values"] = values
        if self.port.get() not in values:
            self.port.set((best or values or [""])[0])

    def toggle_connection(self):
        if self.board:
            self.disconnect("Not connected")
        else:
            self.guard(self.connect)

    def connect(self):
        kind, port = CONNECTIONS[self.kind.get()], self.port.get()
        if not port:
            raise ValueError("choose a port first")
        bitrate = int(number(self.bitrate.get(), "Bit rate"))
        try:
            base = int(self.base.get(), 16)
        except ValueError:
            raise ValueError("Base ID: write it in hexadecimal, like 6A0") from None
        if not 0 <= base <= 0x7F0:
            raise ValueError("Base ID: must be between 0 and 7F0")

        def work():
            board = Board(open_bus(kind, port, bitrate), base)
            try:
                return board, board.hello(), board.read()
            except BaseException:
                board.close()
                raise

        def done(result):
            self.board, firmware, image = result
            self.connect_button["text"] = "Disconnect"
            if self.unsent and not messagebox.askyesno(
                    "Analog-to-CAN calibration", "Replace the calibration in this window "
                    "with the one from the board?", parent=self.root):
                self.message.set("Connected. This window still holds your own calibration.")
                return
            self.load(image)
            self.message.set(f"Connected to {image.car}, firmware {firmware}")

        self.in_background("Connecting…", work, done)

    def disconnect(self, text):
        board, self.board = self.board, None
        if board:
            board.close()
        self.connect_button["text"] = "Connect"
        self.message.set(text)

    # ---- the channel being edited ----
    def load(self, image, points=None):
        self.image = image
        if points is None:  # a table holds its own points, a line does not
            points = [[tuple(p) for p in c.table] for c in image.channels]
        self.points = points
        self.unsent = False
        self.show_channel()

    def on_select(self, _event):
        chosen = self.tree.selection()
        if not chosen or int(chosen[0]) == self.channel:
            return
        try:
            self.store_fields()
        except ValueError as e:
            self.tree.selection_set(str(self.channel))
            messagebox.showerror("Analog-to-CAN calibration", str(e), parent=self.root)
            return
        self.channel = int(chosen[0])
        self.show_channel()

    def show_channel(self):
        c = self.current
        self.editor["text"] = f"Analog {self.channel + 1}"
        self.name.set(c.name)
        self.unit.set(c.unit)
        self.count.set(f"{c.count_size:.6g}")
        self.ratio.set(c.ratiometric)
        self.limits.set(c.limits)
        self.lo.set(f"{c.lo_mv:.6g}")
        self.hi.set(f"{c.hi_mv:.6g}")
        self.kind_name.set(next(k for k, v in KINDS.items() if v == c.type))
        self.truth.set("")
        self.tree.selection_set(str(self.channel))
        self.show_points()

    def store_fields(self):
        """Move the entry fields into the calibration."""
        c = self.current
        count = number(self.count.get(), "Resolution on CAN")
        lo, hi = number(self.lo.get(), "Lower limit"), number(self.hi.get(), "Upper limit")
        if count <= 0:
            raise ValueError("Resolution on CAN: must be above 0")
        if self.limits.get() and lo >= hi:
            raise ValueError("the lower fault limit must be below the upper one")
        new = dict(name=self.name.get().strip(), unit=self.unit.get().strip(), count_size=count,
                   lo_mv=lo, hi_mv=hi, limits=self.limits.get(), ratiometric=self.ratio.get())
        for key, value in new.items():
            old = getattr(c, key)
            # The board keeps 32-bit floats: what is shown rounded has not changed.
            same = f"{old:.6g}" == f"{value:.6g}" if isinstance(value, float) else old == value
            if not same:
                setattr(c, key, value)
                self.unsent = True

    def show_range(self):
        try:
            reach = 32767 * number(self.count.get(), "")
            self.range_text.set(f"covers ±{reach:.5g} {self.unit.get()}")
        except ValueError:
            self.range_text.set("")

    def on_ratio(self):
        if self.points[self.channel]:
            messagebox.showinfo("Analog-to-CAN calibration", "The recorded points were measured "
                                "with the old setting. Record them again.", parent=self.root)

    def on_kind(self):
        kind = KINDS[self.kind_name.get()]
        c = self.current
        if kind == NONE:
            c.type, c.table, c.gain, c.offset = NONE, [], 0.0, 0.0
        else:
            try:
                fit.apply_points(c, self.points[self.channel], kind)
            except (ValueError, ZeroDivisionError) as e:
                self.kind_name.set(next(k for k, v in KINDS.items() if v == c.type))
                raise ValueError(str(e) if str(e) and self.points[self.channel]
                                 else "record at least 2 points first") from None
        self.unsent = True
        self.show_points()

    def refit(self):
        """After a change to the points. While there are too few of them, the
        calibration stays as it was, so one point is a quick check of it."""
        c, points = self.current, self.points[self.channel]
        try:
            fit.apply_points(c, points, c.type or LINEAR)
        except (ValueError, ZeroDivisionError):
            pass
        self.kind_name.set(next(k for k, v in KINDS.items() if v == c.type))
        self.unsent = True
        self.show_points()

    def record(self):
        if not self.board:
            raise ValueError("connect to the board first")
        truth = number(self.truth.get(), "True value")
        points = self.points[self.channel]
        if len(points) >= POINTS:
            raise ValueError(f"{POINTS} points is the most the board can keep")
        mv, spread = self.board.average_mv(self.channel, self.ratio.get())
        if spread > STEADY_MV and not messagebox.askyesno(
                "Analog-to-CAN calibration", f"The signal moved by {spread:.0f} mV during the last "
                "second. Record it anyway?", parent=self.root):
            return
        points.append((mv, truth))
        points.sort()
        self.truth.set("")
        self.refit()

    def delete_point(self):
        chosen = sorted((int(i) for i in self.point_tree.selection()), reverse=True)
        for i in chosen:
            del self.points[self.channel][i]
        if chosen:
            self.refit()

    def zero(self):
        if not self.board:
            raise ValueError("connect to the board first")
        target = number(self.truth.get() or "0", "True value")
        c = self.current
        mv, _ = self.board.average_mv(self.channel, self.ratio.get())
        if c.type != NONE:
            shift = target - c.convert(mv)
        fit.zero(c, mv, target)
        # Shift the points too, or the next recorded point would undo the zero.
        self.points[self.channel] = [(x, y + shift) for x, y in self.points[self.channel]]
        self.unsent = True
        self.show_points()

    def show_points(self):
        c, points = self.current, self.points[self.channel]
        self.point_tree.delete(*self.point_tree.get_children())
        errors = fit.errors(c, points) if c.type != NONE else [None] * len(points)
        for i, ((mv, true), error) in enumerate(zip(points, errors)):
            self.point_tree.insert("", "end", iid=str(i), values=(
                f"{mv:.1f}", f"{true:.5g}", "" if error is None else f"{error:+.3g}"))
        if c.type == LINEAR:
            text = f"value = {c.gain:.6g} × mV {c.offset:+.6g}"
            if len(points) > 2:
                text += f"     largest error {max(map(abs, errors)):.3g} {c.unit}"
        elif c.type == TABLE:
            text = (f"{len(c.table)} points, straight lines between them. Outside "
                    f"{c.table[0][0]:.0f} to {c.table[-1][0]:.0f} mV the end value is held.")
        else:
            text = "Record 2 points or more: type the true value, hold still, press Record point."
        self.result_text.set(text)

    def ntc_dialog(self):
        window = tk.Toplevel(self.root)
        window.title("NTC thermistor")
        window.transient(self.root)
        ttk.Label(window, padding=8, wraplength=380, text=(
            "For a two-wire NTC between the input and ground, with this channel's 2.49 kΩ pull-up "
            "resistor fitted. Take R25 and Beta from the sensor's datasheet.")).grid(
                row=0, column=0, columnspan=2)
        fields = []
        for i, (text, value) in enumerate((("R25 (Ω)", "10000"), ("Beta (K)", "3950"),
                                           ("Lowest °C", "0"), ("Highest °C", "120"))):
            var = tk.StringVar(value=value)
            ttk.Label(window, text=text).grid(row=i + 1, column=0, sticky="e", pady=2)
            ttk.Entry(window, textvariable=var, width=10).grid(row=i + 1, column=1, sticky="w",
                                                               padx=6)
            fields.append((text, var))

        def use():
            r25, beta, low, high = (number(v.get(), t) for t, v in fields)
            if r25 <= 0 or beta <= 0 or low <= -273:
                raise ValueError("R25 and Beta must be above 0")
            self.points[self.channel] = [tuple(p) for p in fit.ntc_table(r25, beta, low, high)]
            self.current.type = TABLE
            self.unit.set("degC")
            self.count.set("0.1")
            self.ratio.set(True)  # the pull-up goes to the same 5 V
            self.refit()
            window.destroy()

        ttk.Button(window, text="Make the table", command=lambda: self.guard(use)).grid(
            row=5, column=0, columnspan=2, pady=8)

    # ---- board and files ----
    def _need_board(self):
        if not self.board:
            raise ValueError("connect to the board first")

    def read_board(self):
        self._need_board()
        if self.unsent and not messagebox.askyesno(
                "Analog-to-CAN calibration", "Drop the changes in this window?",
                parent=self.root):
            return

        def done(image):
            self.load(image)
            self.message.set("Read from the board")

        self.in_background("Reading…", self.board.read, done)

    def _send(self, action, text, success):
        self._need_board()
        self.store_fields()
        image = Image.unpack(self.image.pack())  # a copy, so later edits do not mix in

        def done(_):
            if image.same_calibration(self.image):
                self.unsent = False
            self.message.set(success)

        self.in_background(text, lambda: action(image), done)

    def try_board(self):
        self._send(self.board and self.board.apply, "Sending…",
                   "The board uses this calibration until it is switched off")

    def save_board(self):
        self._send(self.board and self.board.save, "Saving…",
                   "Saved in the board and checked")

    def save_file(self):
        self.store_fields()
        path = filedialog.asksaveasfilename(
            parent=self.root, defaultextension=".json", filetypes=[("Calibration", "*.json")],
            initialfile=f"{self.image.car or 'calibration'}.json")
        if path:
            data = json.loads(self.image.to_json())
            data["points"] = self.points
            with open(path, "w", encoding="utf-8") as f:
                json.dump(data, f, indent=2, ensure_ascii=False)
            self.message.set(f"Saved {path}")

    def open_file(self):
        path = filedialog.askopenfilename(parent=self.root,
                                          filetypes=[("Calibration", "*.json")])
        if not path:
            return
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            points = data.pop("points", None)
            image = Image.from_json(json.dumps(data))
            if points is not None:
                points = [[(float(x), float(y)) for x, y in ch] for ch in points]
                if len(points) != 8:
                    raise ValueError
        except (ValueError, TypeError, KeyError, AttributeError):
            raise ValueError("this is not a calibration file") from None
        if image.car and self.image.car and image.car != self.image.car and self.board:
            if not messagebox.askyesno(
                    "Analog-to-CAN calibration", f"This file is for {image.car}, and the board "
                    f"says {self.image.car}. Open it anyway?", parent=self.root):
                return
        self.load(image, points)
        self.unsent = True
        self.message.set(f"Opened {path}. Press Save to board to use it.")

    def export_dbc(self):
        self.store_fields()
        path = filedialog.asksaveasfilename(
            parent=self.root, defaultextension=".dbc", filetypes=[("CAN database", "*.dbc")],
            initialfile=f"analog2can-{self.image.car or 'board'}.dbc")
        if path:
            # Only RUSH's firmware sends heave and roll. Ask the board, if there is one.
            suspension = bool(self.board.suspension) if self.board else self.image.car == "RUSH"
            with open(path, "w", encoding="cp1252", errors="replace") as f:
                f.write(dbc.export(self.image, int(self.base.get(), 16), suspension))
            self.message.set(f"Exported {path}")

    # ---- five times a second ----
    def refresh(self):
        while not self.results.empty():
            done, result, error = self.results.get()
            self.busy = False
            if error:
                self.message.set(f"Failed: {error}")
                messagebox.showerror("Analog-to-CAN calibration", str(error), parent=self.root)
            else:
                done(result)
        if self.board and self.board.error:
            self.disconnect(f"Connection lost: {self.board.error}")
        for b in self.board_buttons:
            b["state"] = "normal" if self.board and not self.busy else "disabled"
        self.connect_button["state"] = "disabled" if self.busy else "normal"
        self.show_live()
        self.root.after(200, self.refresh)

    def show_live(self):
        b = self.board
        faults = b.status.faults if b and b.status else []
        for i, c in enumerate(self.image.channels):
            mv = b.raw_mv[i] if b else None
            value = ""
            if mv is not None:
                k = b.supply_correction() if c.ratiometric else 1.0
                bad = c.limits and not c.lo_mv <= mv <= c.hi_mv
                value = "fault" if bad else f"{c.convert(mv * k):.5g}"
            self.tree.item(str(i), values=(
                i + 1, c.name, "" if mv is None else f"{mv:.1f}", value, c.unit),
                tags=("fault",) if f"Analog {i + 1}" in faults else ())
        self.suspension_text.set("" if not b or not b.suspension else "\n".join(
            f"{axle}: heave {show(heave, 2, 'mm')}   roll {show(roll, 3, 'deg')}"
            for axle, heave, roll in (("Front", *b.suspension[:2]), ("Rear", *b.suspension[2:]))))
        if not b or not b.status:
            self.frequency_text.set("")
            self.supply_text.set("")
            self.fault_text.set("")
            return
        self.frequency_text.set("Frequency 1 to 4:  " + "   ".join(
            "?" if hz is None else f"{hz:.1f}" for hz in b.hz) + "  Hz")
        s = b.status
        self.supply_text.set(
            f"Battery {s.battery_v:.1f} V   Sensor 5 V: {s.sensor_a_v:.3f} V / {s.sensor_b_v:.3f} V"
            if s.sensor_a_v or s.battery_v else "Supplies are not measured on this board")
        self.fault_text.set("Faults: " + ", ".join(faults) if faults else "")

    def close(self):
        if self.unsent and not messagebox.askyesno(
                "Analog-to-CAN calibration", "Some changes are not in the board. Close anyway?",
                parent=self.root):
            return
        self.disconnect("")
        self.root.destroy()


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()
