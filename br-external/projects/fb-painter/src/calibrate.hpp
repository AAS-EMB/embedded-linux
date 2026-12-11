#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <format>
#include <iterator>
#include <limits>
#include <numeric>
#include <regex>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fb_painter {

inline constexpr int screen_width = 480;
inline constexpr int screen_height = 320;
inline constexpr std::size_t feature_count = 6;
inline constexpr std::size_t target_count = 9;
using Features = std::array<double, feature_count>;
using Coefficients = std::array<double, feature_count>;

struct Point {
    double x{};
    double y{};
};

struct Sample {
    double x{};
    double y{};
    double spread{};
};

struct Calibration {
    Point center{};
    Point scale{1, 1};
    Coefficients x_coefficients{};
    Coefficients y_coefficients{};
    std::array<Point, 4> corners{};
    std::array<int, 4> bounds{};
    enum class Kind { quadratic, corners, bounds } kind{Kind::quadratic};
};

struct FitReport {
    Calibration calibration;
    double rms{};
    double maximum{};
    double validation_rms{};
    double validation_maximum{};
};

inline Features features(Point raw, Point center, Point scale) {
    const double u = (raw.x - center.x) / scale.x;
    const double v = (raw.y - center.y) / scale.y;
    return {1, u, v, u * v, u * u, v * v};
}

inline std::vector<double> json_numbers(std::string_view json, std::string_view key) {
    const std::regex key_pattern(std::format(R"json("{}"\s*:\s*\[([^\]]*)\])json", key));
    std::smatch match;
    const std::string owned(json);
    if (!std::regex_search(owned, match, key_pattern))
        throw std::runtime_error(std::format("missing calibration field '{}'", key));
    const std::regex number_pattern(R"([-+]?(?:\d*\.\d+|\d+\.?\d*)(?:[eE][-+]?\d+)?)");
    const auto body = match[1].str();
    std::vector<double> result;
    for (std::sregex_iterator it(body.begin(), body.end(), number_pattern), end; it != end; ++it)
        result.push_back(std::stod(it->str()));
    return result;
}

inline std::vector<double> json_numbers(const std::string& json, std::string_view key,
                                        std::string_view parent) {
    const std::regex object_pattern(std::format(R"json("{}"\s*:\s*\{{([^\}}]*)\}})json", parent));
    std::smatch object_match;
    if (!std::regex_search(json, object_match, object_pattern))
        throw std::runtime_error(std::format("missing calibration object '{}'", parent));
    return json_numbers(object_match[1].str(), key);
}

inline Calibration load_calibration(const std::string& path = "/etc/fb-painter/touch.json") {
    std::ifstream input(path);
    if (!input)
        throw std::runtime_error("touchscreen is not calibrated; run fb-painter-calibrate");
    const std::string json{std::istreambuf_iterator<char>{input}, {}};
    Calibration result;
    if (json.find("quadratic-v1") != std::string::npos) {
        const auto center = json_numbers(json, "raw_center");
        const auto scale = json_numbers(json, "raw_scale");
        const auto cx = json_numbers(json, "coefficients_x");
        const auto cy = json_numbers(json, "coefficients_y");
        if (center.size() != 2 || scale.size() != 2 || cx.size() != feature_count ||
            cy.size() != feature_count || scale[0] <= 0 || scale[1] <= 0)
            throw std::runtime_error("invalid touchscreen calibration; recalibrate");
        result.center = {center[0], center[1]};
        result.scale = {scale[0], scale[1]};
        std::ranges::copy(cx, result.x_coefficients.begin());
        std::ranges::copy(cy, result.y_coefficients.begin());
        return result;
    }

    if (json.find("corners") != std::string::npos) {
        constexpr std::array keys{"top_left", "top_right", "bottom_left", "bottom_right"};
        for (const auto i : std::views::iota(std::size_t{0}, keys.size())) {
            const auto corner = json_numbers(json, keys[i], "corners");
            if (corner.size() != 2)
                throw std::runtime_error("invalid corner calibration; recalibrate");
            result.corners[i] = {corner[0], corner[1]};
        }
        result.kind = Calibration::Kind::corners;
        return result;
    }

    constexpr std::array keys{"x_min", "x_max", "y_min", "y_max"};
    for (const auto i : std::views::iota(std::size_t{0}, keys.size())) {
        const std::regex key_pattern(std::format(R"json("{}"\s*:\s*(-?\d+))json", keys[i]));
        std::smatch match;
        if (!std::regex_search(json, match, key_pattern))
            throw std::runtime_error("invalid touchscreen calibration; recalibrate");
        result.bounds[i] = std::stoi(match[1].str());
    }
    if (result.bounds[0] >= result.bounds[1] || result.bounds[2] >= result.bounds[3])
        throw std::runtime_error("invalid touchscreen calibration; recalibrate");
    result.kind = Calibration::Kind::bounds;
    return result;
}

