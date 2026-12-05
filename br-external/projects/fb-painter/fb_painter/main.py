"""Touch-first framebuffer painting application."""

import os
import sys
import time

from .canvas import Canvas
from .config import FB_DEV, INPUT_DEV, load_touch_calibration
from .touch import TouchReader


def run() -> None:
    try:
        load_touch_calibration()
    except RuntimeError as exc:
        print(f"Cannot start fb-painter: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc

    for device in (FB_DEV, INPUT_DEV):
        if not os.path.exists(device):
            print(f"Error: {device} not found.", file=sys.stderr)
            raise SystemExit(1)

    canvas = Canvas()
    try:
        touch = TouchReader()
    except (OSError, RuntimeError) as exc:
        canvas.close()
        print(f"Cannot start fb-painter: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc

    gesture = None
    previous = None
    previous_touching = False
    print("fb-painter ready. Touch the canvas to draw.")

    try:
        while True:
            x, y, _, touching = touch.get()

            if touching and not previous_touching:
                action, value = canvas.get_action_at(x, y)
                if action == "draw":
                    canvas.save_state()
                    gesture = "draw"
                    canvas.draw_line(x, y, x, y, canvas.color, canvas.brush_size)
                    previous = (x, y)
                elif action == "color":
                    canvas.set_color(value)
                    gesture = "ui"
                elif action == "size":
                    canvas.set_brush_size(value)
                    gesture = "ui"
                elif action == "undo":
                    canvas.undo()
                    gesture = "ui"
                elif action == "redo":
                    canvas.redo()
                    gesture = "ui"
                elif action == "clear":
                    canvas.save_state()
                    canvas.clear()
                    gesture = "ui"
                else:
                    gesture = "ignore"

            elif touching and gesture == "draw":
                if previous != (x, y):
                    px, py = previous
                    canvas.draw_line(px, py, x, y, canvas.color, canvas.brush_size)
                    previous = (x, y)

            elif not touching:
                gesture = None
                previous = None

            previous_touching = touching
            time.sleep(0.01)

    except KeyboardInterrupt:
        print("\nExiting.")
    finally:
        canvas.close()


if __name__ == "__main__":
    run()
