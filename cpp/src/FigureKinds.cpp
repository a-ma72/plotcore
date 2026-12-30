// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

// The kinds that are neither a line nor a scatter: drawn, read, picked and
// fitted.
//
// Each is one question to the source with an answer that is no such line
// (LineSource.hpp), and here each is one function that asks which kind it is,
// rather than a branch in every loop over the lines in Figure.cpp: the loops
// ask whether a line is shaped(), and hand it here. They are members of the
// figure all the same, because what a line is drawn in -- its colour, its
// strength, its width, its own y -- is the figure's, and a path drawn in a
// colour worked out a second way would be a path in another colour.
//
// A path is the first. A line's x never goes back, and that is what lets it be
// folded into columns; a contour goes any way and closes on itself, so it is
// drawn in the order given, as a stroke, and nothing is folded. What it costs
// is a walk of every point a frame, which a contour of a few thousand points
// does not notice, and what keeps the walk's output down is thinning: a point
// within half a device pixel of the last one drawn is not drawn, as the
// stroke through it would not move.
//
// A map is the last, and the one that is not marks at all: 160 by 160 nodes
// is 25 600 tiles, which as boxes would be a host painting 25 600 rectangles a
// frame, so it is an image of the pane's device pixels, each the colour of the
// tile its middle is in, as a dense scatter is an image (gridImage). A tile is
// round its node and meets the next half way between them as the axis places
// them, so a parameter on a logarithmic scale is spaced as its axis spaces it
// and a tile is never a pixel off the node it is read as. It is read as the
// value under the pointer -- egui_plot's map named only where the pointer was
// -- and at the distance a pick reaches, so anything drawn over it that is
// nearer is read instead.

#include "plotcore/Figure.hpp"

#include "FigureLayout.hpp"
#include "plotcore/Palettes.hpp"
#include "plotcore/Projection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace plotcore {
namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

// How far past the pane a path is drawn before it is cut, in pixels: far
// enough that a wide stroke's end lies outside the border it is clipped to,
// and no further, so a path that wanders off the pane is not a stroke out to
// coordinates a host cannot hold.
constexpr double kOverPixels = 8.0;

// How near a map is to a pointer over one of its tiles, in pixels: as far as
// a pick reaches, so that a line, a band or a point drawn over the map and any
// nearer is the one read, and the map is read wherever nothing else is near.
constexpr double kUnderReach = 12.0;

// A hatch's stripes, in pixels: one this wide every this far along a row.
constexpr double kHatchPeriod = 8.0;
constexpr double kHatchWidth = 2.0;

double squared(double value)
{
    return value * value;
}

// The part of the segment from `from` to `to` inside the box from (x0, y0) to
// (x1, y1) (Liang and Barsky), and whether each end had to be cut to it.
struct Cut
{
    Point from;
    Point to;
    bool cutFrom = false;
    bool cutTo = false;
};

std::optional<Cut> clipped(Point from, Point to, double x0, double y0, double x1, double y1)
{
    double t0 = 0.0;
    double t1 = 1.0;
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    // p t <= q, for every edge.
    const auto edge = [&](double p, double q) {
        if (p == 0.0) {
            return q >= 0.0;
        }
        const double r = q / p;
        if (p < 0.0) {
            if (r > t1) {
                return false;
            }
            t0 = std::max(t0, r);
        }
        else {
            if (r < t0) {
                return false;
            }
            t1 = std::min(t1, r);
        }
        return true;
    };
    if (!edge(-dx, from.x() - x0) || !edge(dx, x1 - from.x()) || !edge(-dy, from.y() - y0) ||
        !edge(dy, y1 - from.y())) {
        return std::nullopt;
    }
    // Held to the box again: cut out of a segment many times as long, an end
    // is only as exact as that segment's own ends are.
    const auto at = [&](double t) {
        return Point(std::clamp(from.x() + t * dx, x0, x1), std::clamp(from.y() + t * dy, y0, y1));
    };
    Cut out;
    out.from = at(t0);
    out.to = at(t1);
    out.cutFrom = t0 > 0.0;
    out.cutTo = t1 < 1.0;
    return out;
}

// How far `at` is from the segment from `a` to `b`, squared, and how far along
// it the nearest place is, from 0 at `a` to 1 at `b`.
double toSegment(Point at, Point a, Point b, double& along)
{
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double length = dx * dx + dy * dy;
    along = length > 0.0
                ? std::clamp(((at.x() - a.x()) * dx + (at.y() - a.y()) * dy) / length, 0.0, 1.0)
                : 0.0;
    return squared(at.x() - (a.x() + along * dx)) + squared(at.y() - (a.y() + along * dy));
}

// A triangle strip, as strokeRunInto() emits it, as a list of triangles.
void trianglesOf(const std::vector<Point>& strip, std::vector<Point>& out)
{
    for (std::size_t i = 0; i + 2 < strip.size(); ++i) {
        out.push_back(strip[i]);
        out.push_back(strip[i + 1]);
        out.push_back(strip[i + 2]);
    }
}

// Where a path is on the upright pane of `view`, as runs: broken where a point
// has no place on an axis, cut where it leaves the pane by more than
// kOverPixels, and thinned within `close` pixels. `thinned` says whether any
// point was left out, which is when its markers would mark something else.
void pathOnPane(const PathPoints& path, const AxisMapping& xMap, const AxisMapping& yMap,
                const PlotView& view, double close, std::vector<Point>& points,
                std::vector<PlotRun>& runs, bool& thinned)
{
    const double x0 = -kOverPixels;
    const double y0 = -kOverPixels;
    const double x1 = view.width + kOverPixels;
    const double y1 = view.height + kOverPixels;
    bool open = false;
    // The last point placed, uncut, and the last one thinned away, which a run
    // ends on so that it ends where the path does.
    std::optional<Point> previous;
    std::optional<Point> held;
    const auto begin = [&](Point at) {
        runs.push_back(PlotRun{static_cast<int>(points.size()), 1});
        points.push_back(at);
        open = true;
        held.reset();
    };
    const auto add = [&](Point at, bool keep) {
        const Point& last = points.back();
        if (!keep && squared(at.x() - last.x()) + squared(at.y() - last.y()) < close * close) {
            held = at;
            thinned = true;
            return;
        }
        points.push_back(at);
        ++runs.back().count;
        held.reset();
    };
    const auto end = [&] {
        if (!open) {
            return;
        }
        if (held.has_value()) {
            points.push_back(*held);
            ++runs.back().count;
            held.reset();
        }
        if (runs.back().count < 2) {
            points.resize(points.size() - static_cast<std::size_t>(runs.back().count));
            runs.pop_back();
        }
        open = false;
    };
    const std::size_t count = std::min(path.x.size(), path.y.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (!xMap.draws(path.x[i]) || !yMap.draws(path.y[i])) {
            end();
            previous.reset();
            continue;
        }
        const Point at(xMap.fractionOf(path.x[i]) * view.width,
                       view.height - yMap.fractionOf(path.y[i]) * view.height);
        if (!previous.has_value()) {
            previous = at;
            continue;
        }
        const std::optional<Cut> cut = clipped(*previous, at, x0, y0, x1, y1);
        previous = at;
        if (!cut.has_value()) {
            end();
            continue;
        }
        if (!open || cut->cutFrom) {
            end();
            begin(cut->from);
        }
        add(cut->to, cut->cutTo);
        if (cut->cutTo) {
            end();
        }
    }
    end();
}

