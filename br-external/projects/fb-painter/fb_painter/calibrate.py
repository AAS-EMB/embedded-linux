"""Nine-point nonlinear calibration for the ADS7846 touchscreen."""

import json
import select
import statistics
import struct
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

from .canvas import Canvas
from .config import CALIBRATION_FILE, HEIGHT, INPUT_DEV, WIDTH

EVENT_FMT = "llHHi"
EVENT_SIZE = struct.calcsize(EVENT_FMT)
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
ABS_X, ABS_Y, ABS_PRESSURE = 0, 1, 24
BTN_TOUCH = 330
SYN_REPORT = 0
SAMPLES_PER_TARGET = 40
TARGET_INSET = 16


def show_target(canvas: Canvas, x: int, y: int,
                completed: list[tuple[int, int]]) -> None:
    canvas.frame[:] = (25, 34, 51)
    for done_x, done_y in completed:
        canvas._disc(done_x, done_y, 7, (70, 190, 145), clip_page=False)
        canvas._disc(done_x, done_y, 3, (236, 248, 243), clip_page=False)
    canvas._disc(x, y, 18, (61, 78, 105), clip_page=False)
    canvas._disc(x, y, 12, (244, 247, 252), clip_page=False)
    canvas._disc(x, y, 5, (235, 82, 91), clip_page=False)
    canvas._segment(x - 23, y, x + 23, y, (244, 247, 252), 1)
    canvas._segment(x, y - 23, x, y + 23, (244, 247, 252), 1)
    canvas.flush()


def capture_target(device, canvas: Canvas, x: int, y: int, index: int,
                   total: int, completed: list[tuple[int, int]]) -> tuple[int, int, int]:
    show_target(canvas, x, y, completed)
    print(
        f"\nTarget {index}/{total} at ({x}, {y}): tap the red center, "
        "hold the stylus steady, then release.",
        flush=True,
    )
    samples = []
    raw_x = raw_y = pressure = 0
    touch_key = False
    touch_key_available = False
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        timeout = max(0.0, deadline - time.monotonic())
        readable, _, _ = select.select([device], [], [], timeout)
        if not readable:
            break
        data = device.read(EVENT_SIZE)
        if len(data) != EVENT_SIZE:
            continue
        _, _, event_type, code, value = struct.unpack(EVENT_FMT, data)
        if event_type == EV_KEY and code == BTN_TOUCH:
            touch_key_available = True
            touch_key = bool(value)
        elif event_type == EV_ABS:
            if code == ABS_X:
                raw_x = value
            elif code == ABS_Y:
                raw_y = value
            elif code == ABS_PRESSURE:
                pressure = value
        elif event_type == EV_SYN and code == SYN_REPORT:
            touching = touch_key if touch_key_available else pressure > 0
            if touching:
                if len(samples) < SAMPLES_PER_TARGET:
                    samples.append((raw_x, raw_y))
            elif samples:
                # Wait for release so a long press cannot capture multiple targets.
                break

    if len(samples) < 8:
        raise RuntimeError(
            "Not enough touch samples. Check the stylus and /dev/input/event0, then retry."
        )

    median_x = round(statistics.median(point[0] for point in samples))
    median_y = round(statistics.median(point[1] for point in samples))
    mad_x = round(statistics.median(abs(point[0] - median_x) for point in samples))
    mad_y = round(statistics.median(abs(point[1] - median_y) for point in samples))
    spread = max(mad_x, mad_y)
    print(f"Captured {len(samples)} samples (median deviation {mad_x}, {mad_y}).", flush=True)
    return median_x, median_y, spread


def _features(raw_points: np.ndarray, center: np.ndarray,
              scale: np.ndarray) -> np.ndarray:
    normalized = (raw_points - center) / scale
    u, v = normalized[:, 0], normalized[:, 1]
    return np.column_stack((np.ones(len(u)), u, v, u * v, u * u, v * v))


