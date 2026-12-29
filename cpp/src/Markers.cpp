// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "plotcore/Markers.hpp"

#include "plotcore/Parallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace plotcore {
namespace {

/// `floor(value)` without the library call, as Scatter.cpp has it.
long long floorOf(double value)
{
    const auto whole = static_cast<long long>(value);
    return whole - (value < static_cast<double>(whole) ? 1 : 0);
}

/// The signed distance to a box of half sides `hx` and `hy` about the origin.
double boxDistance(double x, double y, double hx, double hy)
{
    const double qx = std::abs(x) - hx;
    const double qy = std::abs(y) - hy;
    const double outside = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0));
    return outside + std::min(std::max(qx, qy), 0.0);
}

/// Two bars `width` wide, along the axes, each reaching `arm` from the origin.
double barsDistance(double x, double y, double arm, double width)
{
    return std::min(boxDistance(x, y, arm, width / 2.0), boxDistance(x, y, width / 2.0, arm));
}

/// The largest radius and the heaviest edge of a marker, in pixels of the
/// image: its stamp is the square of it, and a run of its pixels a sixteen-bit
/// number.
constexpr double kLargest = 2048.0;

constexpr std::array<const char*, 5> kNames{"circle", "square", "diamond", "cross", "plus"};

} // namespace

const char* markerShapeName(MarkerShape shape)
{
    return kNames[static_cast<std::size_t>(shape)];
}

bool markerShapeOf(const std::string& name, MarkerShape& out)
{
    for (std::size_t k = 0; k < kNames.size(); ++k) {
        if (name == kNames[k]) {
            out = static_cast<MarkerShape>(k);
            return true;
        }
    }
    return false;
}

bool Marker::stroked() const
{
    return !filled || shape == MarkerShape::Cross || shape == MarkerShape::Plus;
}

double Marker::reach() const
{
    const double half = edge / 2.0;
    switch (shape) {
    case MarkerShape::Circle:
        return radius;
    case MarkerShape::Square:
    case MarkerShape::Diamond:
        return radius * kMarkerSquare * std::numbers::sqrt2;
    case MarkerShape::Plus:
        return std::hypot(radius, half);
    case MarkerShape::Cross:
        return std::hypot(radius * std::numbers::sqrt2, half);
    }
    return radius;
}

double Marker::distance(double dx, double dy) const
{
    // Turned a quarter of a right angle, for the diamond and the cross.
    const double u = (dx + dy) / std::numbers::sqrt2;
    const double v = (dx - dy) / std::numbers::sqrt2;
    const double side = radius * kMarkerSquare;
    double d = 0.0;
    switch (shape) {
    case MarkerShape::Circle:
        d = std::hypot(dx, dy) - radius;
        break;
    case MarkerShape::Square:
        d = boxDistance(dx, dy, side, side);
        break;
    case MarkerShape::Diamond:
        d = boxDistance(u, v, side, side);
        break;
    case MarkerShape::Plus:
        return barsDistance(dx, dy, radius, edge);
    case MarkerShape::Cross:
        return barsDistance(u, v, radius * std::numbers::sqrt2, edge);
    }
    // Hollow: the band between the outline and `edge` inside it.
    return filled ? d : std::max(d, -d - edge);
}

double markerEdgeFor(double radius, double widest)
{
    return std::clamp(radius / 2.0, 1.0, std::max(widest, 1.0));
}

