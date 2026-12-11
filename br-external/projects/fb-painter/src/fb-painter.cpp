#include "calibrate.hpp"
#include "framebuffer.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <coroutine>
#include <fcntl.h>
#include <format>
#include <generator>
#include <linux/input.h>
#include <print>
#include <ranges>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using Color = std::array<std::uint8_t, 3>;
constexpr int screen_width = fb_painter::screen_width;
constexpr int screen_height = fb_painter::screen_height;
constexpr int bytes_per_pixel = 3;
constexpr int toolbar_height = 56;
constexpr int page_margin = 7;
constexpr int page_x = page_margin;
constexpr int page_y = toolbar_height + page_margin;
constexpr int page_width = screen_width - 2 * page_margin;
constexpr int page_height = screen_height - page_y - page_margin;
constexpr int max_history = 20;

constexpr Color background{238, 242, 247};
constexpr Color page_color{255, 255, 255};
constexpr Color toolbar_color{23, 31, 47};
constexpr Color tool_button{37, 47, 66};
constexpr Color accent{87, 164, 255};
constexpr Color ink_color{229, 236, 246};
constexpr std::array palette{
    Color{24, 31, 46}, Color{44, 104, 220}, Color{0, 157, 145},
    Color{66, 160, 90}, Color{245, 170, 35}, Color{232, 77, 82},
    Color{153, 91, 196}, Color{255, 255, 255},
};
constexpr std::array brush_sizes{3, 6, 10};
constexpr std::array brush_centers{414, 441, 468};

class FileDescriptor {
public:
    explicit FileDescriptor(const char* path, int flags) : fd_(::open(path, flags)) {
        if (fd_ < 0)
            throw std::runtime_error(std::format("cannot open {}: {}", path, std::strerror(errno)));
    }
    ~FileDescriptor() { if (fd_ >= 0) ::close(fd_); }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    [[nodiscard]] int get() const { return fd_; }

private:
    int fd_;
};

class Canvas {
public:
    Canvas() : framebuffer_(screen_width, screen_height),
               pixels_(screen_width * screen_height * bytes_per_pixel) {
        paint_page();
        draw_ui();
        flush();
    }

    void save_state() {
        history_.push_back(snapshot());
        if (history_.size() > max_history)
            history_.erase(history_.begin());
        redo_history_.clear();
    }

    void undo() {
        if (history_.empty()) return;
        redo_history_.push_back(snapshot());
        restore(history_.back());
        history_.pop_back();
    }

    void redo() {
        if (redo_history_.empty()) return;
        history_.push_back(snapshot());
        restore(redo_history_.back());
        redo_history_.pop_back();
    }

    void clear() {
        fill_rect(page_x, page_y, page_x + page_width, page_y + page_height, page_color);
        flush();
    }

    void set_color(Color color) {
        color_ = color;
        draw_ui();
        flush();
    }

    void set_brush_size(int size) {
        brush_size_ = size;
        draw_ui();
        flush();
    }

    void draw_line(int x0, int y0, int x1, int y1) {
        segment(x0, y0, x1, y1, color_, brush_size_, true);
        const int left = std::max(page_x, std::min(x0, x1) - brush_size_);
        const int right = std::min(page_x + page_width, std::max(x0, x1) + brush_size_ + 1);
        const int top = std::max(page_y, std::min(y0, y1) - brush_size_);
        const int bottom = std::min(page_y + page_height, std::max(y0, y1) + brush_size_ + 1);
        flush_region(left, top, right, bottom);
    }

    enum class Action { draw, ignore, undo, redo, clear, color, size };
    struct Hit { Action action; Color color{}; int size{}; };

    [[nodiscard]] Hit hit_test(int x, int y) const {
        if (y >= toolbar_height) {
            if (x >= page_x && x < page_x + page_width &&
                y >= page_y && y < page_y + page_height)
                return {Action::draw};
            return {Action::ignore};
        }
        if (x >= 8 && x < 46) return {Action::undo};
        if (x >= 52 && x < 90) return {Action::redo};
        if (x >= 96 && x < 134) return {Action::clear};
        if (x >= 150 && x < 385) {
            const int index = (x - 153) / 29;
            if (index >= 0 && index < static_cast<int>(palette.size()))
                return {Action::color, palette[static_cast<std::size_t>(index)]};
        }
        if (x >= 400) {
            const auto nearest = std::ranges::min_element(brush_centers, {}, [x](int center) {
                return std::abs(center - x);
            });
            const auto index = static_cast<std::size_t>(std::distance(brush_centers.begin(), nearest));
            return {Action::size, {}, brush_sizes[index]};
        }
        return {Action::ignore};
    }

private:
    using Snapshot = std::vector<std::uint8_t>;

