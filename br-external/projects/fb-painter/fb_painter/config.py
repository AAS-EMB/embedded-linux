import json
import math
from pathlib import Path

FB_DEV    = "/dev/fb0"
INPUT_DEV = "/dev/input/event0"
CALIBRATION_FILE = Path("/etc/fb-painter/touch.json")

WIDTH  = 480
HEIGHT = 320
BPP    = 3

def load_touch_calibration() -> dict:
    """Load current calibration and retain compatibility with older files."""
    try:
        values = json.loads(CALIBRATION_FILE.read_text(encoding="utf-8"))
        if values.get("model") == "quadratic-v1":
            center = tuple(float(v) for v in values["raw_center"])
            scale = tuple(float(v) for v in values["raw_scale"])
            coeff_x = tuple(float(v) for v in values["coefficients_x"])
            coeff_y = tuple(float(v) for v in values["coefficients_y"])
            if (len(center) != 2 or len(scale) != 2 or
                    len(coeff_x) != 6 or len(coeff_y) != 6 or
                    min(scale) <= 0 or
                    not all(math.isfinite(v) for v in center + scale + coeff_x + coeff_y)):
                raise ValueError("invalid quadratic calibration values")
            return {
                "model": "quadratic-v1",
                "raw_center": center,
                "raw_scale": scale,
                "coefficients_x": coeff_x,
                "coefficients_y": coeff_y,
            }
        if "corners" in values:
            corners = {
                name: tuple(int(v) for v in values["corners"][name])
                for name in ("top_left", "top_right", "bottom_left", "bottom_right")
            }
            if any(len(point) != 2 for point in corners.values()):
                raise ValueError("each calibration corner must contain x and y")
            tl, tr = corners["top_left"], corners["top_right"]
            bl, br = corners["bottom_left"], corners["bottom_right"]
            hx = (tr[0] + br[0] - tl[0] - bl[0]) / 2
            hy = (tr[1] + br[1] - tl[1] - bl[1]) / 2
            vx = (bl[0] + br[0] - tl[0] - tr[0]) / 2
            vy = (bl[1] + br[1] - tl[1] - tr[1]) / 2
            if abs(hx * vy - hy * vx) < 1:
                raise ValueError("calibration corners are degenerate")
            return {"corners": corners}
        bounds = {
            key: int(values[key])
            for key in ("x_min", "x_max", "y_min", "y_max")
        }
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise RuntimeError("Touchscreen is not calibrated; run fb-painter-calibrate") from exc
    if bounds["x_min"] >= bounds["x_max"] or bounds["y_min"] >= bounds["y_max"]:
        raise RuntimeError("Invalid touchscreen calibration; run fb-painter-calibrate again")
    return bounds

BG          = (238, 242, 247)
TOOLBAR_H   = 56
PAGE_MARGIN = 7
MAX_HISTORY = 20
UI_DEBOUNCE = 0.25
BRUSH_SIZES = (3, 6, 10)

COLORS = [
    ( 24,  31,  46),  # graphite
    ( 44, 104, 220),  # blue
    (  0, 157, 145),  # teal
    ( 66, 160,  90),  # green
    (245, 170,  35),  # amber
    (232,  77,  82),  # coral
    (153,  91, 196),  # violet
    (255, 255, 255),  # white
]
