"""Calibrate the touch controller against targets rendered on the display."""

import json
import select
import statistics
import struct
import subprocess
import sys
import time
from pathlib import Path

from .canvas import Canvas
from .config import CALIBRATION_FILE, HEIGHT, INPUT_DEV, WIDTH

EVENT_FMT = "llHHi"
EVENT_SIZE = struct.calcsize(EVENT_FMT)
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
ABS_X, ABS_Y, ABS_PRESSURE = 0, 1, 24
BTN_TOUCH = 330


def show_target(canvas: Canvas, x: int, y: int) -> None:
    canvas.frame[:] = (25, 34, 51)
    canvas._disc(x, y, 22, (61, 78, 105), clip_page=False)
    canvas._disc(x, y, 14, (244, 247, 252), clip_page=False)
    canvas._disc(x, y, 7, (235, 82, 91), clip_page=False)
    canvas._segment(x - 27, y, x + 27, y, (244, 247, 252), 1)
    canvas._segment(x, y - 27, x, y + 27, (244, 247, 252), 1)
    canvas.flush()


def capture_target(device, canvas: Canvas, x: int, y: int,
                   label: str) -> tuple[int, int]:
    show_target(canvas, x, y)
    print(f"\nКоснитесь красной точки: {label}. Удерживайте стилус неподвижно.", flush=True)
    samples = []
    raw_x = raw_y = pressure = 0
    touch_key = False
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        readable, _, _ = select.select([device], [], [], max(0, deadline - time.monotonic()))
        if not readable:
            break
        data = device.read(EVENT_SIZE)
        if len(data) != EVENT_SIZE:
            continue
        _, _, event_type, code, value = struct.unpack(EVENT_FMT, data)
        if event_type == EV_KEY and code == BTN_TOUCH:
            touch_key = bool(value)
        elif event_type == EV_ABS:
            if code == ABS_X:
                raw_x = value
            elif code == ABS_Y:
                raw_y = value
            elif code == ABS_PRESSURE:
                pressure = value
        elif event_type == EV_SYN and code == 0:  # SYN_REPORT
            touching = pressure > 0 or touch_key
            if touching:
                if len(samples) < 24:
                    samples.append((raw_x, raw_y))
            elif samples:
                # Require release before showing the next target, so one
                # long press cannot be mistaken for several corner taps.
                break

    if not samples:
        raise RuntimeError("Нет данных касания. Проверьте /dev/input/event0 и стилус.")
    return (
        round(statistics.median(point[0] for point in samples)),
        round(statistics.median(point[1] for point in samples)),
    )


def run() -> None:
    print("Калибровка ADS7846 по мишеням на экране")
    print("Коснитесь каждой красной точки, удержите стилус и отпустите; таймаут — 15 секунд.")
    canvas = None
    service = "/etc/init.d/S99fb-painter"
    service_was_running = Path("/var/run/fb-painter.pid").exists()
    calibrated = False
    try:
        if service_was_running:
            subprocess.run([service, "stop"], check=False)
        canvas = Canvas()
        with open(INPUT_DEV, "rb", buffering=0) as device:
            points = {
                "top_left": capture_target(device, canvas, 24, 24, "1 из 4"),
                "top_right": capture_target(device, canvas, WIDTH - 25, 24, "2 из 4"),
                "bottom_left": capture_target(device, canvas, 24, HEIGHT - 25, "3 из 4"),
                "bottom_right": capture_target(
                    device, canvas, WIDTH - 25, HEIGHT - 25, "4 из 4"
                ),
            }

        x_values = [point[0] for point in points.values()]
        y_values = [point[1] for point in points.values()]
        hx = (points["top_right"][0] + points["bottom_right"][0] -
              points["top_left"][0] - points["bottom_left"][0]) / 2
        hy = (points["top_right"][1] + points["bottom_right"][1] -
              points["top_left"][1] - points["bottom_left"][1]) / 2
        vx = (points["bottom_left"][0] + points["bottom_right"][0] -
              points["top_left"][0] - points["top_right"][0]) / 2
        vy = (points["bottom_left"][1] + points["bottom_right"][1] -
              points["top_left"][1] - points["top_right"][1]) / 2
        if min(x_values) == max(x_values) or min(y_values) == max(y_values) or abs(hx * vy - hy * vx) < 1:
            raise RuntimeError("Сенсор вернул некорректные углы; повторите калибровку.")

        result = {
            "corners": {name: list(point) for name, point in points.items()},
            "x_min": min(x_values), "x_max": max(x_values),
            "y_min": min(y_values), "y_max": max(y_values),
        }
        CALIBRATION_FILE.parent.mkdir(parents=True, exist_ok=True)
        CALIBRATION_FILE.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        calibrated = True
        print(f"\nКалибровка сохранена: {CALIBRATION_FILE}")
        print("Калибровка готова.")
    except (OSError, RuntimeError) as exc:
        print(f"Ошибка калибровки: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
    finally:
        if canvas is not None:
            canvas.close()
        if calibrated or service_was_running:
            subprocess.run([service, "start"], check=False)


if __name__ == "__main__":
    run()