// The part of `polygon` inside the box from (x0, y0) to (x1, y1) (Sutherland
// and Hodgman): exact for a convex polygon, and for any other one a host fills
// by the nonzero rule, which an edge run along the box's side does not change.
std::vector<Point> clippedPolygon(std::vector<Point> polygon, double x0, double y0, double x1,
                                  double y1)
{
    const auto clip = [&](auto inside, auto cross) {
        std::vector<Point> out;
        out.reserve(polygon.size() + 4);
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const Point& a = polygon[(i + polygon.size() - 1) % polygon.size()];
            const Point& b = polygon[i];
            if (inside(b)) {
                if (!inside(a)) {
                    out.push_back(cross(a, b));
                }
                out.push_back(b);
            }
            else if (inside(a)) {
                out.push_back(cross(a, b));
            }
        }
        polygon = std::move(out);
    };
    const auto atX = [](double x) {
        return [x](const Point& a, const Point& b) {
            const double t = (x - a.x()) / (b.x() - a.x());
            return Point(x, a.y() + t * (b.y() - a.y()));
        };
    };
    const auto atY = [](double y) {
        return [y](const Point& a, const Point& b) {
            const double t = (y - a.y()) / (b.y() - a.y());
            return Point(a.x() + t * (b.x() - a.x()), y);
        };
    };
    clip([&](const Point& p) { return p.x() >= x0; }, atX(x0));
    clip([&](const Point& p) { return p.x() <= x1; }, atX(x1));
    clip([&](const Point& p) { return p.y() >= y0; }, atY(y0));
    clip([&](const Point& p) { return p.y() <= y1; }, atY(y1));
    return polygon;
}

// A convex polygon as triangles, fanned from its first corner.
void fanInto(const std::vector<Point>& polygon, std::vector<Point>& out)
{
    for (std::size_t i = 1; i + 1 < polygon.size(); ++i) {
        out.push_back(polygon.front());
        out.push_back(polygon[i]);
        out.push_back(polygon[i + 1]);
    }
}

// A band's station on the upright pane: x, and its two curves' y.
struct Placed
{
    double x = 0.0;
    double high = 0.0;
    double low = 0.0;
};

// A band on the upright pane of `view`, as stretches of stations with no break
// in them: a station breaks it where its x or its high curve has no place, or
// its low curve is NaN; a low with no place on a logarithmic y, at or below
// zero, is below the pane.
std::vector<std::vector<Placed>> bandOnPane(const std::vector<BandStation>& stations,
                                            const AxisMapping& xMap, const AxisMapping& yMap,
                                            const PlotView& view)
{
    std::vector<std::vector<Placed>> stretches(1);
    const auto down = [&](double value) {
        return view.height - yMap.fractionOf(value) * view.height;
    };
    for (const BandStation& station : stations) {
        if (!xMap.draws(station.x) || !yMap.draws(station.high) || std::isnan(station.low)) {
            if (!stretches.back().empty()) {
                stretches.emplace_back();
            }
            continue;
        }
        stretches.back().push_back(
            Placed{xMap.fractionOf(station.x) * view.width, down(station.high),
                   yMap.draws(station.low) ? down(station.low) : view.height + kOverPixels});
    }
    if (stretches.back().empty()) {
        stretches.pop_back();
    }
    return stretches;
}

// One bar of a histogram on the upright pane: across from `left` to `right`,
// and from `upper` down to `lower` -- a count and zero, whichever is higher.
struct Bar
{
    double left = 0.0;
    double right = 0.0;
    double upper = 0.0;
    double lower = 0.0;
};

// Adds `at` to a ring, leaving out a point where the last is, and the middle of
// three in a line across or along: a histogram's outline is steps, and a run of
// bars of one height is one edge.
void addCorner(std::vector<Point>& ring, Point at)
{
    if (!ring.empty() && ring.back().x() == at.x() && ring.back().y() == at.y()) {
        return;
    }
    if (ring.size() >= 2) {
        const Point& a = ring[ring.size() - 2];
        const Point& b = ring.back();
        if ((a.x() == b.x() && b.x() == at.x()) || (a.y() == b.y() && b.y() == at.y())) {
            ring.back() = at;
            return;
        }
    }
    ring.push_back(at);
}

// A histogram on the upright pane of `view`: a bar a bin, from its count to
// zero -- or from below the pane, on a logarithmic y, which has no zero -- and
// each stretch of bars with nothing missing as one ring, which is the area and
// whose edge is the outline. Bins narrower than `narrow` pixels are merged into
// one bar from the lowest of them to the highest, so a histogram of a million
// bins is as many bars as the pane has device columns and its tallest bin is
// never lost. Only the bins the pane shows are walked: the edges ascend.
void binsOnPane(const BinCounts& bins, const AxisMapping& xMap, const AxisMapping& yMap,
                const PlotView& view, double narrow, std::vector<Bar>& bars,
                std::vector<std::vector<Point>>& rings, double zero = 0.0)
{
    const double low = -kOverPixels;
    const double right = view.width + kOverPixels;
    const double foot = view.height + kOverPixels;
    const auto down = [&](double value) {
        return std::clamp(view.height - yMap.fractionOf(value) * view.height, low, foot);
    };
    const double base = yMap.draws(zero) ? down(zero) : foot;
    const std::size_t n =
        std::min(bins.counts.size(), bins.edges.empty() ? 0 : bins.edges.size() - 1);
    if (n == 0) {
        return;
    }
    // A bin either side of the window as well: its bar may reach into the
    // margin past the pane's edge.
    const double from = std::min(view.xMin, view.xMax);
    const double to = std::max(view.xMin, view.xMax);
    const auto upper = std::upper_bound(bins.edges.begin(), bins.edges.end(), from);
    const auto past = std::lower_bound(bins.edges.begin(), bins.edges.end(), to);
    const std::size_t first =
        static_cast<std::size_t>(std::max<std::ptrdiff_t>(upper - bins.edges.begin() - 2, 0));
    const std::size_t last = std::min(static_cast<std::size_t>(past - bins.edges.begin()) + 1, n);

    std::vector<Bar> stretch;
    std::optional<Bar> open;
    const auto flush = [&] {
        if (open.has_value()) {
            stretch.push_back(*open);
            open.reset();
        }
    };
    const auto close = [&] {
        flush();
        if (stretch.empty()) {
            return;
        }
        std::vector<Point> ring;
        for (const Bar& bar : stretch) {
            addCorner(ring, Point(bar.left, bar.upper));
            addCorner(ring, Point(bar.right, bar.upper));
        }
        for (auto bar = stretch.rbegin(); bar != stretch.rend(); ++bar) {
            addCorner(ring, Point(bar->right, bar->lower));
            addCorner(ring, Point(bar->left, bar->lower));
        }
        rings.push_back(std::move(ring));
        bars.insert(bars.end(), stretch.begin(), stretch.end());
        stretch.clear();
    };
    for (std::size_t i = first; i < last; ++i) {
        const double count = bins.counts[i];
        if (!yMap.draws(count) || !xMap.draws(bins.edges[i]) || !xMap.draws(bins.edges[i + 1])) {
            close();
            continue;
        }
        const double l = xMap.fractionOf(bins.edges[i]) * view.width;
        const double r = xMap.fractionOf(bins.edges[i + 1]) * view.width;
        if (r <= low || l >= right) {
            close();
            continue;
        }
        const double top = down(count);
        if (open.has_value() && open->right - open->left < narrow) {
            open->right = std::min(r, right);
            open->upper = std::min(open->upper, top);
            open->lower = std::max(open->lower, top);
            continue;
        }
        flush();
        open = Bar{std::max(l, low), std::min(r, right), std::min(top, base), std::max(top, base)};
    }
    close();
}

