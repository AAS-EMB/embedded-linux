import math
import struct
import threading
from .config import (
    INPUT_DEV,
    WIDTH, HEIGHT,
    load_touch_calibration,
)

EVENT_FMT  = "llHHi"
EVENT_SIZE = struct.calcsize(EVENT_FMT)

EV_SYN       = 0
EV_KEY       = 1
EV_ABS       = 3
BTN_TOUCH    = 330
ABS_X        = 0
ABS_Y        = 1
ABS_PRESSURE = 24


def _map(val: int, in_min: int, in_max: int, out_min: int, out_max: int) -> int:
    val = max(in_min, min(in_max, val))
    return int((val - in_min) * (out_max - out_min) / (in_max - in_min) + out_min)


def _map_from_corners(raw_x: int, raw_y: int, corners: dict) -> tuple[int, int]:
    """Map raw touch coordinates through the calibrated panel parallelogram."""
    tl = corners["top_left"]
    tr = corners["top_right"]
    bl = corners["bottom_left"]
    br = corners["bottom_right"]

    center_x = (tl[0] + tr[0] + bl[0] + br[0]) / 4
    center_y = (tl[1] + tr[1] + bl[1] + br[1]) / 4
    horiz_x = (tr[0] + br[0] - tl[0] - bl[0]) / 2
    horiz_y = (tr[1] + br[1] - tl[1] - bl[1]) / 2
    vert_x = (bl[0] + br[0] - tl[0] - tr[0]) / 2
    vert_y = (bl[1] + br[1] - tl[1] - tr[1]) / 2
    origin_x = center_x - (horiz_x + vert_x) / 2
    origin_y = center_y - (horiz_y + vert_y) / 2
    det = horiz_x * vert_y - horiz_y * vert_x
    if abs(det) < 1:
        raise RuntimeError("Invalid touchscreen calibration; run fb-painter-calibrate again")

    dx, dy = raw_x - origin_x, raw_y - origin_y
    u = (dx * vert_y - dy * vert_x) / det
    v = (horiz_x * dy - horiz_y * dx) / det
    x = round(max(0.0, min(1.0, u)) * (WIDTH - 1))
    y = round(max(0.0, min(1.0, v)) * (HEIGHT - 1))
    return x, y


def _map_quadratic(raw_x: int, raw_y: int, calibration: dict) -> tuple[int, int]:
    cx, cy = calibration["raw_center"]
    sx, sy = calibration["raw_scale"]
    u = (raw_x - cx) / sx
    v = (raw_y - cy) / sy
    features = (1.0, u, v, u * v, u * u, v * v)
    px = sum(a * b for a, b in zip(calibration["coefficients_x"], features))
    py = sum(a * b for a, b in zip(calibration["coefficients_y"], features))
    return (
        round(max(0.0, min(WIDTH - 1.0, px))),
        round(max(0.0, min(HEIGHT - 1.0, py))),
    )


class TouchReader:
    def __init__(self, device: str = INPUT_DEV):
        self._calibration = load_touch_calibration()
        self._device  = device
        self.x        = 0
        self.y        = 0
        self.pressure = 0
        self.touching = False
        self._lock    = threading.Lock()
        self._thread  = threading.Thread(target=self._read, daemon=True)
        self._thread.start()

    def _read(self) -> None:
        raw_x = raw_y = pressure = 0
        touch_key = False
        touch_key_available = False
        was_touching = False
        contact_ready = False
        filtered_x = filtered_y = 0.0
        contact_samples: list[tuple[int, int]] = []
        with open(self._device, "rb") as f:
            while True:
                data = f.read(EVENT_SIZE)
                if len(data) < EVENT_SIZE:
                    break
                try:
                    _, _, etype, code, value = struct.unpack(EVENT_FMT, data)
                except struct.error:
                    continue

                if etype == EV_KEY and code == BTN_TOUCH:
                    touch_key_available = True
                    touch_key = bool(value)
                elif etype == EV_ABS:
                    if   code == ABS_X:        raw_x    = value
                    elif code == ABS_Y:        raw_y    = value
                    elif code == ABS_PRESSURE: pressure = value

                elif etype == EV_SYN and code == 0:  # SYN_REPORT
                    if self._calibration.get("model") == "quadratic-v1":
                        sx, sy = _map_quadratic(raw_x, raw_y, self._calibration)
                    elif "corners" in self._calibration:
                        sx, sy = _map_from_corners(raw_x, raw_y, self._calibration["corners"])
                    else:
                        c = self._calibration
                        sx = _map(raw_x, c["x_min"], c["x_max"], 0, WIDTH - 1)
                        sy = _map(raw_y, c["y_min"], c["y_max"], HEIGHT - 1, 0)
                    # BTN_TOUCH defines contact when the driver provides it.
                    # Pressure can remain nonzero briefly after pen-up.
                    touching = touch_key if touch_key_available else pressure > 0
                    if touching:
                        if not was_touching:
                            contact_samples = []
                            contact_ready = False
                        contact_samples.append((sx, sy))
                        if len(contact_samples) > 3:
                            contact_samples.pop(0)
                        if len(contact_samples) < 3:
                            was_touching = True
                            continue

                        median_x = sorted(p[0] for p in contact_samples)[1]
                        median_y = sorted(p[1] for p in contact_samples)[1]
                        if not contact_ready:
                            filtered_x, filtered_y = float(median_x), float(median_y)
                            contact_ready = True
                        else:
                            distance = math.hypot(median_x - filtered_x, median_y - filtered_y)
                            # A rolling median rejects single-sample glitches; this
                            # adaptive filter damps tremor and tracks fast strokes.
                            alpha = min(0.92, 0.18 + distance / 24.0)
                            filtered_x += alpha * (median_x - filtered_x)
                            filtered_y += alpha * (median_y - filtered_y)
                        sx, sy = round(filtered_x), round(filtered_y)
                    else:
                        contact_samples = []
                        contact_ready = False
                    was_touching = touching

                    with self._lock:
                        self.x        = sx
                        self.y        = sy
                        self.pressure = pressure
                        self.touching = touching

    def get(self) -> tuple[int, int, int, bool]:
        with self._lock:
            return self.x, self.y, self.pressure, self.touching