inline Point map_touch(Point raw, const Calibration& calibration) {
    if (calibration.kind == Calibration::Kind::quadratic) {
        const auto terms = features(raw, calibration.center, calibration.scale);
        Point mapped{
            std::inner_product(calibration.x_coefficients.begin(),
                               calibration.x_coefficients.end(), terms.begin(), 0.0),
            std::inner_product(calibration.y_coefficients.begin(),
                               calibration.y_coefficients.end(), terms.begin(), 0.0),
        };
        return {std::clamp(mapped.x, 0.0, screen_width - 1.0),
                std::clamp(mapped.y, 0.0, screen_height - 1.0)};
    }
    if (calibration.kind == Calibration::Kind::bounds) {
        const auto [xmin, xmax, ymin, ymax] = calibration.bounds;
        const double x = std::clamp(raw.x, static_cast<double>(xmin), static_cast<double>(xmax));
        const double y = std::clamp(raw.y, static_cast<double>(ymin), static_cast<double>(ymax));
        return {(x - xmin) * (screen_width - 1) / (xmax - xmin),
                (ymax - y) * (screen_height - 1) / (ymax - ymin)};
    }

    const auto& [tl, tr, bl, br] = calibration.corners;
    const double center_x = (tl.x + tr.x + bl.x + br.x) / 4;
    const double center_y = (tl.y + tr.y + bl.y + br.y) / 4;
    const double hx = (tr.x + br.x - tl.x - bl.x) / 2;
    const double hy = (tr.y + br.y - tl.y - bl.y) / 2;
    const double vx = (bl.x + br.x - tl.x - tr.x) / 2;
    const double vy = (bl.y + br.y - tl.y - tr.y) / 2;
    const double ox = center_x - (hx + vx) / 2;
    const double oy = center_y - (hy + vy) / 2;
    const double determinant = hx * vy - hy * vx;
    if (std::abs(determinant) < 1)
        throw std::runtime_error("invalid corner calibration; recalibrate");
    const double dx = raw.x - ox;
    const double dy = raw.y - oy;
    const double u = (dx * vy - dy * vx) / determinant;
    const double v = (hx * dy - hy * dx) / determinant;
    return {std::clamp(u, 0.0, 1.0) * (screen_width - 1),
            std::clamp(v, 0.0, 1.0) * (screen_height - 1)};
}

inline Coefficients weighted_fit(const std::vector<Features>& design,
                                 const std::vector<double>& values,
                                 const std::vector<double>& weights,
                                 const std::vector<bool>& included) {
    std::array<std::array<double, feature_count + 1>, feature_count> matrix{};
    for (std::size_t row = 0; row < design.size(); ++row) {
        if (!included[row]) continue;
        const double weight_squared = weights[row] * weights[row];
        for (const auto i : std::views::iota(std::size_t{0}, feature_count)) {
            for (const auto j : std::views::iota(std::size_t{0}, feature_count))
                matrix[i][j] += weight_squared * design[row][i] * design[row][j];
            matrix[i][feature_count] += weight_squared * design[row][i] * values[row];
        }
    }

    for (const auto column : std::views::iota(std::size_t{0}, feature_count)) {
        auto pivot = column;
        for (const auto row : std::views::iota(column + 1, feature_count))
            if (std::abs(matrix[row][column]) > std::abs(matrix[pivot][column])) pivot = row;
        if (std::abs(matrix[pivot][column]) < 1e-10)
            throw std::runtime_error("calibration points are degenerate; retry all nine targets");
        std::swap(matrix[pivot], matrix[column]);
        const double divisor = matrix[column][column];
        for (const auto j : std::views::iota(column, feature_count + 1))
            matrix[column][j] /= divisor;
        for (const auto row : std::views::iota(std::size_t{0}, feature_count)) {
            if (row == column) continue;
            const double factor = matrix[row][column];
            for (const auto j : std::views::iota(column, feature_count + 1))
                matrix[row][j] -= factor * matrix[column][j];
        }
    }
    Coefficients coefficients{};
    for (const auto i : std::views::iota(std::size_t{0}, feature_count))
        coefficients[i] = matrix[i][feature_count];
    return coefficients;
}