/// Which node's tile `value` is in along one axis, or -1 for none.
long long tileOf(const GridEdges& edges, double value)
{
    if (edges.edges.size() < 2 || !(value >= edges.edges.front()) ||
        !(value < edges.edges.back())) {
        return -1;
    }
    const auto above = std::upper_bound(edges.edges.begin(), edges.edges.end(), value);
    return static_cast<long long>(above - edges.edges.begin()) - 1 +
           static_cast<long long>(edges.first);
}

/// Four premultiplied bytes of `colour` at `opacity`.
std::array<std::uint8_t, 4> premultiplied(const Rgba& colour, double opacity)
{
    const double alpha = std::clamp(colour.alpha * opacity, 0.0, 1.0);
    const auto byte = [](double value) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
    };
    return {byte(colour.red * alpha), byte(colour.green * alpha), byte(colour.blue * alpha),
            byte(alpha)};
}

/// `over` laid on `under`, both premultiplied.
std::array<std::uint8_t, 4> laidOver(const std::array<std::uint8_t, 4>& over,
                                     const std::array<std::uint8_t, 4>& under)
{
    std::array<std::uint8_t, 4> out{};
    const int keep = 255 - over[3];
    for (std::size_t c = 0; c < 4; ++c) {
        out[c] = static_cast<std::uint8_t>(over[c] + (under[c] * keep + 127) / 255);
    }
    return out;
}

// A map as an image of the pane's device pixels that lie wholly inside it, each
// the colour of the tile its middle is in -- `colourOf` a value, nothing for a
// tile not drawn -- at `opacity`, its masked tiles veiled or hatched; nothing
// where no tile is on the pane. A tile's edge is where a device pixel's middle
// crosses it, so it moves a whole device pixel at a time, and a pixel is one
// tile, never a blend of two: a map is read tile by tile.
//
// Each column of pixels is one tile along the axis across the pane and each
// row one along the axis down it, so the tiles are found once a column and
// once a row, and a pixel is two lookups; a tile's colour is worked out once
// for each run of pixels it covers along a row.
template<typename ColourOf>
std::optional<PaneImage> gridImage(const GridValues& grid, const AxisMapping& xMap,
                                   const AxisMapping& yMap, const PlotView& view,
                                   const PlotView& pane, const PaneRect& area, double ratio,
                                   double opacity, const ColourOf& colourOf)
{
    const std::size_t nx = grid.x.size();
    if (grid.values.size() != nx * grid.y.size()) {
        return std::nullopt;
    }
    const GridEdges xs = gridEdges(grid.x, view.xLog);
    const GridEdges ys = gridEdges(grid.y, view.yLog);
    if (xs.edges.size() < 2 || ys.edges.size() < 2) {
        return std::nullopt;
    }
    const auto c0 = static_cast<long long>(std::ceil(area.x * ratio - 1e-9));
    const auto c1 = static_cast<long long>(std::floor((area.x + area.width) * ratio + 1e-9));
    const auto r0 = static_cast<long long>(std::ceil(area.y * ratio - 1e-9));
    const auto r1 = static_cast<long long>(std::floor((area.y + area.height) * ratio + 1e-9));
    if (c1 <= c0 || r1 <= r0) {
        return std::nullopt;
    }
    // Across the pane is x, or y on a flipped one.
    std::vector<long long> across(static_cast<std::size_t>(c1 - c0));
    std::vector<long long> down(static_cast<std::size_t>(r1 - r0));
    for (std::size_t c = 0; c < across.size(); ++c) {
        const double px = (static_cast<double>(c0) + static_cast<double>(c) + 0.5) / ratio - area.x;
        across[c] = pane.transposed
                        ? tileOf(ys, yMap.valueAt(1.0 - uprightPoint(Point(px, 0.0), pane).y() /
                                                            view.height))
                        : tileOf(xs, xMap.valueAt(px / view.width));
    }
    for (std::size_t r = 0; r < down.size(); ++r) {
        const double py = (static_cast<double>(r0) + static_cast<double>(r) + 0.5) / ratio - area.y;
        down[r] =
            pane.transposed
                ? tileOf(xs, xMap.valueAt(uprightPoint(Point(0.0, py), pane).x() / view.width))
                : tileOf(ys, yMap.valueAt(1.0 - py / view.height));
    }
    const auto inside = [](const std::vector<long long>& tiles, std::size_t& first,
                           std::size_t& last) {
        first = tiles.size();
        last = 0;
        for (std::size_t k = 0; k < tiles.size(); ++k) {
            if (tiles[k] >= 0) {
                first = std::min(first, k);
                last = k;
            }
        }
        return first < tiles.size();
    };
    std::size_t cf = 0;
    std::size_t cl = 0;
    std::size_t rf = 0;
    std::size_t rl = 0;
    if (!inside(across, cf, cl) || !inside(down, rf, rl)) {
        return std::nullopt;
    }
    PaneImage picture;
    picture.width = static_cast<int>(cl - cf + 1);
    picture.height = static_cast<int>(rl - rf + 1);
    picture.at = PaneRect{static_cast<double>(c0 + static_cast<long long>(cf)) / ratio,
                          static_cast<double>(r0 + static_cast<long long>(rf)) / ratio,
                          static_cast<double>(picture.width) / ratio,
                          static_cast<double>(picture.height) / ratio};
    picture.rgba.assign(
        static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height) * 4, 0);

    // A hatch is diagonal stripes from the map's first corner, so that they
    // move with the map rather than lie on the screen while it moves under
    // them.
    const bool masked = !grid.mask.empty() && grid.mask.size() == grid.values.size();
    const std::array<std::uint8_t, 4> veil = premultiplied(grid.maskColour, opacity);
    const long long period = std::max(3LL, std::llround(kHatchPeriod * ratio));
    const long long stripe = std::max(1LL, std::llround(kHatchWidth * ratio));
    Point corner(xMap.fractionOf(xs.edges.front()) * view.width,
                 view.height - yMap.fractionOf(ys.edges.front()) * view.height);
    if (pane.transposed) {
        corner = transposedPoint(corner, pane);
    }
    // Less the whole periods, which a corner far off the pane is many of.
    const auto within = [&](double at) {
        const double left = std::fmod(at * ratio, static_cast<double>(period));
        return std::isfinite(left) ? std::llround(left) : 0LL;
    };
    const long long phase = within(corner.x() + area.x) + within(corner.y() + area.y);

    std::size_t last = grid.values.size();
    std::array<std::uint8_t, 4> plain{};
    std::array<std::uint8_t, 4> veiled{};
    bool marked = false;
    for (std::size_t r = rf; r <= rl; ++r) {
        if (down[r] < 0) {
            continue;
        }
        std::uint8_t* row =
            picture.rgba.data() + (r - rf) * static_cast<std::size_t>(picture.width) * 4;
        for (std::size_t c = cf; c <= cl; ++c) {
            if (across[c] < 0) {
                continue;
            }
            const auto ix = static_cast<std::size_t>(pane.transposed ? down[r] : across[c]);
            const auto iy = static_cast<std::size_t>(pane.transposed ? across[c] : down[r]);
            const std::size_t tile = iy * nx + ix;
            if (tile != last) {
                last = tile;
                const std::optional<Rgba> colour = colourOf(grid.values[tile]);
                plain = colour.has_value() ? premultiplied(*colour, opacity)
                                           : std::array<std::uint8_t, 4>{};
                marked = masked && grid.mask[tile] != 0;
                veiled = laidOver(veil, plain);
            }
            bool over = marked;
            if (over && grid.hatch) {
                const long long along =
                    c0 + static_cast<long long>(c) + r0 + static_cast<long long>(r) - phase;
                over = ((along % period) + period) % period < stripe;
            }
            const std::array<std::uint8_t, 4>& paint = over ? veiled : plain;
            std::copy(paint.begin(), paint.end(), row + (c - cf) * 4);
        }
    }
    return picture;
}

} // namespace