void paintMarkers(std::span<const Point> centres, std::span<const Rgba> colours,
                  const Marker& marker, int width, int height, std::vector<std::uint8_t>& out)
{
    const auto w = static_cast<std::size_t>(std::max(width, 0));
    const auto h = static_cast<std::size_t>(std::max(height, 0));
    out.assign(4 * w * h, 0);
    if (w == 0 || h == 0 || centres.empty() || colours.empty()) {
        return;
    }
    Marker shape = marker;
    shape.radius = std::isfinite(marker.radius) ? std::clamp(marker.radius, 0.5, kLargest) : 0.5;
    shape.edge = std::isfinite(marker.edge) ? std::clamp(marker.edge, 0.0, kLargest) : 1.0;
    const double r = shape.radius;
    const double reach = shape.reach() + 0.5;
    // A filled disc is covered by `r + 1/2 - d` as it always was, to the bit:
    // the images drawn before there were shapes are the images drawn now.
    const bool disc = shape.shape == MarkerShape::Circle && shape.filled;

    // A marker's coverage worked out once for each sixteenth of a pixel its
    // centre can stand at, across and down, with each row's run of covered
    // pixels: a disc is then the stamp its centre asks for, copied. Worked out
    // a pixel at a time, with a root for every pixel on an edge and a span for
    // every row, a disc of two pixels cost two and a half times as much. Where
    // the centre is rounded to, a thirty-second of a pixel at most, moves the
    // edge by that and nothing else. A large dot is stamped from four steps a
    // pixel, so the stamps stay a few megabytes.
    const int steps = r > 256.0 ? 1 : r > 16.0 ? 4 : 16;
    const int around = static_cast<int>(std::ceil(reach));
    const int side = 2 * around + 2;
    const auto stampSize = static_cast<std::size_t>(side) * static_cast<std::size_t>(side);
    std::vector<float> stamps(static_cast<std::size_t>(steps * steps) * stampSize, 0.0F);
    std::vector<std::int16_t> spans(static_cast<std::size_t>(steps * steps * side) * 2, 0);
    for (int qy = 0; qy < steps; ++qy) {
        for (int qx = 0; qx < steps; ++qx) {
            const std::size_t stamp = static_cast<std::size_t>(qy * steps + qx);
            float* cover = &stamps[stamp * stampSize];
            std::int16_t* span = &spans[stamp * static_cast<std::size_t>(side) * 2];
            const double ox = (qx + 0.5) / steps;
            const double oy = (qy + 0.5) / steps;
            for (int j = 0; j < side; ++j) {
                int from = side;
                int to = -1;
                const double dy = static_cast<double>(j - around) + 0.5 - oy;
                for (int i = 0; i < side; ++i) {
                    const double dx = static_cast<double>(i - around) + 0.5 - ox;
                    const double c =
                        disc ? std::clamp(reach - std::sqrt(dx * dx + dy * dy), 0.0, 1.0)
                             : std::clamp(0.5 - shape.distance(dx, dy), 0.0, 1.0);
                    cover[j * side + i] = static_cast<float>(c);
                    if (c > 0.0) {
                        from = std::min(from, i);
                        to = std::max(to, i);
                    }
                }
                span[2 * j] = static_cast<std::int16_t>(from);
                span[2 * j + 1] = static_cast<std::int16_t>(to);
            }
        }
    }

    // Which discs touch each band of rows, in the order given.
    constexpr std::size_t kBand = 32;
    const std::size_t bands = (h + kBand - 1) / kBand;
    std::vector<std::uint32_t> start(bands + 1, 0);
    const auto rowsOf = [&](const Point& c, long long& top, long long& bottom) {
        if (!std::isfinite(c.x()) || !std::isfinite(c.y()) || c.x() + reach < 0.0 ||
            c.x() - reach >= static_cast<double>(w) || c.y() + reach < 0.0 ||
            c.y() - reach >= static_cast<double>(h)) {
            return false;
        }
        top = std::max<long long>(floorOf(c.y() - reach), 0);
        bottom = std::min<long long>(floorOf(c.y() + reach), static_cast<long long>(h) - 1);
        return true;
    };
    for (const Point& c : centres) {
        long long top = 0;
        long long bottom = 0;
        if (rowsOf(c, top, bottom)) {
            for (auto b = static_cast<std::size_t>(top) / kBand;
                 b <= static_cast<std::size_t>(bottom) / kBand; ++b) {
                ++start[b + 1];
            }
        }
    }
    for (std::size_t b = 1; b <= bands; ++b) {
        start[b] += start[b - 1];
    }
    std::vector<std::uint32_t> members(start[bands]);
    {
        std::vector<std::uint32_t> at(start.begin(), start.end() - 1);
        for (std::size_t i = 0; i < centres.size(); ++i) {
            long long top = 0;
            long long bottom = 0;
            if (rowsOf(centres[i], top, bottom)) {
                for (auto b = static_cast<std::size_t>(top) / kBand;
                     b <= static_cast<std::size_t>(bottom) / kBand; ++b) {
                    members[at[b]++] = static_cast<std::uint32_t>(i);
                }
            }
        }
    }

    // Each band painted front to back: the last disc first, each one after it
    // under what is there already. It composites to what painting them in
    // order over one another does, and a pixel that is opaque takes nothing
    // more -- so where a pane is thick with dots, a disc over pixels that are
    // all covered already is passed over whole, by the tiles of eight it
    // touches, rather than a pixel at a time. On a dense pane at a pixel ratio
    // of two that was most of the painting.
    constexpr float kOpaque = 1.0F - 1.0F / 1024.0F;
    constexpr std::size_t kTile = 8;
    const std::size_t tilesAcross = (w + kTile - 1) / kTile;
    parallelFor(static_cast<long long>(bands), [&](long long band) {
        const std::size_t rowFrom = static_cast<std::size_t>(band) * kBand;
        const std::size_t rowTo = std::min(h, rowFrom + kBand);
        const std::size_t rows = rowTo - rowFrom;
        std::vector<float> ink(4 * w * rows, 0.0F);
        const std::size_t tilesDown = (rows + kTile - 1) / kTile;
        std::vector<std::uint8_t> full(tilesAcross * tilesDown, 0);
        std::vector<std::uint8_t> opaque(tilesAcross * tilesDown, 0);
        for (std::size_t ty = 0; ty < tilesDown; ++ty) {
            for (std::size_t tx = 0; tx < tilesAcross; ++tx) {
                full[ty * tilesAcross + tx] = static_cast<std::uint8_t>(
                    std::min(kTile, w - tx * kTile) * std::min(kTile, rows - ty * kTile));
            }
        }
        for (std::uint32_t m = start[static_cast<std::size_t>(band) + 1];
             m-- > start[static_cast<std::size_t>(band)];) {
            const std::uint32_t i = members[m];
            const Point& c = centres[i];
            const Rgba& colour = colours.size() == 1 ? colours[0] : colours[i];
            const auto alpha = static_cast<float>(std::clamp(colour.alpha, 0.0, 1.0));
            const long long cx = floorOf(c.x());
            const long long cy = floorOf(c.y());
            const int qx =
                std::min(steps - 1, static_cast<int>((c.x() - static_cast<double>(cx)) * steps));
            const int qy =
                std::min(steps - 1, static_cast<int>((c.y() - static_cast<double>(cy)) * steps));
            const std::size_t stamp = static_cast<std::size_t>(qy * steps + qx);
            const float* cover = &stamps[stamp * stampSize];
            const std::int16_t* span = &spans[stamp * static_cast<std::size_t>(side) * 2];
            const long long left = cx - around;
            const long long top = cy - around;
            const long long x0 = std::max<long long>(left, 0);
            const long long x1 =
                std::min<long long>(left + side - 1, static_cast<long long>(w) - 1);
            const long long y0 = std::max<long long>(top, static_cast<long long>(rowFrom));
            const long long y1 =
                std::min<long long>(top + side - 1, static_cast<long long>(rowTo) - 1);
            if (x1 < x0 || y1 < y0) {
                continue;
            }
            bool hidden = true;
            const auto tx0 = static_cast<std::size_t>(x0) / kTile;
            const auto tx1 = static_cast<std::size_t>(x1) / kTile;
            const std::size_t ty0 = (static_cast<std::size_t>(y0) - rowFrom) / kTile;
            const std::size_t ty1 = (static_cast<std::size_t>(y1) - rowFrom) / kTile;
            for (std::size_t ty = ty0; hidden && ty <= ty1; ++ty) {
                for (std::size_t tx = tx0; hidden && tx <= tx1; ++tx) {
                    hidden = opaque[ty * tilesAcross + tx] == full[ty * tilesAcross + tx];
                }
            }
            if (hidden) {
                continue;
            }
            const auto red = static_cast<float>(colour.red);
            const auto green = static_cast<float>(colour.green);
            const auto blue = static_cast<float>(colour.blue);
            for (long long py = y0; py <= y1; ++py) {
                const auto j = static_cast<int>(py - top);
                const long long from = std::max<long long>(left + span[2 * j], x0);
                const long long to = std::min<long long>(left + span[2 * j + 1], x1);
                if (to < from) {
                    continue; // nothing of it in this row, and no pixel to point at
                }
                const std::size_t row = static_cast<std::size_t>(py) - rowFrom;
                const float* covered = cover + j * side - left;
                float* pixel = &ink[4 * (row * w + static_cast<std::size_t>(std::max(from, 0LL)))];
                for (long long px = from; px <= to; ++px, pixel += 4) {
                    if (pixel[3] >= kOpaque) {
                        continue;
                    }
                    const float a = alpha * covered[px] * (1.0F - pixel[3]);
                    pixel[0] += red * a;
                    pixel[1] += green * a;
                    pixel[2] += blue * a;
                    pixel[3] += a;
                    if (pixel[3] >= kOpaque) {
                        ++opaque[(row / kTile) * tilesAcross +
                                 static_cast<std::size_t>(px) / kTile];
                    }
                }
            }
        }
        std::uint8_t* to = out.data() + 4 * w * rowFrom;
        for (std::size_t k = 0; k < ink.size(); ++k) {
            to[k] = static_cast<std::uint8_t>(std::clamp(ink[k], 0.0F, 1.0F) * 255.0F + 0.5F);
        }
    });
}

} // namespace plotcore
