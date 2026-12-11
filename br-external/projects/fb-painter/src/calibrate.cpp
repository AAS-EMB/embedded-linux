#include "calibrate.hpp"
#include "framebuffer.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <linux/input.h>
#include <print>
#include <ranges>
#include <stdexcept>
#include <string>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace std::chrono_literals;
using fb_painter::Point;
using fb_painter::Sample;
constexpr int bytes_per_pixel = 3;
constexpr int target_inset = 16;
constexpr int samples_per_target = 40;
constexpr std::string_view calibration_path = "/etc/fb-painter/touch.json";
constexpr std::string_view temporary_path = "/etc/fb-painter/touch.json.tmp";
constexpr std::string_view service_path = "/etc/init.d/S99fb-painter";
constexpr std::string_view pid_path = "/var/run/fb-painter.pid";
constexpr std::array target_x{target_inset, fb_painter::screen_width / 2,
                              fb_painter::screen_width - target_inset - 1};
constexpr std::array target_y{target_inset, fb_painter::screen_height / 2,
                              fb_painter::screen_height - target_inset - 1};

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

int run_service(const char* action) {
    const pid_t child = ::fork();
    if (child == 0) {
        ::execl(service_path.data(), service_path.data(), action, nullptr);
        ::_exit(127);
    }
    if (child < 0) return -1;
    int status{};
    if (::waitpid(child, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

class ServiceGuard {
public:
    ServiceGuard() : was_running_(::access(pid_path.data(), F_OK) == 0) {
        if (was_running_) run_service("stop");
    }
    ~ServiceGuard() {
        if (was_running_ && !restarted_) run_service("start");
    }
    void start_after_success() {
        run_service("start");
        restarted_ = true;
    }

private:
    bool was_running_{};
    bool restarted_{};
};

class TargetDisplay {
public:
    TargetDisplay() : device_(fb_painter::screen_width, fb_painter::screen_height), frame_(
        fb_painter::screen_width * fb_painter::screen_height * bytes_per_pixel) {
    }

    void show(Point target, const std::array<Point, fb_painter::target_count>& completed,
              std::size_t completed_count) {
        for (const auto pixel_index : std::views::iota(std::size_t{0},
                                                       frame_.size() / bytes_per_pixel)) {
            const auto offset = pixel_index * bytes_per_pixel;
            frame_[offset] = 25;
            frame_[offset + 1] = 34;
            frame_[offset + 2] = 51;
        }
        for (const auto i : std::views::iota(std::size_t{0}, completed_count)) {
            disc(static_cast<int>(completed[i].x), static_cast<int>(completed[i].y), 7, {70,190,145});
            disc(static_cast<int>(completed[i].x), static_cast<int>(completed[i].y), 3, {236,248,243});
        }
        const int x = static_cast<int>(target.x);
        const int y = static_cast<int>(target.y);
        disc(x, y, 18, {61,78,105});
        disc(x, y, 12, {244,247,252});
        disc(x, y, 5, {235,82,91});
        line(x - 23, y, x + 23, y, {244,247,252});
        line(x, y - 23, x, y + 23, {244,247,252});
        flush();
    }

private:
    void pixel(int x, int y, const std::array<std::uint8_t, 3>& color) {
        if (x < 0 || x >= fb_painter::screen_width || y < 0 || y >= fb_painter::screen_height)
            return;
        const auto offset = static_cast<std::size_t>((y * fb_painter::screen_width + x) * bytes_per_pixel);
        std::ranges::copy(color, frame_.begin() + static_cast<std::ptrdiff_t>(offset));
    }
    void disc(int cx, int cy, int radius, const std::array<std::uint8_t, 3>& color) {
        for (const int y : std::views::iota(cy - radius, cy + radius + 1))
            for (const int x : std::views::iota(cx - radius, cx + radius + 1)) {
                const int dx = x - cx;
                const int dy = y - cy;
                if (dx * dx + dy * dy <= radius * radius) pixel(x, y, color);
            }
    }
    void line(int x0, int y0, int x1, int y1, const std::array<std::uint8_t, 3>& color) {
        const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        for (const int i : std::views::iota(0, steps + 1))
            pixel(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, color);
    }
    void flush() {
        device_.write_frame(frame_);
    }

    fb_painter::Framebuffer device_;
    std::vector<std::uint8_t> frame_;
};

Sample capture_target(FileDescriptor& input, TargetDisplay& display, Point target,
                      std::size_t index, const std::array<Point, fb_painter::target_count>& completed,
                      std::size_t completed_count) {
    display.show(target, completed, completed_count);
    std::println("Target {}/{} at ({:.0f}, {:.0f}): tap the red center, hold steady, then release.",
                 index + 1, fb_painter::target_count, target.x, target.y);

    int raw_x = 0;
    int raw_y = 0;
    int pressure = 0;
    bool key_available = false;
    bool key_down = false;
    std::array<Point, samples_per_target> samples{};
    std::size_t count = 0;
    const auto deadline = std::chrono::steady_clock::now() + 20s;

    while (std::chrono::steady_clock::now() < deadline) {
        const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(
            deadline - std::chrono::steady_clock::now());
        timeval timeout{
            static_cast<time_t>(remaining.count() / 1'000'000),
            static_cast<suseconds_t>(remaining.count() % 1'000'000),
        };
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(input.get(), &readable);
        const int ready = ::select(input.get() + 1, &readable, nullptr, nullptr, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) throw std::runtime_error(std::format("touch select failed: {}", std::strerror(errno)));
        if (ready == 0) break;

        input_event event{};
        if (::read(input.get(), &event, sizeof(event)) != sizeof(event)) continue;
        if (event.type == EV_KEY && event.code == BTN_TOUCH) {
            key_available = true;
            key_down = event.value != 0;
        } else if (event.type == EV_ABS) {
            if (event.code == ABS_X) raw_x = event.value;
            else if (event.code == ABS_Y) raw_y = event.value;
            else if (event.code == ABS_PRESSURE) pressure = event.value;
        } else if (event.type == EV_SYN && event.code == SYN_REPORT) {
            const bool touching = key_available ? key_down : pressure > 0;
            if (touching && count < samples.size()) {
                samples[count++] = {static_cast<double>(raw_x), static_cast<double>(raw_y)};
            } else if (!touching && count > 0) {
                break;
            }
        }
    }
    if (count < 8)
        throw std::runtime_error("not enough touch samples; check the stylus and /dev/input/event0, then retry");

    auto median_component = [count](auto& points, auto member) {
        std::array<double, samples_per_target> values{};
        for (const auto i : std::views::iota(std::size_t{0}, count))
            values[i] = points[i].*member;
        std::ranges::sort(values | std::views::take(count));
        if (count % 2) return values[count / 2];
        return (values[count / 2 - 1] + values[count / 2]) / 2;
    };
    const double median_x = median_component(samples, &Point::x);
    const double median_y = median_component(samples, &Point::y);
    std::array<double, samples_per_target> deviations_x{};
    std::array<double, samples_per_target> deviations_y{};
    for (const auto i : std::views::iota(std::size_t{0}, count)) {
        deviations_x[i] = std::abs(samples[i].x - median_x);
        deviations_y[i] = std::abs(samples[i].y - median_y);
    }
    std::ranges::sort(deviations_x | std::views::take(count));
    std::ranges::sort(deviations_y | std::views::take(count));
    const auto median_deviation = [count](const auto& values) {
        if (count % 2) return values[count / 2];
        return (values[count / 2 - 1] + values[count / 2]) / 2;
    };
    const double mad_x = median_deviation(deviations_x);
    const double mad_y = median_deviation(deviations_y);
    std::println("Captured {} samples (median deviation {:.0f}, {:.0f}).", count, mad_x, mad_y);
    return {median_x, median_y, std::max(mad_x, mad_y)};
}

void save_calibration(const fb_painter::FitReport& report,
                      const std::array<Sample, fb_painter::target_count>& samples,
                      const std::array<Point, fb_painter::target_count>& targets) {
    std::filesystem::create_directories("/etc/fb-painter");
    std::ofstream output(std::string(temporary_path), std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create calibration file");
    const auto& calibration = report.calibration;
    output << std::format(
        "{{\n  \"model\": \"quadratic-v1\",\n  \"raw_center\": [{:.8f}, {:.8f}],\n"
        "  \"raw_scale\": [{:.8f}, {:.8f}],\n  \"coefficients_x\": [",
        calibration.center.x, calibration.center.y, calibration.scale.x, calibration.scale.y);
    for (const auto i : std::views::iota(std::size_t{0}, fb_painter::feature_count))
        output << std::format("{}{}", i ? ", " : "", calibration.x_coefficients[i]);
    output << "],\n  \"coefficients_y\": [";
    for (const auto i : std::views::iota(std::size_t{0}, fb_painter::feature_count))
        output << std::format("{}{}", i ? ", " : "", calibration.y_coefficients[i]);
    output << std::format(
        "],\n  \"fit_rms_px\": {:.4f},\n  \"fit_max_px\": {:.4f},\n"
        "  \"validation_rms_px\": {:.4f},\n  \"validation_max_px\": {:.4f},\n  \"targets\": [\n",
        report.rms, report.maximum, report.validation_rms, report.validation_maximum);
    for (const auto i : std::views::iota(std::size_t{0}, fb_painter::target_count)) {
        output << std::format(
            "    {{\"screen\": [{:.0f}, {:.0f}], \"raw\": [{:.0f}, {:.0f}], \"mad\": {:.0f}}}{}\n",
            targets[i].x, targets[i].y, samples[i].x, samples[i].y, samples[i].spread,
            i + 1 == fb_painter::target_count ? "" : ",");
    }
    output << "  ]\n}\n";
    output.close();
    if (!output || ::rename(std::string(temporary_path).c_str(),
                            std::string(calibration_path).c_str()) != 0)
        throw std::runtime_error(std::format("failed saving calibration: {}", std::strerror(errno)));
}

} // namespace

int main() {
    try {
        ServiceGuard service;
        FileDescriptor input("/dev/input/event0", O_RDONLY);
        TargetDisplay display;
        std::array<Point, fb_painter::target_count> targets{};
        for (const auto row : std::views::iota(std::size_t{0}, target_y.size()))
            for (const auto column : std::views::iota(std::size_t{0}, target_x.size()))
                targets[row * 3 + column] = {static_cast<double>(target_x[column]),
                                             static_cast<double>(target_y[row])};

        std::println("ADS7846 nine-point touchscreen calibration");
        std::println("Tap each red center, hold the stylus steady, then release.");
        std::array<Sample, fb_painter::target_count> samples{};
        std::array<Point, fb_painter::target_count> completed{};
        for (const auto index : std::views::iota(std::size_t{0}, samples.size())) {
            samples[index] = capture_target(input, display, targets[index], index,
                                            completed, index);
            completed[index] = targets[index];
        }

        const auto report = fb_painter::fit_calibration(samples, targets);
        save_calibration(report, samples, targets);
        std::println("Calibration saved to {}", calibration_path);
        std::println("Cross-check error: RMS {:.1f}px, maximum {:.1f}px.",
                     report.validation_rms, report.validation_maximum);
        std::println("Calibration complete.");
        service.start_after_success();
    } catch (const std::exception& error) {
        std::println(stderr, "Calibration failed: {}", error.what());
        return 1;
    }
}