double imageRatio(const PaneRect& area, double ratio)
{
    // Half a gigabyte of them, which is a pane of 16 384 by 8192.
    constexpr double kMostPixels = 134217728.0;
    const double pixels = area.width * area.height * ratio * ratio;
    return pixels > kMostPixels ? ratio * std::sqrt(kMostPixels / pixels) : ratio;
}

GridEdges gridEdges(std::span<const double> nodes, bool logarithmic)
{
    GridEdges out;
    while (logarithmic && out.first < nodes.size() && !(nodes[out.first] > 0.0)) {
        ++out.first;
    }
    const std::size_t n = nodes.size() - out.first;
    if (n == 0) {
        return out;
    }
    const auto place = [&](double value) { return logarithmic ? std::log10(value) : value; };
    const auto value = [&](double at) { return logarithmic ? std::pow(10.0, at) : at; };
    std::vector<double> at(n);
    for (std::size_t i = 0; i < n; ++i) {
        at[i] = place(nodes[out.first + i]);
    }
    const double before = n > 1 ? (at[1] - at[0]) / 2.0 : 0.5;
    const double after = n > 1 ? (at[n - 1] - at[n - 2]) / 2.0 : 0.5;
    out.edges.reserve(n + 1);
    out.edges.push_back(value(at[0] - before));
    for (std::size_t i = 0; i + 1 < n; ++i) {
        out.edges.push_back(value((at[i] + at[i + 1]) / 2.0));
    }
    out.edges.push_back(value(at[n - 1] + after));
    return out;
}