def fit_calibration(raw_points: list[tuple[int, int, int]],
                    targets: list[tuple[int, int]]) -> dict:
    raw = np.asarray([(point[0], point[1]) for point in raw_points], dtype=np.float64)
    screen = np.asarray(targets, dtype=np.float64)
    center = (raw.min(axis=0) + raw.max(axis=0)) / 2
    scale = (raw.max(axis=0) - raw.min(axis=0)) / 2
    if np.any(scale < 1):
        raise RuntimeError("Touch coordinates did not span the display. Retry calibration.")

    design = _features(raw, center, scale)
    if np.linalg.matrix_rank(design) < 6:
        raise RuntimeError("Calibration points are degenerate. Retry and tap all nine targets.")

    spreads = np.asarray([max(point[2], 1) for point in raw_points], dtype=np.float64)
    typical_spread = max(float(np.median(spreads)), 1.0)
    weights = np.sqrt(typical_spread / np.maximum(spreads, typical_spread))
    weighted_design = design * weights[:, None]
    coeff_x, _, _, _ = np.linalg.lstsq(
        weighted_design, screen[:, 0] * weights, rcond=None
    )
    coeff_y, _, _, _ = np.linalg.lstsq(
        weighted_design, screen[:, 1] * weights, rcond=None
    )
    predicted = np.column_stack((design @ coeff_x, design @ coeff_y))
    residuals = np.linalg.norm(predicted - screen, axis=1)
    rms_error = float(np.sqrt(np.mean(residuals ** 2)))
    max_error = float(np.max(residuals))

    # Leave-one-target-out validation estimates accuracy between captured points.
    validation_errors = []
    for held_out in range(len(raw)):
        keep = np.arange(len(raw)) != held_out
        if np.linalg.matrix_rank(design[keep]) < 6:
            raise RuntimeError("Calibration points are degenerate. Retry calibration.")
        x_fit, _, _, _ = np.linalg.lstsq(
            design[keep] * weights[keep, None],
            screen[keep, 0] * weights[keep], rcond=None,
        )
        y_fit, _, _, _ = np.linalg.lstsq(
            design[keep] * weights[keep, None],
            screen[keep, 1] * weights[keep], rcond=None,
        )
        estimate = np.asarray((design[held_out] @ x_fit, design[held_out] @ y_fit))
        validation_errors.append(float(np.linalg.norm(estimate - screen[held_out])))
    validation_rms = float(np.sqrt(np.mean(np.square(validation_errors))))
    validation_max = float(np.max(validation_errors))
    if rms_error > 18 or max_error > 36 or validation_rms > 24 or validation_max > 48:
        raise RuntimeError(
            f"Calibration fit is inaccurate (cross-check RMS {validation_rms:.1f}px, "
            f"max {validation_max:.1f}px). Keep the stylus centered and retry."
        )

    jacobian_signs = []
    for u in (-1.0, 0.0, 1.0):
        for v in (-1.0, 0.0, 1.0):
            dx_du = coeff_x[1] + coeff_x[3] * v + 2 * coeff_x[4] * u
            dx_dv = coeff_x[2] + coeff_x[3] * u + 2 * coeff_x[5] * v
            dy_du = coeff_y[1] + coeff_y[3] * v + 2 * coeff_y[4] * u
            dy_dv = coeff_y[2] + coeff_y[3] * u + 2 * coeff_y[5] * v
            determinant = dx_du * dy_dv - dx_dv * dy_du
            if abs(determinant) < 1:
                raise RuntimeError("Calibration mapping folds near an edge. Retry calibration.")
            jacobian_signs.append(np.sign(determinant))
    if min(jacobian_signs) != max(jacobian_signs):
        raise RuntimeError("Calibration mapping is inconsistent. Retry calibration.")

    return {
        "model": "quadratic-v1",
        "raw_center": center.tolist(),
        "raw_scale": scale.tolist(),
        "coefficients_x": coeff_x.tolist(),
        "coefficients_y": coeff_y.tolist(),
        "fit_rms_px": rms_error,
        "fit_max_px": max_error,
        "validation_rms_px": validation_rms,
        "validation_max_px": validation_max,
        "targets": [
            {"screen": list(target), "raw": list(point[:2]), "mad": point[2]}
            for point, target in zip(raw_points, targets)
        ],
    }


def run() -> None:
    print("ADS7846 nine-point touchscreen calibration")
    print("Tap the center of each target. Hold still, then release the stylus.")
    canvas = None
    service = "/etc/init.d/S99fb-painter"
    service_was_running = Path("/var/run/fb-painter.pid").exists()
    calibrated = False
    try:
        subprocess.run([service, "stop"], check=False)
        canvas = Canvas()
        coordinates = (TARGET_INSET, WIDTH // 2, WIDTH - TARGET_INSET - 1)
        rows = (TARGET_INSET, HEIGHT // 2, HEIGHT - TARGET_INSET - 1)
        targets = [(x, y) for y in rows for x in coordinates]
        raw_points = []
        completed = []
        with open(INPUT_DEV, "rb", buffering=0) as device:
            for index, (x, y) in enumerate(targets, start=1):
                point = capture_target(
                    device, canvas, x, y, index, len(targets), completed
                )
                raw_points.append(point)
                completed.append((x, y))

        result = fit_calibration(raw_points, targets)
        CALIBRATION_FILE.parent.mkdir(parents=True, exist_ok=True)
        temporary_file = CALIBRATION_FILE.with_suffix(".tmp")
        temporary_file.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        temporary_file.replace(CALIBRATION_FILE)
        calibrated = True
        print(f"\nCalibration saved to {CALIBRATION_FILE}")
        print(
            f"Cross-check error: RMS {result['validation_rms_px']:.1f}px, "
            f"maximum {result['validation_max_px']:.1f}px."
        )
        print("Calibration complete.")
    except (OSError, RuntimeError, ValueError, np.linalg.LinAlgError) as exc:
        print(f"Calibration failed: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
    finally:
        if canvas is not None:
            canvas.close()
        if calibrated or service_was_running:
            subprocess.run([service, "start"], check=False)


if __name__ == "__main__":
    run()