inline FitReport fit_calibration(const std::array<Sample, target_count>& samples,
                                 const std::array<Point, target_count>& targets) {
    const auto [min_x, max_x] = std::ranges::minmax(samples, {}, &Sample::x);
    const auto [min_y, max_y] = std::ranges::minmax(samples, {}, &Sample::y);
    Calibration calibration;
    calibration.center = {(min_x.x + max_x.x) / 2, (min_y.y + max_y.y) / 2};
    calibration.scale = {(max_x.x - min_x.x) / 2, (max_y.y - min_y.y) / 2};
    if (calibration.scale.x < 1 || calibration.scale.y < 1)
        throw std::runtime_error("touch coordinates did not span the display; retry");

    std::vector<Features> design;
    std::vector<double> spread;
    for (const auto& sample : samples) {
        design.push_back(features({sample.x, sample.y}, calibration.center, calibration.scale));
        spread.push_back(std::max(sample.spread, 1.0));
    }
    auto sorted_spread = spread;
    std::ranges::sort(sorted_spread);
    const double typical_spread = std::max(sorted_spread[sorted_spread.size() / 2], 1.0);
    std::vector<double> weights;
    for (const double value : spread)
        weights.push_back(std::sqrt(typical_spread / std::max(value, typical_spread)));
    std::vector<bool> included(target_count, true);
    std::vector<double> target_x, target_y;
    for (const auto target : targets) {
        target_x.push_back(target.x);
        target_y.push_back(target.y);
    }
    calibration.x_coefficients = weighted_fit(design, target_x, weights, included);
    calibration.y_coefficients = weighted_fit(design, target_y, weights, included);

    const auto predict = [&](const Features& terms, const Coefficients& coefficients) {
        return std::inner_product(terms.begin(), terms.end(), coefficients.begin(), 0.0);
    };
    std::array<double, target_count> residuals{};
    for (const auto i : std::views::iota(std::size_t{0}, target_count)) {
        const double dx = predict(design[i], calibration.x_coefficients) - targets[i].x;
        const double dy = predict(design[i], calibration.y_coefficients) - targets[i].y;
        residuals[i] = std::hypot(dx, dy);
    }
    const double rms = std::sqrt(std::inner_product(residuals.begin(), residuals.end(),
                                                    residuals.begin(), 0.0) / target_count);
    const double maximum = *std::ranges::max_element(residuals);

    std::array<double, target_count> validation{};
    for (const auto held_out : std::views::iota(std::size_t{0}, target_count)) {
        included[held_out] = false;
        const auto x_fit = weighted_fit(design, target_x, weights, included);
        const auto y_fit = weighted_fit(design, target_y, weights, included);
        included[held_out] = true;
        const double dx = predict(design[held_out], x_fit) - targets[held_out].x;
        const double dy = predict(design[held_out], y_fit) - targets[held_out].y;
        validation[held_out] = std::hypot(dx, dy);
    }
    const double validation_rms = std::sqrt(std::inner_product(validation.begin(), validation.end(),
                                                               validation.begin(), 0.0) / target_count);
    const double validation_maximum = *std::ranges::max_element(validation);
    if (rms > 18 || maximum > 36 || validation_rms > 24 || validation_maximum > 48)
        throw std::runtime_error(std::format("fit inaccurate (cross-check RMS {:.1f}px, max {:.1f}px); retry",
                                             validation_rms, validation_maximum));

    double determinant_sign = 0;
    for (const double u : {-1.0, 0.0, 1.0}) {
        for (const double v : {-1.0, 0.0, 1.0}) {
            const auto& x = calibration.x_coefficients;
            const auto& y = calibration.y_coefficients;
            const double dxdu = x[1] + x[3] * v + 2 * x[4] * u;
            const double dxdv = x[2] + x[3] * u + 2 * x[5] * v;
            const double dydu = y[1] + y[3] * v + 2 * y[4] * u;
            const double dydv = y[2] + y[3] * u + 2 * y[5] * v;
            const double determinant = dxdu * dydv - dxdv * dydu;
            if (std::abs(determinant) < 1)
                throw std::runtime_error("calibration mapping folds near an edge; retry");
            if (determinant_sign == 0) determinant_sign = std::copysign(1.0, determinant);
            else if (determinant_sign * determinant < 0)
                throw std::runtime_error("calibration mapping is inconsistent; retry");
        }
    }
    return {calibration, rms, maximum, validation_rms, validation_maximum};
}

} // namespace fb_painter