void Figure::drawShape(int position, const PlotView& upright, const PlotView& pane,
                       const LineWindow& window, const Layout& lay, const SceneRequest& request,
                       DrawnLine& out)
{
    const Drawn& drawn = drawn_[static_cast<std::size_t>(position)];
    const int index = drawn.line;
    const int series = source().series(index);
    const auto count = static_cast<int>(drawn_.size());
    const FigureStyle& s = style_;
    const SceneOptions& want = request.geometry;
    const LineSettings own = lineSettings(index);
    const PlotView view = viewOf(upright, window);

    // What every kind has as a line has it: its colour, its strength -- solid
    // on paper, as a line is -- and its width. A map is the ground under the
    // lines rather than one of a bundle of them, whose strength is lines
    // piling up: it is as strong as a line alone, and dims only when another
    // is highlighted.
    const Rgba colour = lineColour(index, position);
    const bool ground = drawn.kind == LineKind::Grid;
    double opacity = settings_.paper
                         ? 1.0
                         : seriesOpacity(series, ground ? 1 : count, settings_.highlighted,
                                         settings_.bundle, settings_.dark);
    double width =
        seriesWidth(series, settings_.highlighted, own.width > 0.0 ? own.width : s.lineWidth);
    if (own.emphasised) {
        opacity = 1.0;
        width = std::max(width, s.accentWidth);
    }
    Rgba ink = colour;
    ink.alpha *= opacity;
    out.line = index;
    out.kind = drawn.kind;
    out.colour = ink;
    out.width = width;
    out.x = Span{view.xMin, view.xMax};
    out.ownX = window.ownX;
    out.y = Span{view.yMin, view.yMax};
    out.yLogarithmic = view.yLog;
    out.own = window.own;
    out.numbered = window.own && window.axis && settings_.frame == FrameKind::Full;
    out.markerRadius = (own.markerSize > 0.0 ? own.markerSize : s.markerSize) / 2.0;
    out.markerShape = own.marker;
    out.markerFilled = own.markerFilled;
    out.markerEdge = markerEdgeFor(out.markerRadius, s.accentWidth);

    const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
    const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
    if (!xMap.usable || !yMap.usable || !(view.width > 0.0) || !(view.height > 0.0)) {
        return;
    }
    const double ratio = std::max(view.pixelRatio, 1.0);
    const PaneRect& a = lay.area;
    // Upright to where it is drawn: turned onto a flipped pane, then moved to
    // the pane's corner.
    const auto onPane = [&](Point at) {
        if (pane.transposed) {
            at = transposedPoint(at, pane);
        }
        return Point(at.x() + a.x, at.y() + a.y);
    };

    std::vector<Point> points;
    std::vector<PlotRun> runs;
    bool thinned = false;
    if (drawn.kind == LineKind::Path) {
        if (const std::optional<PathPoints> path = source().drawPath(index)) {
            std::vector<double> xs(path->x.begin(), path->x.end());
            std::vector<double> ys(path->y.begin(), path->y.end());
            for (double& x : xs) {
                x = mapX(index, x);
            }
            for (double& y : ys) {
                y = mapY(index, y);
            }
            const PathPoints drawnPath{xs, ys};
            pathOnPane(drawnPath, xMap, yMap, view, 0.5 / ratio, points, runs, thinned);
            // A marker marks a point, so only while every point is drawn, and
            // only the ones on the pane.
            if (own.markers.value_or(settings_.markers) && !thinned) {
                const std::size_t n = std::min(xs.size(), ys.size());
                for (std::size_t i = 0; i < n; ++i) {
                    if (!xMap.draws(xs[i]) || !yMap.draws(ys[i])) {
                        continue;
                    }
                    const Point at(xMap.fractionOf(xs[i]) * view.width,
                                   view.height - yMap.fractionOf(ys[i]) * view.height);
                    if (at.x() >= 0.0 && at.x() <= view.width && at.y() >= 0.0 &&
                        at.y() <= view.height) {
                        out.markers.push_back(onPane(at));
                    }
                }
            }
        }
    }
    if (drawn.kind == LineKind::Band) {
        std::optional<ColumnGrid> grid =
            columnGridFor(view.xMin, view.xMax, view.xLog, view.xLogBase, view.width * ratio);
        if (grid.has_value() && !identityX(index)) {
            if (const std::optional<ColumnGrid> data = dataGridOf(index, *grid)) {
                grid = data;
            }
            else {
                const Span dataX = unmapXSpan(index, view.xMin, view.xMax);
                grid = columnGridFor(dataX.low, dataX.high, view.xLog, view.xLogBase,
                                     view.width * ratio);
            }
        }
        std::vector<BandStation> stations =
            grid.has_value() ? source().drawBand(index, *grid) : std::vector<BandStation>{};
        for (BandStation& station : stations) {
            station.x = mapX(index, station.x);
            station.low = mapY(index, station.low);
            station.high = mapY(index, station.high);
            if (std::isfinite(station.mean)) {
                station.mean = mapY(index, station.mean);
            }
            if (station.low > station.high) {
                std::swap(station.low, station.high);
            }
        }
        out.fill = ink;
        out.fill.alpha *= s.bandFill;
        if (want.areas) {
            // Cut to the pane and the margin past it, since a station beyond
            // either end of the columns may be anywhere.
            const double x0 = -kOverPixels;
            const double y0 = -kOverPixels;
            const double x1 = view.width + kOverPixels;
            const double y1 = view.height + kOverPixels;
            for (const std::vector<Placed>& stretch : bandOnPane(stations, xMap, yMap, view)) {
                if (stretch.size() < 2) {
                    continue;
                }
                std::vector<Point> ring;
                ring.reserve(stretch.size() * 2);
                for (const Placed& at : stretch) {
                    ring.emplace_back(at.x, at.high);
                }
                for (auto at = stretch.rbegin(); at != stretch.rend(); ++at) {
                    ring.emplace_back(at->x, at->low);
                }
                ring = clippedPolygon(std::move(ring), x0, y0, x1, y1);
                if (ring.size() >= 3) {
                    std::vector<Point>& placed = out.rings.emplace_back();
                    for (const Point& at : ring) {
                        placed.push_back(onPane(at));
                    }
                    if (want.values) {
                        std::vector<Point>& valued = out.ringValues.emplace_back();
                        for (const Point& at : ring) {
                            valued.emplace_back(xMap.valueAt(at.x() / view.width),
                                                yMap.valueAt(1.0 - at.y() / view.height));
                        }
                    }
                }
                // Between two stations a four-sided piece, which is convex
                // unless the curves cross in it, and two triangles where they
                // do.
                std::vector<Point> triangles;
                for (std::size_t i = 0; i + 1 < stretch.size(); ++i) {
                    const Placed& a = stretch[i];
                    const Placed& b = stretch[i + 1];
                    const double before = a.low - a.high;
                    const double after = b.low - b.high;
                    if (before * after < 0.0) {
                        const double t = before / (before - after);
                        const Point cross(a.x + t * (b.x - a.x), a.high + t * (b.high - a.high));
                        fanInto(clippedPolygon({Point(a.x, a.high), cross, Point(a.x, a.low)}, x0,
                                               y0, x1, y1),
                                triangles);
                        fanInto(clippedPolygon({cross, Point(b.x, b.high), Point(b.x, b.low)}, x0,
                                               y0, x1, y1),
                                triangles);
                        continue;
                    }
                    fanInto(clippedPolygon({Point(a.x, a.high), Point(b.x, b.high),
                                            Point(b.x, b.low), Point(a.x, a.low)},
                                           x0, y0, x1, y1),
                            triangles);
                }
                for (const Point& at : triangles) {
                    out.area.push_back(onPane(at));
                }
            }
        }
        else {
            // A host that fills nothing is handed the two curves, as lines.
            std::vector<double> xs;
            std::vector<double> highs;
            std::vector<double> lows;
            // Broken where either is, as the area is.
            const double nan = std::numeric_limits<double>::quiet_NaN();
            for (const BandStation& station : stations) {
                const bool whole = !std::isnan(station.low) && !std::isnan(station.high);
                xs.push_back(station.x);
                highs.push_back(whole ? station.high : nan);
                lows.push_back(whole ? station.low : nan);
            }
            pathOnPane(PathPoints{xs, highs}, xMap, yMap, view, 0.5 / ratio, points, runs, thinned);
            pathOnPane(PathPoints{xs, lows}, xMap, yMap, view, 0.5 / ratio, points, runs, thinned);
        }
        // An envelope's mean, stroked through it as a line is: an area is
        // painted under every line, so it is over its band.
        if (std::any_of(stations.begin(), stations.end(),
                        [](const BandStation& station) { return std::isfinite(station.mean); })) {
            std::vector<double> xs;
            std::vector<double> means;
            xs.reserve(stations.size());
            means.reserve(stations.size());
            for (const BandStation& station : stations) {
                xs.push_back(station.x);
                means.push_back(station.mean);
            }
            pathOnPane(PathPoints{xs, means}, xMap, yMap, view, 0.5 / ratio, points, runs, thinned);
        }
    }
    if (drawn.kind == LineKind::Bins) {
        if (const std::optional<BinCounts> bins = source().drawBins(index)) {
            std::vector<double> edges(bins->edges.begin(), bins->edges.end());
            std::vector<double> counts(bins->counts.begin(), bins->counts.end());
            for (double& edge : edges) {
                edge = mapX(index, edge);
            }
            for (double& count : counts) {
                count = mapY(index, count);
            }
            if (edges.size() >= 2 && edges.front() > edges.back()) {
                std::reverse(edges.begin(), edges.end());
                std::reverse(counts.begin(), counts.end());
            }
            const BinCounts drawnBins{edges, counts};
            std::vector<Bar> bars;
            std::vector<std::vector<Point>> rings;
            binsOnPane(drawnBins, xMap, yMap, view, 1.0 / ratio, bars, rings, mapY(index, 0.0));
            // Filled at a fraction of the line's strength, which dims and
            // brightens with it.
            out.fill = ink;
            out.fill.alpha *= s.binFill;
            if (want.areas) {
                for (const Bar& bar : bars) {
                    const Point corners[4] = {
                        onPane(Point(bar.left, bar.upper)), onPane(Point(bar.right, bar.upper)),
                        onPane(Point(bar.right, bar.lower)), onPane(Point(bar.left, bar.lower))};
                    for (const int corner : {0, 1, 2, 0, 2, 3}) {
                        out.area.push_back(corners[corner]);
                    }
                }
                for (const std::vector<Point>& ring : rings) {
                    std::vector<Point>& placed = out.rings.emplace_back();
                    for (const Point& at : ring) {
                        placed.push_back(onPane(at));
                    }
                    if (want.values) {
                        std::vector<Point>& valued = out.ringValues.emplace_back();
                        for (const Point& at : ring) {
                            valued.emplace_back(xMap.valueAt(at.x() / view.width),
                                                yMap.valueAt(1.0 - at.y() / view.height));
                        }
                    }
                }
            }
            // The outline: each ring, closed.
            for (const std::vector<Point>& ring : rings) {
                runs.push_back(
                    PlotRun{static_cast<int>(points.size()), static_cast<int>(ring.size() + 1)});
                points.insert(points.end(), ring.begin(), ring.end());
                points.push_back(ring.front());
            }
        }
    }

    if (drawn.kind == LineKind::Grid && want.images) {
        if (const std::optional<GridValues> grid = source().drawGrid(index)) {
            std::vector<double> xs(grid->x.begin(), grid->x.end());
            std::vector<double> ys(grid->y.begin(), grid->y.end());
            for (double& x : xs) {
                x = mapX(index, x);
            }
            for (double& y : ys) {
                y = mapY(index, y);
            }
            std::vector<double> values(grid->values.begin(), grid->values.end());
            if (xs.size() >= 2 && xs.front() > xs.back()) {
                std::reverse(xs.begin(), xs.end());
                for (std::size_t j = 0; j < ys.size(); ++j) {
                    std::reverse(values.begin() + static_cast<std::ptrdiff_t>(j * xs.size()),
                                 values.begin() + static_cast<std::ptrdiff_t>((j + 1) * xs.size()));
                }
            }
            if (ys.size() >= 2 && ys.front() > ys.back()) {
                std::reverse(ys.begin(), ys.end());
                for (std::size_t j = 0; j < ys.size() / 2; ++j) {
                    for (std::size_t i = 0; i < xs.size(); ++i) {
                        std::swap(values[j * xs.size() + i],
                                  values[(ys.size() - 1 - j) * xs.size() + i]);
                    }
                }
            }
            GridValues drawnGrid = *grid;
            drawnGrid.x = xs;
            drawnGrid.y = ys;
            drawnGrid.values = values;
            // Through the colour axis, whose window and map are found once:
            // a value outside it, or none, in colourMissing, or not drawn.
            double low = 0.0;
            double high = 1.0;
            const bool windowed = colourWindow(low, high);
            const AxisMapping colours =
                mappingOver(low, high, settings_.colourLog, settings_.colourLogBase);
            const std::vector<Rgba> stops = colourStops(settings_);
            const std::optional<Rgba> missing = settings_.colourMissing;
            const auto colourOf = [&](double value) -> std::optional<Rgba> {
                if (windowed && colours.usable && colours.draws(value)) {
                    return rampColor(stops, std::clamp(colours.fractionOf(value), 0.0, 1.0));
                }
                return missing;
            };
            out.image = gridImage(drawnGrid, xMap, yMap, view, pane, a, imageRatio(a, ratio),
                                  opacity, colourOf);
        }
    }

    // Dashed as a line is: cut here, upright and before anything is made of the
    // stroke, by length on the pane.
    if (own.dash != Dash::Solid && !points.empty()) {
        const std::vector<unsigned char> cut(points.size(), 1);
        const bool dotted = own.dash == Dash::Dotted;
        dashRuns(points, runs, cut, dotted ? std::max(width, 1.0) : s.dashLength,
                 dotted ? s.dotGap : s.dashGap);
    }
    for (const PlotRun& run : runs) {
        std::vector<Point> stroke;
        std::vector<Point> values;
        stroke.reserve(static_cast<std::size_t>(run.count));
        for (int i = 0; i < run.count; ++i) {
            const Point& at = points[static_cast<std::size_t>(run.first + i)];
            stroke.push_back(onPane(at));
            if (want.values) {
                values.emplace_back(xMap.valueAt(at.x() / view.width),
                                    yMap.valueAt(1.0 - at.y() / view.height));
            }
        }
        if (want.triangles || want.strips) {
            std::vector<Point> strip;
            strokeRunInto(stroke.data(), static_cast<int>(stroke.size()), width,
                          [&](double px, double py) { strip.emplace_back(px, py); });
            if (want.triangles) {
                trianglesOf(strip, out.triangles);
            }
            if (want.strips) {
                out.strips.push_back(std::move(strip));
            }
        }
        if (want.runs) {
            out.runs.push_back(std::move(stroke));
        }
        if (want.values) {
            out.values.push_back(std::move(values));
        }
    }
}