    void put_pixel(int x, int y, Color color) {
        if (x < 0 || x >= screen_width || y < 0 || y >= screen_height) return;
        const auto offset = static_cast<std::size_t>((y * screen_width + x) * bytes_per_pixel);
        std::ranges::copy(color, pixels_.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    void fill_rect(int x0, int y0, int x1, int y1, Color color) {
        const int left = std::clamp(x0, 0, screen_width);
        const int right = std::clamp(x1, 0, screen_width);
        const int top = std::clamp(y0, 0, screen_height);
        const int bottom = std::clamp(y1, 0, screen_height);
        for (const int y : std::views::iota(top, bottom))
            for (const int x : std::views::iota(left, right))
                put_pixel(x, y, color);
    }

    void rounded_rect(int x0, int y0, int x1, int y1, int radius, Color color) {
        x0 = std::clamp(x0, 0, screen_width);
        x1 = std::clamp(x1, 0, screen_width);
        y0 = std::clamp(y0, 0, screen_height);
        y1 = std::clamp(y1, 0, screen_height);
        radius = std::clamp(radius, 0, std::min((x1 - x0) / 2, (y1 - y0) / 2));
        if (radius == 0) {
            fill_rect(x0, y0, x1, y1, color);
            return;
        }
        for (const int y : std::views::iota(y0, y1)) {
            const int edge = std::min(y - y0, y1 - y - 1);
            const int inset = edge >= radius ? 0 : radius - static_cast<int>(
                std::sqrt(radius * radius - (radius - edge) * (radius - edge)));
            for (const int x : std::views::iota(x0 + inset, x1 - inset))
                put_pixel(x, y, color);
        }
    }

    void disc(int cx, int cy, int radius, Color color, bool clip_page = true) {
        const int min_x = clip_page ? page_x : 0;
        const int max_x = clip_page ? page_x + page_width : screen_width;
        const int min_y = clip_page ? page_y : 0;
        const int max_y = clip_page ? page_y + page_height : screen_height;
        const int left = std::max(cx - radius, min_x);
        const int right = std::min(cx + radius + 1, max_x);
        const int top = std::max(cy - radius, min_y);
        const int bottom = std::min(cy + radius + 1, max_y);
        for (const int y : std::views::iota(top, bottom))
            for (const int x : std::views::iota(left, right)) {
                const int dx = x - cx;
                const int dy = y - cy;
                if (dx * dx + dy * dy <= radius * radius) put_pixel(x, y, color);
            }
    }

    void segment(int x0, int y0, int x1, int y1, Color color, int radius,
                 bool clip_page = false) {
        const int steps = std::max({std::abs(x1 - x0), std::abs(y1 - y0), 1});
        for (const int step : std::views::iota(0, steps + 1))
            disc(x0 + (x1 - x0) * step / steps,
                 y0 + (y1 - y0) * step / steps, radius, color, clip_page);
    }

    void paint_page() {
        fill_rect(0, 0, screen_width, screen_height, background);
        fill_rect(page_x - 1, page_y - 1, page_x + page_width + 1,
                  page_y + page_height + 1, {216, 223, 233});
        fill_rect(page_x, page_y, page_x + page_width, page_y + page_height, page_color);
    }

    void draw_button(int x, std::string_view icon) {
        rounded_rect(x, 9, x + 38, 47, 9, tool_button);
        if (icon == "undo") {
            segment(x + 25, 20, x + 16, 20, ink_color, 2);
            segment(x + 16, 20, x + 16, 28, ink_color, 2);
            segment(x + 16, 20, x + 23, 14, ink_color, 2);
            segment(x + 16, 20, x + 23, 26, ink_color, 2);
            segment(x + 16, 21, x + 27, 30, ink_color, 2);
        } else if (icon == "redo") {
            segment(x + 13, 20, x + 22, 20, ink_color, 2);
            segment(x + 22, 20, x + 22, 28, ink_color, 2);
            segment(x + 22, 20, x + 15, 14, ink_color, 2);
            segment(x + 22, 20, x + 15, 26, ink_color, 2);
            segment(x + 22, 21, x + 11, 30, ink_color, 2);
        } else {
            const Color danger{255, 143, 148};
            segment(x + 12, 19, x + 26, 19, danger, 2);
            segment(x + 15, 22, x + 16, 34, danger, 2);
            segment(x + 23, 22, x + 22, 34, danger, 2);
            segment(x + 13, 35, x + 25, 35, danger, 2);
            segment(x + 17, 15, x + 21, 15, danger, 2);
        }
    }

    void draw_ui() {
        fill_rect(0, 0, screen_width, toolbar_height, toolbar_color);
        draw_button(8, "undo");
        draw_button(52, "redo");
        draw_button(96, "clear");
        fill_rect(143, 10, 145, 46, {57, 69, 89});

        for (const auto [index, color] : std::views::enumerate(palette)) {
            const int x = 153 + static_cast<int>(index) * 29;
            if (color == color_) {
                rounded_rect(x - 3, 7, x + 27, 49, 8, accent);
                rounded_rect(x - 1, 9, x + 25, 47, 7, toolbar_color);
            }
            rounded_rect(x, 13, x + 22, 43, 6, color);
            if (color == Color{255, 255, 255}) {
                rounded_rect(x, 13, x + 22, 43, 6, {215, 223, 234});
                rounded_rect(x + 2, 15, x + 20, 41, 5, page_color);
            }
        }

        fill_rect(393, 10, 395, 46, {57, 69, 89});
        for (const auto [index, center] : std::views::enumerate(brush_centers)) {
            if (brush_size_ == brush_sizes[index]) {
                rounded_rect(center - 11, 12, center + 11, 44, 8, accent);
                rounded_rect(center - 9, 14, center + 9, 42, 7, {53, 68, 91});
            }
            disc(center, 28, static_cast<int>(index) * 2 + 3, {231, 238, 248}, false);
        }
    }

    Snapshot snapshot() const {
        Snapshot state(static_cast<std::size_t>(page_width * page_height * bytes_per_pixel));
        for (const int row : std::views::iota(0, page_height)) {
            const auto source = static_cast<std::size_t>(((page_y + row) * screen_width + page_x) * bytes_per_pixel);
            const auto destination = static_cast<std::size_t>(row * page_width * bytes_per_pixel);
            std::ranges::copy_n(pixels_.begin() + static_cast<std::ptrdiff_t>(source),
                                page_width * bytes_per_pixel,
                                state.begin() + static_cast<std::ptrdiff_t>(destination));
        }
        return state;
    }

    void restore(const Snapshot& state) {
        for (const int row : std::views::iota(0, page_height)) {
            const auto destination = static_cast<std::size_t>(((page_y + row) * screen_width + page_x) * bytes_per_pixel);
            const auto source = static_cast<std::size_t>(row * page_width * bytes_per_pixel);
            std::ranges::copy_n(state.begin() + static_cast<std::ptrdiff_t>(source),
                                page_width * bytes_per_pixel,
                                pixels_.begin() + static_cast<std::ptrdiff_t>(destination));
        }
        flush();
    }

    void flush() {
        framebuffer_.write_frame(pixels_);
    }

    void flush_region(int x0, int y0, int x1, int y1) {
        framebuffer_.write_region(pixels_, x0, y0, x1, y1);
    }

    fb_painter::Framebuffer framebuffer_;
    std::vector<std::uint8_t> pixels_;
    std::vector<Snapshot> history_;
    std::vector<Snapshot> redo_history_;
    Color color_{palette.front()};
    int brush_size_{brush_sizes[1]};
};

class TouchReader {
public:
    TouchReader() : device_("/dev/input/event0", O_RDONLY),
                    calibration_(fb_painter::load_calibration()) {}

    struct State {
        int x{};
        int y{};
        bool touching{};
    };

    [[nodiscard]] std::generator<State> reports() {
        while (true) {
            input_event event{};
            const auto bytes = ::read(device_.get(), &event, sizeof(event));
            if (bytes < 0 && errno == EINTR) continue;
            if (bytes != sizeof(event))
                throw std::runtime_error("touch input ended or returned a partial event");

            if (event.type == EV_ABS) {
                if (event.code == ABS_X) raw_x_ = event.value;
                else if (event.code == ABS_Y) raw_y_ = event.value;
                else if (event.code == ABS_PRESSURE) pressure_ = event.value;
            } else if (event.type == EV_KEY && event.code == BTN_TOUCH) {
                key_available_ = true;
                key_down_ = event.value != 0;
            }
            if (event.type != EV_SYN || event.code != SYN_REPORT) continue;

            const auto point = fb_painter::map_touch(
                {static_cast<double>(raw_x_), static_cast<double>(raw_y_)}, calibration_);
            const bool touching = key_available_ ? key_down_ : pressure_ > 0;
            if (touching) {
                if (!was_touching_) {
                    sample_count_ = 0;
                    next_sample_ = 0;
                    contact_ready_ = false;
                }
                samples_[next_sample_] = point;
                next_sample_ = (next_sample_ + 1) % samples_.size();
                sample_count_ = std::min(sample_count_ + 1, samples_.size());
                if (sample_count_ < samples_.size()) {
                    was_touching_ = true;
                    continue;
                }
                std::array<double, 3> xs{}, ys{};
                for (const auto i : std::views::iota(std::size_t{0}, samples_.size())) {
                    xs[i] = samples_[i].x;
                    ys[i] = samples_[i].y;
                }
                std::ranges::sort(xs);
                std::ranges::sort(ys);
                const double median_x = xs[1];
                const double median_y = ys[1];
                if (!contact_ready_) {
                    filtered_x_ = median_x;
                    filtered_y_ = median_y;
                    contact_ready_ = true;
                } else {
                    const double distance = std::hypot(median_x - filtered_x_, median_y - filtered_y_);
                    const double alpha = std::min(0.92, 0.18 + distance / 24.0);
                    filtered_x_ += alpha * (median_x - filtered_x_);
                    filtered_y_ += alpha * (median_y - filtered_y_);
                }
                x_ = static_cast<int>(std::lround(filtered_x_));
                y_ = static_cast<int>(std::lround(filtered_y_));
            } else {
                sample_count_ = 0;
                contact_ready_ = false;
                x_ = static_cast<int>(std::lround(point.x));
                y_ = static_cast<int>(std::lround(point.y));
            }
            was_touching_ = touching;
            co_yield State{x_, y_, touching};
        }
    }

private:
    FileDescriptor device_;
    fb_painter::Calibration calibration_;
    int raw_x_{};
    int raw_y_{};
    int pressure_{};
    int x_{};
    int y_{};
    std::array<fb_painter::Point, 3> samples_{};
    std::size_t sample_count_{};
    std::size_t next_sample_{};
    double filtered_x_{};
    double filtered_y_{};
    bool key_available_{};
    bool key_down_{};
    bool was_touching_{};
    bool contact_ready_{};
};

} // namespace

int main() {
    try {
        TouchReader touch;
        Canvas canvas;
        std::println("fb-painter ready. Touch the canvas to draw.");

        enum class Gesture { none, draw, ui, ignore };
        Gesture gesture = Gesture::none;
        int previous_x = 0;
        int previous_y = 0;
        bool was_touching = false;

        for (const auto& report : touch.reports()) {
            const int x = report.x;
            const int y = report.y;
            const bool touching = report.touching;

            if (touching && !was_touching) {
                const auto hit = canvas.hit_test(x, y);
                switch (hit.action) {
                case Canvas::Action::draw:
                    canvas.save_state();
                    gesture = Gesture::draw;
                    canvas.draw_line(x, y, x, y);
                    previous_x = x;
                    previous_y = y;
                    break;
                case Canvas::Action::color:
                    canvas.set_color(hit.color);
                    gesture = Gesture::ui;
                    break;
                case Canvas::Action::size:
                    canvas.set_brush_size(hit.size);
                    gesture = Gesture::ui;
                    break;
                case Canvas::Action::undo:
                    canvas.undo();
                    gesture = Gesture::ui;
                    break;
                case Canvas::Action::redo:
                    canvas.redo();
                    gesture = Gesture::ui;
                    break;
                case Canvas::Action::clear:
                    canvas.save_state();
                    canvas.clear();
                    gesture = Gesture::ui;
                    break;
                default:
                    gesture = Gesture::ignore;
                    break;
                }
            } else if (touching && gesture == Gesture::draw &&
                       (x != previous_x || y != previous_y)) {
                canvas.draw_line(previous_x, previous_y, x, y);
                previous_x = x;
                previous_y = y;
            } else if (!touching) {
                gesture = Gesture::none;
            }
            was_touching = touching;
        }
    } catch (const std::exception& error) {
        std::println(stderr, "fb-painter: {}", error.what());
        return 1;
    }
}
