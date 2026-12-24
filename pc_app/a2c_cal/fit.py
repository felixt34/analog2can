"""Turn recorded points into a calibration."""

import math

from .image import LINEAR, POINTS, TABLE, Channel

PULL_UP_OHM = 2490.0       # R52 to R59, fitted for two-wire sensors
INPUT_OHM = 33000 + 49900  # the board's input divider, in parallel with the sensor


def fit_line(points):
    """Least-squares gain and offset from (mV, value) pairs."""
    n = len(points)
    mean_x = sum(x for x, _ in points) / n
    mean_y = sum(y for _, y in points) / n
    sxx = sum((x - mean_x) ** 2 for x, _ in points)
    if n < 2 or sxx == 0:
        raise ValueError("record at least 2 points with different voltages")
    gain = sum((x - mean_x) * (y - mean_y) for x, y in points) / sxx
    return gain, mean_y - gain * mean_x


def make_table(points):
    """Sorted (mV, value) pairs, checked against the firmware's rules."""
    table = sorted([float(x), float(y)] for x, y in points)
    if not 2 <= len(table) <= POINTS:
        raise ValueError(f"a table needs 2 to {POINTS} points")
    # The board stores 32-bit floats, so points that are almost equal would merge.
    if any(b[0] - a[0] < 0.1 for a, b in zip(table, table[1:])):
        raise ValueError("two points have the same voltage")
    return table


def apply_points(channel: Channel, points, kind: int) -> None:
    if kind == LINEAR:
        channel.gain, channel.offset = fit_line(points)
        channel.table = []
    elif kind == TABLE:
        channel.table = make_table(points)
        channel.gain = channel.offset = 0.0
    else:
        raise ValueError("choose linear or table")
    channel.type = kind


def errors(channel: Channel, points):
    """Calibrated value minus the true value, at each recorded point."""
    return [channel.convert(x) - y for x, y in points]


def zero(channel: Channel, mv: float, target: float = 0.0) -> None:
    """Shift a calibration so that mv reads target."""
    shift = target - channel.convert(mv)
    if channel.type == LINEAR:
        channel.offset += shift
    elif channel.type == TABLE:
        channel.table = [[x, y + shift] for x, y in channel.table]
    else:
        raise ValueError("calibrate the channel before zeroing it")


def ntc_table(r25_ohm: float, beta: float, t_min: float, t_max: float):
    """Table for an NTC to ground with the board's pull-up, from its Beta value.

    R(T) = R25 * exp(Beta * (1/T - 1/298.15 K)); the voltage is that of R in
    parallel with the input divider, against the pull-up to 5 V.
    """
    if not t_min < t_max:
        raise ValueError("the temperature range is empty")
    points = []
    for i in range(POINTS):
        t = t_min + (t_max - t_min) * i / (POINTS - 1)
        r = r25_ohm * math.exp(beta * (1 / (t + 273.15) - 1 / 298.15))
        r = r * INPUT_OHM / (r + INPUT_OHM)
        points.append((5000 * r / (r + PULL_UP_OHM), t))
    return make_table(points)