std::optional<Figure::ShapePick> Figure::pickShape(int position, const PlotView& pane, double px,
                                                   double py) const
{
    const Drawn& drawn = drawn_[static_cast<std::size_t>(position)];
    const PlotView view = viewOf(uprightView(pane), windowOf(position));
    const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
    const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
    if (!xMap.usable || !yMap.usable || !(view.width > 0.0) || !(view.height > 0.0)) {
        return std::nullopt;
    }
    Point at(px, py);
    if (pane.transposed) {
        at = uprightPoint(at, pane);
    }
    const auto placed = [&](double x, double y) {
        return Point(xMap.fractionOf(x) * view.width,
                     view.height - yMap.fractionOf(y) * view.height);
    };
    std::optional<ShapePick> best;
    if (drawn.kind == LineKind::Path) {
        // Picked by its segments, which is what is drawn: a pointer on a long
        // straight stretch of a contour is on the contour, however far it is
        // from either end. What is read is the nearer end, a point the path
        // was given.
        const std::optional<PathPoints> path = source().drawPath(drawn.line);
        if (!path.has_value()) {
            return std::nullopt;
        }
        std::vector<double> xs(path->x.begin(), path->x.end());
        std::vector<double> ys(path->y.begin(), path->y.end());
        for (double& x : xs) {
            x = mapX(drawn.line, x);
        }
        for (double& y : ys) {
            y = mapY(drawn.line, y);
        }
        const std::size_t n = std::min(xs.size(), ys.size());
        double nearest = kInfinity;
        std::size_t chosen = n;
        std::optional<Point> previous;
        for (std::size_t i = 0; i < n; ++i) {
            if (!xMap.draws(xs[i]) || !yMap.draws(ys[i])) {
                previous.reset();
                continue;
            }
            const Point here = placed(xs[i], ys[i]);
            double along = 0.0;
            const double distance = previous.has_value()
                                        ? toSegment(at, *previous, here, along)
                                        : squared(at.x() - here.x()) + squared(at.y() - here.y());
            if (distance < nearest) {
                nearest = distance;
                chosen = previous.has_value() && along < 0.5 ? i - 1 : i;
                // The nearer end of a segment whose start was a break is still
                // its start: the element before it is the one placed.
                while (chosen < i && !(xMap.draws(xs[chosen]) && yMap.draws(ys[chosen]))) {
                    ++chosen;
                }
            }
            previous = here;
        }
        if (chosen >= n) {
            return std::nullopt;
        }
        ShapePick pick;
        pick.x = xs[chosen];
        pick.y = ys[chosen];
        const Point on = placeOn(position, pane, pick.x, pick.y);
        pick.px = on.x();
        pick.py = on.y();
        pick.element = static_cast<long long>(chosen);
        pick.distance = std::sqrt(nearest);
        best = pick;
    }
    if (drawn.kind == LineKind::Band) {
        // The station nearest the pointer along x, read as its two curves, and
        // near by the nearer of them: a line drawn over the band is still the
        // one read where it is nearer.
        std::optional<ColumnGrid> grid =
            columnGridFor(view.xMin, view.xMax, view.xLog, view.xLogBase,
                          view.width * std::max(view.pixelRatio, 1.0));
        if (!grid.has_value()) {
            return std::nullopt;
        }
        if (!identityX(drawn.line)) {
            if (const std::optional<ColumnGrid> data = dataGridOf(drawn.line, *grid)) {
                grid = data;
            }
            else {
                const Span dataX = unmapXSpan(drawn.line, view.xMin, view.xMax);
                grid = columnGridFor(dataX.low, dataX.high, view.xLog, view.xLogBase,
                                     view.width * std::max(view.pixelRatio, 1.0));
            }
        }
        if (!grid.has_value()) {
            return std::nullopt;
        }
        std::vector<BandStation> stations = source().drawBand(drawn.line, *grid);
        for (BandStation& station : stations) {
            station.x = mapX(drawn.line, station.x);
            station.low = mapY(drawn.line, station.low);
            station.high = mapY(drawn.line, station.high);
            if (std::isfinite(station.mean)) {
                station.mean = mapY(drawn.line, station.mean);
            }
            if (station.low > station.high) {
                std::swap(station.low, station.high);
            }
        }
        const BandStation* nearest = nullptr;
        double across = kInfinity;
        for (const BandStation& station : stations) {
            if (!xMap.draws(station.x) || !std::isfinite(station.low) ||
                !std::isfinite(station.high)) {
                continue;
            }
            const double dx = std::abs(xMap.fractionOf(station.x) * view.width - at.x());
            if (dx < across) {
                across = dx;
                nearest = &station;
            }
        }
        if (nearest == nullptr) {
            return std::nullopt;
        }
        const auto down = [&](double value) {
            return yMap.draws(value) ? view.height - yMap.fractionOf(value) * view.height
                                     : view.height;
        };
        ShapePick pick;
        pick.x = nearest->x;
        // Its middle as the axis places it.
        pick.y = yMap.valueAt(1.0 - (down(nearest->low) + down(nearest->high)) / 2.0 / view.height);
        const Point on = placeOn(position, pane, pick.x, pick.y);
        pick.px = on.x();
        pick.py = on.y();
        pick.element = nearest->element;
        pick.distance = std::hypot(across, std::min(std::abs(at.y() - down(nearest->high)),
                                                    std::abs(at.y() - down(nearest->low))));
        pick.yRange = Span{nearest->low, nearest->high};
        if (std::isfinite(nearest->mean)) {
            // At its mean, which is drawn, and near by that too.
            pick.mean = nearest->mean;
            pick.y = nearest->mean;
            const Point placed = placeOn(position, pane, pick.x, pick.y);
            pick.px = placed.x();
            pick.py = placed.y();
            pick.distance =
                std::min(pick.distance, std::hypot(across, std::abs(at.y() - down(nearest->mean))));
        }
        best = pick;
    }
    if (drawn.kind == LineKind::Bins) {
        // The bin under the pointer, or the one at the end it is past, read at
        // its top: how far the pointer is from that edge is how near it is,
        // as a line is near by its stroke, so a line drawn over the bars is
        // still the one read where it is nearer.
        const std::optional<BinCounts> bins = source().drawBins(drawn.line);
        const std::size_t n = !bins.has_value() || bins->edges.empty()
                                  ? 0
                                  : std::min(bins->counts.size(), bins->edges.size() - 1);
        if (n == 0) {
            return std::nullopt;
        }
        std::vector<double> edges(bins->edges.begin(), bins->edges.end());
        std::vector<double> counts(bins->counts.begin(), bins->counts.end());
        for (double& edge : edges) {
            edge = mapX(drawn.line, edge);
        }
        for (double& count : counts) {
            count = mapY(drawn.line, count);
        }
        bool reversed = false;
        if (edges.size() >= 2 && edges.front() > edges.back()) {
            std::reverse(edges.begin(), edges.end());
            std::reverse(counts.begin(), counts.end());
            reversed = true;
        }
        const double x = xMap.valueAt(at.x() / view.width);
        const auto above = std::upper_bound(edges.begin(), edges.end(), x);
        const auto i = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
            above - edges.begin() - 1, 0, static_cast<std::ptrdiff_t>(n) - 1));
        const double count = counts[i];
        if (!yMap.draws(count) || !xMap.draws(edges[i]) || !xMap.draws(edges[i + 1])) {
            return std::nullopt;
        }
        const double left = xMap.fractionOf(edges[i]) * view.width;
        const double right = xMap.fractionOf(edges[i + 1]) * view.width;
        const double top = view.height - yMap.fractionOf(count) * view.height;
        const double across = std::max({left - at.x(), 0.0, at.x() - right});
        ShapePick pick;
        // Its middle as the axis places it: on a logarithmic x, the edges'
        // geometric mean.
        pick.x = xMap.valueAt((left + right) / 2.0 / view.width);
        pick.y = count;
        const Point on = placeOn(position, pane, pick.x, pick.y);
        pick.px = on.x();
        pick.py = on.y();
        pick.element = static_cast<long long>(reversed ? n - 1 - i : i);
        pick.distance = std::hypot(across, at.y() - top);
        pick.xRange = Span{edges[i], edges[i + 1]};
        best = pick;
    }
    if (drawn.kind == LineKind::Grid) {
        // The tile under the pointer, read at its node as its value.
        const std::optional<GridValues> grid = source().drawGrid(drawn.line);
        if (!grid.has_value() || grid->values.size() != grid->x.size() * grid->y.size()) {
            return std::nullopt;
        }
        std::vector<double> xs(grid->x.begin(), grid->x.end());
        std::vector<double> ys(grid->y.begin(), grid->y.end());
        for (double& x : xs) {
            x = mapX(drawn.line, x);
        }
        for (double& y : ys) {
            y = mapY(drawn.line, y);
        }
        const bool xRev = xs.size() >= 2 && xs.front() > xs.back();
        const bool yRev = ys.size() >= 2 && ys.front() > ys.back();
        if (xRev) {
            std::reverse(xs.begin(), xs.end());
        }
        if (yRev) {
            std::reverse(ys.begin(), ys.end());
        }
        const long long i = tileOf(gridEdges(xs, view.xLog), xMap.valueAt(at.x() / view.width));
        const long long j =
            tileOf(gridEdges(ys, view.yLog), yMap.valueAt(1.0 - at.y() / view.height));
        if (i < 0 || j < 0) {
            return std::nullopt;
        }
        ShapePick pick;
        pick.x = xs[static_cast<std::size_t>(i)];
        pick.y = ys[static_cast<std::size_t>(j)];
        const Point on = placeOn(position, pane, pick.x, pick.y);
        pick.px = on.x();
        pick.py = on.y();
        const long long oi = xRev ? static_cast<long long>(grid->x.size()) - 1 - i : i;
        const long long oj = yRev ? static_cast<long long>(grid->y.size()) - 1 - j : j;
        pick.element = oj * static_cast<long long>(grid->x.size()) + oi;
        pick.value = grid->values[static_cast<std::size_t>(pick.element)];
        pick.distance = kUnderReach;
        best = pick;
    }
    return best;
}

