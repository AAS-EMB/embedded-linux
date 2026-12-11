#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <linux/fb.h>
#include <ranges>
#include <print>
#include <stdexcept>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>
#include <fcntl.h>

namespace fb_painter {

class Framebuffer {
public:
    Framebuffer(int width, int height) : width_(width), height_(height) {
        std::string modes;
        for (const int index : std::views::iota(0, 4)) {
            const auto path = std::format("/dev/fb{}", index);
            const int candidate = ::open(path.c_str(), O_RDWR);
            if (candidate < 0) continue;

            fb_var_screeninfo variable{};
            fb_fix_screeninfo fixed{};
            const bool queried = ::ioctl(candidate, FBIOGET_VSCREENINFO, &variable) == 0 &&
                                 ::ioctl(candidate, FBIOGET_FSCREENINFO, &fixed) == 0;
            if (queried) {
                modes += std::format(" {}={}x{}x{}", fixed.id, variable.xres,
                                     variable.yres, variable.bits_per_pixel);
                const int bytes_per_pixel = (variable.bits_per_pixel + 7) / 8;
                const bool valid_depth = variable.bits_per_pixel == 16 ||
                                         variable.bits_per_pixel == 24 ||
                                         variable.bits_per_pixel == 32;
                if (variable.xres == static_cast<unsigned>(width_) &&
                    variable.yres == static_cast<unsigned>(height_) && valid_depth &&
                    fixed.line_length >= static_cast<unsigned>(width_ * bytes_per_pixel)) {
                    fd_ = candidate;
                    stride_ = static_cast<int>(fixed.line_length);
                    bytes_per_pixel_ = bytes_per_pixel;
                    red_ = variable.red;
                    green_ = variable.green;
                    blue_ = variable.blue;
                    alpha_ = variable.transp;
                    std::println("Framebuffer {}: {}x{}x{}", path, width_, height_,
                                 variable.bits_per_pixel);
                    return;
                }
            }
            ::close(candidate);
        }
        throw std::runtime_error(std::format(
            "no {}x{} framebuffer found (detected{}); check the panel DRM driver",
            width_, height_, modes));
    }

    ~Framebuffer() { if (fd_ >= 0) ::close(fd_); }
    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    [[nodiscard]] int stride() const { return stride_; }

    void write_frame(const std::vector<std::uint8_t>& rgb) const {
        std::vector<std::uint8_t> frame(static_cast<std::size_t>(stride_ * height_));
        std::vector<std::uint8_t> row(static_cast<std::size_t>(width_ * bytes_per_pixel_));
        for (const int y : std::views::iota(0, height_)) {
            convert_row(rgb, y, 0, width_, row);
            std::ranges::copy(row, frame.begin() + static_cast<std::ptrdiff_t>(y * stride_));
        }
        seek_and_write(0, frame.data(), frame.size());
    }

    void write_region(const std::vector<std::uint8_t>& rgb, int x0, int y0,
                      int x1, int y1) const {
        const int left = std::clamp(x0, 0, width_);
        const int right = std::clamp(x1, 0, width_);
        const int top = std::clamp(y0, 0, height_);
        const int bottom = std::clamp(y1, 0, height_);
        std::vector<std::uint8_t> row(static_cast<std::size_t>((right - left) * bytes_per_pixel_));
        for (const int y : std::views::iota(top, bottom)) {
            convert_row(rgb, y, left, right, row);
            seek_and_write(static_cast<off_t>(y) * stride_ + left * bytes_per_pixel_,
                           row.data(), row.size());
        }
    }

private:
    static std::uint32_t scale_channel(std::uint8_t value, const fb_bitfield& field) {
        if (field.length == 0) return 0;
        const auto maximum = (std::uint64_t{1} << field.length) - 1;
        std::uint32_t scaled = static_cast<std::uint32_t>((value * maximum + 127) / 255);
        if (field.msb_right) {
            std::uint32_t reversed = 0;
            for (const auto bit : std::views::iota(0u, field.length))
                reversed |= ((scaled >> bit) & 1u) << (field.length - bit - 1);
            scaled = reversed;
        }
        return scaled << field.offset;
    }

    void convert_row(const std::vector<std::uint8_t>& rgb, int y, int x0, int x1,
                     std::vector<std::uint8_t>& output) const {
        for (const int x : std::views::iota(x0, x1)) {
            const auto source = static_cast<std::size_t>((y * width_ + x) * 3);
            const auto pixel = scale_channel(rgb[source], red_) |
                               scale_channel(rgb[source + 1], green_) |
                               scale_channel(rgb[source + 2], blue_);
            const auto destination = static_cast<std::size_t>((x - x0) * bytes_per_pixel_);
            for (const auto byte : std::views::iota(0, bytes_per_pixel_))
                output[destination + static_cast<std::size_t>(byte)] =
                    static_cast<std::uint8_t>(pixel >> (byte * 8));
            if (alpha_.length > 0) {
                const auto alpha = (std::uint32_t{1} << alpha_.length) - 1;
                const auto packed_alpha = alpha << alpha_.offset;
                for (const auto byte : std::views::iota(0, bytes_per_pixel_))
                    output[destination + static_cast<std::size_t>(byte)] |=
                        static_cast<std::uint8_t>(packed_alpha >> (byte * 8));
            }
        }
    }

    void seek_and_write(off_t offset, const std::uint8_t* data, std::size_t size) const {
        if (::lseek(fd_, offset, SEEK_SET) < 0)
            throw std::runtime_error(std::format("framebuffer seek failed: {}", strerror(errno)));
        while (size > 0) {
            const auto written = ::write(fd_, data, size);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0)
                throw std::runtime_error(std::format("framebuffer write failed: {}", strerror(errno)));
            data += written;
            size -= static_cast<std::size_t>(written);
        }
    }

    int width_;
    int height_;
    int fd_{-1};
    int stride_{};
    int bytes_per_pixel_{};
    fb_bitfield red_{};
    fb_bitfield green_{};
    fb_bitfield blue_{};
    fb_bitfield alpha_{};
};

} // namespace fb_painter
