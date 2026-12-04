"""A compact, touch-first painting surface rendered directly to /dev/fb0."""

import fcntl
import struct

import numpy as np

from .config import (
    FB_DEV, WIDTH, HEIGHT, BPP, BG, COLORS, TOOLBAR_H, PAGE_MARGIN,
    BRUSH_SIZES, MAX_HISTORY,
)

TOOLBAR = (23, 31, 47)
TOOL_BUTTON = (37, 47, 66)
MUTED = (150, 164, 184)
PAGE = (255, 255, 255)
ACCENT = (87, 164, 255)


class Canvas:
    def __init__(self, fb_device: str = FB_DEV):
        self._fb = open(fb_device, "r+b", buffering=0)
        # FBIOGET_FSCREENINFO: account for row padding on the 480-pixel mode.
        fix_info = bytearray(160)
        try:
            fcntl.ioctl(self._fb.fileno(), 0x4602, fix_info, True)
            self.line_length = struct.unpack_from("I", fix_info, 44)[0]
        except (OSError, struct.error):
            self.line_length = WIDTH * BPP
        if self.line_length < WIDTH * BPP:
            self.line_length = WIDTH * BPP
        self.frame = np.zeros((HEIGHT, WIDTH, BPP), dtype=np.uint8)
        self.history: list[np.ndarray] = []
        self.redo_history: list[np.ndarray] = []
        self.color = COLORS[0]
        self.brush_size = BRUSH_SIZES[1]
        self._paint_page()
        self._draw_ui()
        self.flush()

    @property
    def page(self) -> tuple[slice, slice]:
        return (
            slice(TOOLBAR_H + PAGE_MARGIN, HEIGHT - PAGE_MARGIN),
            slice(PAGE_MARGIN, WIDTH - PAGE_MARGIN),
        )

    def _paint_page(self) -> None:
        self.frame[:] = BG
        y0, y1 = TOOLBAR_H + PAGE_MARGIN, HEIGHT - PAGE_MARGIN
        x0, x1 = PAGE_MARGIN, WIDTH - PAGE_MARGIN
        self.frame[y0 - 1:y1 + 1, x0 - 1:x1 + 1] = (216, 223, 233)
        self.frame[y0:y1, x0:x1] = PAGE

    def _rounded(self, x0: int, y0: int, x1: int, y1: int,
                 radius: int, color: tuple[int, int, int]) -> None:
        x0, y0 = max(0, x0), max(0, y0)
        x1, y1 = min(WIDTH, x1), min(HEIGHT, y1)
        if x0 >= x1 or y0 >= y1:
            return
        radius = max(0, min(radius, (x1 - x0) // 2, (y1 - y0) // 2))
        if radius == 0:
            self.frame[y0:y1, x0:x1] = color
            return
        self.frame[y0 + radius:y1 - radius, x0:x1] = color
        for offset in range(radius):
            inset = radius - int((radius * radius - (radius - offset) ** 2) ** 0.5)
            self.frame[y0 + offset, x0 + inset:x1 - inset] = color
            self.frame[y1 - offset - 1, x0 + inset:x1 - inset] = color

    def _disc(self, cx: int, cy: int, radius: int,
              color: tuple[int, int, int], clip_page: bool = True) -> None:
        x0, x1 = max(0, cx - radius), min(WIDTH, cx + radius + 1)
        y0, y1 = max(0, cy - radius), min(HEIGHT, cy + radius + 1)
        if clip_page:
            x0, x1 = max(x0, PAGE_MARGIN), min(x1, WIDTH - PAGE_MARGIN)
            y0, y1 = max(y0, TOOLBAR_H + PAGE_MARGIN), min(y1, HEIGHT - PAGE_MARGIN)
        if x0 >= x1 or y0 >= y1:
            return
        yy, xx = np.ogrid[y0:y1, x0:x1]
        mask = (xx - cx) ** 2 + (yy - cy) ** 2 <= radius * radius
        self.frame[y0:y1, x0:x1][mask] = color

    def _segment(self, x0: int, y0: int, x1: int, y1: int,
                 color: tuple[int, int, int], radius: int,
                 clip_page: bool = False) -> None:
        steps = max(abs(x1 - x0), abs(y1 - y0), 1)
        for i in range(steps + 1):
            x = x0 + (x1 - x0) * i // steps
            y = y0 + (y1 - y0) * i // steps
            self._disc(x, y, radius, color, clip_page=clip_page)

    def _draw_button(self, x: int, icon: str) -> None:
        self._rounded(x, 9, x + 38, 47, 9, TOOL_BUTTON)
        ink = (229, 236, 246)
        if icon == "undo":
            self._segment(x + 25, 20, x + 16, 20, ink, 2)
            self._segment(x + 16, 20, x + 16, 28, ink, 2)
            self._segment(x + 16, 20, x + 23, 14, ink, 2)
            self._segment(x + 16, 20, x + 23, 26, ink, 2)
            self._segment(x + 16, 21, x + 27, 30, ink, 2)
        elif icon == "redo":
            self._segment(x + 13, 20, x + 22, 20, ink, 2)
            self._segment(x + 22, 20, x + 22, 28, ink, 2)
            self._segment(x + 22, 20, x + 15, 14, ink, 2)
            self._segment(x + 22, 20, x + 15, 26, ink, 2)
            self._segment(x + 22, 21, x + 11, 30, ink, 2)
        elif icon == "clear":
            self._segment(x + 12, 19, x + 26, 19, (255, 143, 148), 2)
            self._segment(x + 15, 22, x + 16, 34, (255, 143, 148), 2)
            self._segment(x + 23, 22, x + 22, 34, (255, 143, 148), 2)
            self._segment(x + 13, 35, x + 25, 35, (255, 143, 148), 2)
            self._segment(x + 17, 15, x + 21, 15, (255, 143, 148), 2)

    def _draw_ui(self) -> None:
        self.frame[:TOOLBAR_H, :] = TOOLBAR
        for x, icon in ((8, "undo"), (52, "redo"), (96, "clear")):
            self._draw_button(x, icon)

        self.frame[10:46, 143:145] = (57, 69, 89)
        palette_x = 153
        for i, color in enumerate(COLORS):
            x = palette_x + i * 29
            if color == self.color:
                self._rounded(x - 3, 7, x + 27, 49, 8, ACCENT)
                self._rounded(x - 1, 9, x + 25, 47, 7, TOOLBAR)
            self._rounded(x, 13, x + 22, 43, 6, color)
            if color == (255, 255, 255):
                self._rounded(x, 13, x + 22, 43, 6, (215, 223, 234))
                self._rounded(x + 2, 15, x + 20, 41, 5, color)

        self.frame[10:46, 393:395] = (57, 69, 89)
        for i, (cx, radius) in enumerate(zip((414, 441, 468), (3, 5, 7))):
            if self.brush_size == BRUSH_SIZES[i]:
                self._rounded(cx - 11, 12, cx + 11, 44, 8, (53, 68, 91))
                self._rounded(cx - 11, 12, cx + 11, 44, 8, ACCENT)
                self._rounded(cx - 9, 14, cx + 9, 42, 7, (53, 68, 91))
            self._disc(cx, 28, radius, (231, 238, 248), clip_page=False)

    def _snapshot(self) -> np.ndarray:
        ys, xs = self.page
        return self.frame[ys, xs].copy()

    def save_state(self) -> None:
        self.history.append(self._snapshot())
        if len(self.history) > MAX_HISTORY:
            self.history.pop(0)
        self.redo_history.clear()

    def _restore(self, snapshot: np.ndarray) -> None:
        ys, xs = self.page
        self.frame[ys, xs] = snapshot
        self.flush()

    def undo(self) -> None:
        if self.history:
            self.redo_history.append(self._snapshot())
            self._restore(self.history.pop())

    def redo(self) -> None:
        if self.redo_history:
            self.history.append(self._snapshot())
            self._restore(self.redo_history.pop())

    def draw_line(self, x0: int, y0: int, x1: int, y1: int,
                  color: tuple[int, int, int], radius: int) -> None:
        self._segment(x0, y0, x1, y1, color, radius, clip_page=True)
        left, right = min(x0, x1), max(x0, x1)
        top, bottom = min(y0, y1), max(y0, y1)
        left = max(PAGE_MARGIN, left - radius)
        right = min(WIDTH - PAGE_MARGIN, right + radius + 1)
        top = max(TOOLBAR_H + PAGE_MARGIN, top - radius)
        bottom = min(HEIGHT - PAGE_MARGIN, bottom + radius + 1)
        self.flush_region(left, top, right, bottom)

    def clear(self) -> None:
        ys, xs = self.page
        self.frame[ys, xs] = PAGE
        self.flush()

    def set_color(self, color: tuple[int, int, int]) -> None:
        self.color = color
        self._draw_ui()
        self.flush()

    def set_brush_size(self, size: int) -> None:
        self.brush_size = size
        self._draw_ui()
        self.flush()

    def get_action_at(self, x: int, y: int):
        if y >= TOOLBAR_H:
            if (PAGE_MARGIN <= x < WIDTH - PAGE_MARGIN and
                    TOOLBAR_H + PAGE_MARGIN <= y < HEIGHT - PAGE_MARGIN):
                return "draw", None
            return "ignore", None
        if 8 <= x < 46:
            return "undo", None
        if 52 <= x < 90:
            return "redo", None
        if 96 <= x < 134:
            return "clear", None
        if 150 <= x < 385:
            index = (x - 153) // 29
            if 0 <= index < len(COLORS):
                return "color", COLORS[index]
        if x >= 400:
            centers = (414, 441, 468)
            index = min(range(3), key=lambda i: abs(centers[i] - x))
            return "size", BRUSH_SIZES[index]
        return "ignore", None

    def flush(self) -> None:
        self._fb.seek(0)
        if self.line_length == WIDTH * BPP:
            data = self.frame.tobytes()
        else:
            rows = np.zeros((HEIGHT, self.line_length), dtype=np.uint8)
            rows[:, :WIDTH * BPP] = self.frame.reshape(HEIGHT, WIDTH * BPP)
            data = rows.tobytes()
        self._fb.write(data)

    def flush_region(self, x0: int, y0: int, x1: int, y1: int) -> None:
        """Write only changed rows from a stroke to avoid full-screen SPI updates."""
        for y in range(y0, y1):
            self._fb.seek(y * self.line_length + x0 * BPP)
            self._fb.write(self.frame[y, x0:x1].tobytes())

    def close(self) -> None:
        self._fb.close()