std::optional<Span> Figure::shapeYWithin(int position, double low, double high) const
{
    const Drawn& drawn = drawn_[static_cast<std::size_t>(position)];
    double least = kInfinity;
    double most = -kInfinity;
    if (drawn.kind == LineKind::Path) {
        if (const std::optional<PathPoints> path = source().drawPath(drawn.line)) {
            const std::size_t n = std::min(path->x.size(), path->y.size());
            for (std::size_t i = 0; i < n; ++i) {
                const double x = mapX(drawn.line, path->x[i]);
                const double y = mapY(drawn.line, path->y[i]);
                if (x >= low && x <= high && std::isfinite(y) && (!settings_.yLog || y > 0.0)) {
                    least = std::min(least, y);
                    most = std::max(most, y);
                }
            }
        }
    }
    if (drawn.kind == LineKind::Band) {
        // Folded over the window at a fine grid of its own: the least of the
        // low curve and the greatest of the high one in it.
        const Span dataX = unmapXSpan(drawn.line, low, high);
        if (const std::optional<ColumnGrid> grid =
                columnGridFor(dataX.low, dataX.high, settings_.xLog, settings_.xLogBase, 1024.0)) {
            for (BandStation station : source().drawBand(drawn.line, *grid)) {
                station.x = mapX(drawn.line, station.x);
                if (!(station.x >= low && station.x <= high)) {
                    continue;
                }
                for (double y : {mapY(drawn.line, station.low), mapY(drawn.line, station.high)}) {
                    if (std::isfinite(y) && (!settings_.yLog || y > 0.0)) {
                        least = std::min(least, y);
                        most = std::max(most, y);
                    }
                }
            }
        }
    }
    if (drawn.kind == LineKind::Bins) {
        if (const std::optional<BinCounts> bins = source().drawBins(drawn.line)) {
            const std::size_t n =
                bins->edges.empty() ? 0 : std::min(bins->counts.size(), bins->edges.size() - 1);
            for (std::size_t i = 0; i < n; ++i) {
                const double y = mapY(drawn.line, bins->counts[i]);
                const double a = mapX(drawn.line, bins->edges[i]);
                const double b = mapX(drawn.line, bins->edges[i + 1]);
                if (std::max(a, b) >= low && std::min(a, b) <= high && std::isfinite(y) &&
                    (!settings_.yLog || y > 0.0)) {
                    least = std::min(least, y);
                    most = std::max(most, y);
                }
            }
            // Its bars rise from zero, drawn where the transform puts it.
            if (!settings_.yLog && most >= least) {
                const double zero = mapY(drawn.line, 0.0);
                least = std::min(least, zero);
                most = std::max(most, zero);
            }
        }
    }
    if (drawn.kind == LineKind::Grid) {
        // Every row's node, wherever a column of tiles is in the window: a map
        // spans its nodes (Plot::setGrid says why).
        if (const std::optional<GridValues> grid = source().drawGrid(drawn.line)) {
            std::vector<double> xs(grid->x.begin(), grid->x.end());
            std::vector<double> ys(grid->y.begin(), grid->y.end());
            for (double& x : xs) {
                x = mapX(drawn.line, x);
            }
            for (double& y : ys) {
                y = mapY(drawn.line, y);
            }
            const GridEdges across = gridEdges(xs, settings_.xLog);
            const GridEdges up = gridEdges(ys, settings_.yLog);
            if (!across.edges.empty() && !up.edges.empty() && across.edges.back() >= low &&
                across.edges.front() <= high) {
                least = ys[up.first];
                most = ys.back();
                if (least > most) {
                    std::swap(least, most);
                }
            }
        }
    }
    if (!(most >= least)) {
        return std::nullopt;
    }
    return Span{least, most};
}

} // namespace plotcore
