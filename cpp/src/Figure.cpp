// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#include "plotcore/Figure.hpp"

#include "FigureLayout.hpp"

#include "Json.hpp"
#include "References.hpp"
#include "plotcore/Format.hpp"
#include "plotcore/Parallel.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Scatter.hpp"
#include "plotcore/TimeBase.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>

// The frame is PlotFrame.qml's, the gestures PlotSurface.qml's; where this
// file lays something out it names the property of the QML it follows. The
// numbers are FigureStyle's, which are Theme's.

namespace plotcore {
namespace {

/// The colours of a line by its values as heights of a pane that shows `low`
/// to `high`, its top at `top`: from the top down, which is from the highest
/// value. Those in the pane, and what the colour is at an edge of it that one
/// beyond is mixed up to, so that a host's gradient is no longer than the pane
/// at any zoom. One with no place on a logarithmic axis is none.
std::vector<Shade> shadesOver(const std::vector<ValueColour>& colours, double low, double high,
                              bool logarithmic, double base, double top, double height)
{
    std::vector<Shade> all;
    all.reserve(colours.size());
    for (auto stop = colours.rbegin(); stop != colours.rend(); ++stop) {
        if (logarithmic && !(stop->value > 0.0)) {
            continue;
        }
        const double at =
            top + (1.0 - fractionOn(stop->value, low, high, logarithmic, base)) * height;
        // Two values a pane cannot tell apart are one height.
        if (std::isfinite(at) && (all.empty() || at > all.back().at)) {
            all.push_back(Shade{at, stop->colour});
        }
    }
    const double bottom = top + height;
    if (all.empty() || (all.front().at >= top && all.back().at <= bottom)) {
        return all;
    }
    std::vector<Shade> out;
    if (all.front().at < top) {
        out.push_back(Shade{top, shadeAt(all, top)});
    }
    for (const Shade& shade : all) {
        if (shade.at >= top && shade.at <= bottom && (out.empty() || shade.at > out.back().at)) {
            out.push_back(shade);
        }
    }
    if (all.back().at > bottom && (out.empty() || bottom > out.back().at)) {
        out.push_back(Shade{bottom, shadeAt(all, bottom)});
    }
    return out;
}

/// A point in every stroke where it passes one of these heights, so that no
/// piece of it goes through a change of colour.
void cutAtShades(std::vector<Point>& points, std::vector<PlotRun>& runs,
                 const std::vector<Shade>& shades)
{
    if (shades.empty()) {
        return;
    }
    std::vector<Point> out;
    out.reserve(points.size());
    for (PlotRun& run : runs) {
        const auto first = static_cast<int>(out.size());
        for (int i = run.first; i < run.first + run.count; ++i) {
            const Point& to = points[static_cast<std::size_t>(i)];
            if (i > run.first) {
                const Point& from = points[static_cast<std::size_t>(i) - 1];
                const double rise = to.y() - from.y();
                const auto below = [](double y, const Shade& shade) { return y < shade.at; };
                const auto above = [](const Shade& shade, double y) { return shade.at < y; };
                const auto begin = std::upper_bound(shades.begin(), shades.end(),
                                                    std::min(from.y(), to.y()), below);
                const auto end = std::lower_bound(shades.begin(), shades.end(),
                                                  std::max(from.y(), to.y()), above);
                const std::ptrdiff_t between = std::max<std::ptrdiff_t>(0, end - begin);
                for (std::ptrdiff_t k = 0; k < between; ++k) {
                    const double y = (begin + (rise > 0.0 ? k : between - 1 - k))->at;
                    if (y != out.back().y()) {
                        out.emplace_back(from.x() + (y - from.y()) / rise * (to.x() - from.x()), y);
                    }
                }
            }
            out.push_back(to);
        }
        run = PlotRun{first, static_cast<int>(out.size()) - first};
    }
    points = std::move(out);
}

/// Bars, two corners each, cut where these heights cross them, each put where
/// `row` has it.
template<typename Row>
std::vector<Point> cutBars(const std::vector<Point>& corners, const std::vector<Shade>& shades,
                           const Row& row)
{
    if (shades.empty()) {
        return corners;
    }
    std::vector<Point> out;
    out.reserve(corners.size());
    for (std::size_t c = 0; c + 1 < corners.size(); c += 2) {
        const Point& a = corners[c];
        const Point& b = corners[c + 1];
        double from = a.y();
        const auto above = [](const Shade& shade, double y) { return shade.at < y; };
        for (auto at = std::lower_bound(shades.begin(), shades.end(), a.y(), above);
             at != shades.end() && at->at < b.y(); ++at) {
            const double y = row(at->at);
            if (y > from && y < b.y()) {
                out.emplace_back(a.x(), from);
                out.emplace_back(b.x(), y);
                from = y;
            }
        }
        out.emplace_back(a.x(), from);
        out.push_back(b);
    }
    return out;
}

constexpr double kInfinity = std::numeric_limits<double>::infinity();

/// What a pane `pixels` device pixels across is read against: down to the
/// quantum, as PaneColumns rounds it, and within what a line may be thinned to.
// Tell it how wide the pane is, in columns.
//
// A bucket is a column: what a line is thinned to is a property of the
// pane it is drawn in and not a constant, and the number used to be a
// constant in both directions -- fewer buckets than pixels on a wide
// screen, which draws an envelope as a hatch of separated teeth instead of
// a band, and more points than anyone can tell apart on a narrow one.
//
// The frame rather than the plot area inside it, which is not a rounding:
// the area's left gutter is measured off the widest y tick label, that
// label is measured off the extent of the data, and the extent moves when
// the resolution does -- a finer bucket can find a more extreme value. So
// a resolution taken from the area is a resolution that decides the gutter
// that decides the resolution, which is exactly the binding loop Qt
// reported the first time this was written that way. The frame's own width
// depends on nothing the plot draws.
//
// It overestimates by the gutters, which is what the renderer's tolerance
// for a few points per column is for -- see kSamplesPerColumn. Quantised
// on the other side, so dragging the window's edge does not re-read the
// file once a pixel.
//
// In *device* pixels, which is the other half of "a bucket is a column".
// A pane is laid out in logical pixels and drawn into a framebuffer with
// devicePixelRatio of them for each one, so thinning to the logical width
// on a HiDPI screen hands the renderer one bucket per two or three
// physical columns -- a band drawn at half or a third of the resolution
// the display has, which is the whole of what oversampling would have
// bought and is free to ask for correctly instead.
//
// Along x, which on a flipped pane is up it: the frame's height, less the
// title's line, which is as independent of what the plot draws as the
// width's gutter is.
int columnsOf(double pixels)
{
    // Bounded before the cast, which has no answer for a pane wider than an int.
    const int columns =
        pixels > 0.0 ? static_cast<int>(std::min(pixels, static_cast<double>(kMaxPoints))) : 0;
    return std::clamp((columns / kColumnQuantum) * kColumnQuantum, kMinPoints / 2, kMaxPoints / 2);
}

const char* gridName(GridMode mode)
{
    switch (mode) {
    case GridMode::None:
        return "none";
    case GridMode::Dense:
        return "dense";
    case GridMode::Custom:
        return "custom";
    case GridMode::Loose:
        break;
    }
    return "loose";
}

GridMode gridOf(const std::string& name)
{
    if (name == "none") {
        return GridMode::None;
    }
    if (name == "dense") {
        return GridMode::Dense;
    }
    if (name == "custom") {
        return GridMode::Custom;
    }
    return GridMode::Loose;
}

const char* cornerName(Corner corner)
{
    switch (corner) {
    case Corner::TopLeft:
        return "top-left";
    case Corner::BottomLeft:
        return "bottom-left";
    case Corner::BottomRight:
        return "bottom-right";
    case Corner::TopRight:
        break;
    }
    return "top-right";
}

/// Where a point of `view`'s pane is along the x axis's own scale.
double axisPositionOf(const Point& point, const PlotView& view, const AxisMapping& xMap)
{
    return xMap.low + point.x() / view.width * (xMap.high - xMap.low);
}

/// Cut `points` and `runs` down to the stroke that goes with `bars`.
///
/// A segment is left out when both its ends are in one stretch of bars, which
/// covers it, and kept otherwise. So a stroke entering a stretch keeps the
/// segment that reaches into it and ends on that segment's far point: an
/// element of a column that is a bar, which therefore has that value. And two
/// stretches with nothing but a stroke's single long segment between them are
/// joined by that segment, because its ends are in different stretches.
void strokeAround(const ColumnGrid& grid, std::span<const unsigned char> dense,
                  const PlotView& view, std::vector<Point>& points, std::vector<PlotRun>& runs)
{
    // Which stretch each column is in, counting from one, or zero for none.
    std::vector<int> stretch(dense.size(), 0);
    int stretches = 0;
    for (std::size_t c = 0; c < dense.size(); ++c) {
        if (dense[c] != 0) {
            stretches += c == 0 || dense[c - 1] == 0 ? 1 : 0;
            stretch[c] = stretches;
        }
    }
    const AxisMapping xMap = xMappingOf(view);
    const auto stretchOf = [&](const Point& point) {
        const long long column = grid.columnAt(axisPositionOf(point, view, xMap));
        return column >= 0 && static_cast<std::size_t>(column) < stretch.size()
                   ? stretch[static_cast<std::size_t>(column)]
                   : 0;
    };
    std::vector<Point> kept;
    std::vector<PlotRun> keptRuns;
    kept.reserve(points.size());
    for (const PlotRun& run : runs) {
        int open = -1;
        int before = 0;
        for (int i = 0; i < run.count; ++i) {
            const Point& point = points[static_cast<std::size_t>(run.first + i)];
            const int here = stretchOf(point);
            const bool covered = i > 0 && here != 0 && here == before;
            if (covered && open >= 0) {
                keptRuns.push_back({open, static_cast<int>(kept.size()) - open});
                open = -1;
            }
            if (!covered && i > 0) {
                if (open < 0) {
                    open = static_cast<int>(kept.size());
                    kept.push_back(points[static_cast<std::size_t>(run.first + i - 1)]);
                }
                kept.push_back(point);
            }
            before = here;
        }
        if (open >= 0) {
            keptRuns.push_back({open, static_cast<int>(kept.size()) - open});
        }
    }
    points = std::move(kept);
    runs = std::move(keptRuns);
}

/// `point`, moved to where the columns of `grid` have it. The bars move a whole
/// device pixel at a time and a stroke left to itself would slide under them,
/// and stand a different fraction of a pixel from them at each step of a pan.
Point onColumns(const Point& point, const ColumnGrid& grid, int margin, const PlotView& view,
                const AxisMapping& xMap, double ratio)
{
    const double column = (axisPositionOf(point, view, xMap) - grid.origin) / grid.perColumn -
                          static_cast<double>(grid.first + margin);
    return {column / ratio, point.y()};
}

Corner cornerOf(const std::string& name)
{
    if (name == "top-left") {
        return Corner::TopLeft;
    }
    if (name == "bottom-left") {
        return Corner::BottomLeft;
    }
    if (name == "bottom-right") {
        return Corner::BottomRight;
    }
    return Corner::TopRight;
}

// What a figure is laid out in is numbers a host hands over, and one of them
// that is not finite -- a size worked out of a window not there yet, a font
// that was not found -- is in every coordinate after it. So each is looked at
// once, where it comes in, and everything past that can take them for numbers.

/// The widest and the tallest figure, in logical pixels.
constexpr double kLargestSide = 32768.0;
/// The most device pixels to a logical one, as a host would ask of a picture.
constexpr double kLargestRatio = 64.0;
/// The largest of a style's measurements and of what a host measures its text
/// to be, and the heaviest stroke and largest marker, in logical pixels.
constexpr double kLargestLength = 1e4;
constexpr double kHeaviest = 1e3;
/// As far as a pointer is from a pane that still takes its gestures.
constexpr double kFarPointer = 1e6;
/// Past this many pixels a mark is not on any pane, and its coordinates stop
/// being ones a host's single precision can hold: Projection.cpp's kFarAway.
constexpr double kFarMark = 1e7;
/// As many ticks as a style can ask an axis for, and rules between two.
constexpr int kMostTicks = 256;

/// `value` between `low` and `high`, or `otherwise` where it is no number.
double within(double value, double low, double high, double otherwise)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
}

/// `value` as an index: whole, or -1 for one that is none.
int indexOf(double value)
{
    return value >= 0.0 && value <= static_cast<double>(std::numeric_limits<int>::max())
               ? static_cast<int>(value)
               : -1;
}

/// Where the pointer is, held to somewhere a gesture can be worked out from.
Point pointerAt(double px, double py)
{
    return {within(px, -kFarPointer, kFarPointer, 0.0), within(py, -kFarPointer, kFarPointer, 0.0)};
}

bool isPlace(double px, double py)
{
    return std::isfinite(px) && std::isfinite(py);
}

FigureStyle usable(FigureStyle style, const FigureStyle& before)
{
    for (const auto member : {&FigureStyle::tickPixels,
                              &FigureStyle::tickMinorPixels,
                              &FigureStyle::titlePixels,
                              &FigureStyle::axisNamePixels,
                              &FigureStyle::legendPixels,
                              &FigureStyle::notePixels,
                              &FigureStyle::gapXS,
                              &FigureStyle::gapS,
                              &FigureStyle::gapM,
                              &FigureStyle::gapL,
                              &FigureStyle::s3,
                              &FigureStyle::s9,
                              &FigureStyle::labelMargin,
                              &FigureStyle::accentWidth,
                              &FigureStyle::ruleWidth,
                              &FigureStyle::tickLength,
                              &FigureStyle::exponentRaise,
                              &FigureStyle::dashLength,
                              &FigureStyle::dashGap,
                              &FigureStyle::dotGap,
                              &FigureStyle::binFill,
                              &FigureStyle::bandFill,
                              &FigureStyle::radius,
                              &FigureStyle::pointerSize,
                              &FigureStyle::tagWidth,
                              &FigureStyle::legendSwatch,
                              &FigureStyle::valueBarWidth,
                              &FigureStyle::legendWidth,
                              &FigureStyle::legendHeight,
                              &FigureStyle::dragDistance}) {
        style.*member = within(style.*member, -kLargestLength, kLargestLength, before.*member);
    }
    style.lineWidth = within(style.lineWidth, 0.0, kHeaviest, before.lineWidth);
    style.markerSize = within(style.markerSize, 0.0, kHeaviest, before.markerSize);
    style.tickTarget = std::clamp(style.tickTarget, 1, kMostTicks);
    style.denseFactor = std::clamp(style.denseFactor, 1, kMostTicks);
    return style;
}

/// A triangle strip, as strokeRunInto() emits it, as a list of triangles.
void trianglesOf(const std::vector<Point>& strip, std::vector<Point>& out)
{
    for (std::size_t i = 0; i + 2 < strip.size(); ++i) {
        out.push_back(strip[i]);
        out.push_back(strip[i + 1]);
        out.push_back(strip[i + 2]);
    }
}

} // namespace

// --- the style ----------------------------------------------------------------

double FigureStyle::pixelsOf(TextRole role) const
{
    switch (role) {
    case TextRole::TickMinor:
        return tickMinorPixels;
    case TextRole::Title:
        return titlePixels;
    case TextRole::AxisName:
        return axisNamePixels;
    case TextRole::Legend:
        return legendPixels;
    case TextRole::Note:
        return notePixels;
    case TextRole::Tick:
        break;
    }
    return tickPixels;
}

TextMeasure FigureStyle::approximateMeasure() const
{
    const FigureStyle style = *this;
    TextMeasure measure;
    measure.width = [style](const std::string& text, TextRole role) {
        return 0.6 * style.pixelsOf(role) * textLength(text);
    };
    measure.height = [style](TextRole role) { return 1.2 * style.pixelsOf(role); };
    return measure;
}

// --- the scene ------------------------------------------------------------------

std::vector<TextItem> Scene::texts() const
{
    std::vector<TextItem> found;
    for (const Mark& mark : over) {
        if (mark.kind == Mark::Kind::Text) {
            found.push_back(mark.text);
        }
    }
    return found;
}

std::vector<Mark> Scene::marks(Mark::Kind kind, bool underLines) const
{
    std::vector<Mark> found;
    for (const Mark& mark : underLines ? under : over) {
        if (mark.kind == kind) {
            found.push_back(mark);
        }
    }
    return found;
}

Figure::Figure()
{
    measure_ = style_.approximateMeasure();
}

Figure::~Figure() = default;
Figure::Figure(Figure&&) noexcept = default;
Figure& Figure::operator=(Figure&&) noexcept = default;

std::uint64_t Figure::linesGeneration() const
{
    // Latched, so that asking twice with nothing between answers the same:
    // what this answer was made of is kept, and only a difference moves it.
    const std::uint64_t lines = source().generation();
    if (lines == 0 || lines != seenSource_ || version_ != seenVersion_) {
        seenSource_ = lines;
        seenVersion_ = version_;
        ++linesGeneration_;
    }
    return linesGeneration_;
}

std::uint64_t Figure::generation() const
{
    const std::uint64_t lines = linesGeneration();
    if (lines != seenLines_ || pointerVersion_ != seenPointer_) {
        seenLines_ = lines;
        seenPointer_ = pointerVersion_;
        ++generation_;
    }
    return generation_;
}

void Figure::ensureLine(int line)
{
    if (line >= 0 && static_cast<std::size_t>(line) >= lines_.size()) {
        lines_.resize(static_cast<std::size_t>(line) + 1);
    }
    if (line >= 0 && static_cast<std::size_t>(line) >= lineStamp_.size()) {
        lineStamp_.resize(static_cast<std::size_t>(line) + 1, 1);
    }
}

void Figure::touchedLine(int line)
{
    if (line < 0) {
        return;
    }
    ensureLine(line);
    ++lineStamp_[static_cast<std::size_t>(line)];
}

std::uint64_t Figure::stampOf(int line) const
{
    std::uint64_t stamp = viewStamp_;
    const std::uint64_t own =
        line >= 0 && static_cast<std::size_t>(line) < lineStamp_.size()
            ? lineStamp_[static_cast<std::size_t>(line)]
            : 1;
    stamp = stamp * 0x9e3779b97f4a7c15ULL + own;
    stamp = stamp * 0x9e3779b97f4a7c15ULL + source().lineGeneration(line);
    stamp = stamp * 0x9e3779b97f4a7c15ULL + source().lineId(line);
    return stamp == 0 ? 1 : stamp;
}

LineSettings Figure::lineSettings(int line) const
{
    if (line < 0 || static_cast<std::size_t>(line) >= lines_.size()) {
        return {};
    }
    return lines_[static_cast<std::size_t>(line)];
}

void Figure::setLineSettings(int line, const LineSettings& settings)
{
    ++version_;
    touchedLine(line);
    if (line < 0) {
        return;
    }
    ensureLine(line);
    LineSettings clean = settings;
    // As far as the wheel scales a line (scaleLine).
    clean.scale = clean.scale > 0.0 ? within(clean.scale, 1e-12, 1e12, 1.0) : 1.0;
    clean.width = within(clean.width, 0.0, kHeaviest, 0.0);
    clean.markerSize = within(clean.markerSize, 0.0, kHeaviest, 0.0);
    clean.shift = within(clean.shift, -kFarthest, kFarthest, 0.0);
    clean.xFactor = within(clean.xFactor, -kFarthest, kFarthest, 1.0);
    if (clean.xFactor == 0.0) {
        clean.xFactor = 1.0;
    }
    clean.xOffset = within(clean.xOffset, -kFarthest, kFarthest, 0.0);
    clean.yFactor = within(clean.yFactor, -kFarthest, kFarthest, 1.0);
    clean.yOffset = within(clean.yOffset, -kFarthest, kFarthest, 0.0);
    for (std::size_t i = 0; i < clean.valueColours.size(); ++i) {
        const double value = clean.valueColours[i].value;
        if (!std::isfinite(value) || (i > 0 && !(value > clean.valueColours[i - 1].value))) {
            clean.valueColours.clear();
            break;
        }
    }
    clean.casingWidth = within(clean.casingWidth, 0.0, kHeaviest, 0.0);
    lines_[static_cast<std::size_t>(line)] = clean;
}

void Figure::setLineTransform(int line, double xFactor, double xOffset, double yFactor,
                              double yOffset)
{
    if (line < 0 || !(xFactor != 0.0) || !std::isfinite(xFactor) || !std::isfinite(xOffset) ||
        !std::isfinite(yFactor) || !std::isfinite(yOffset)) {
        return;
    }
    LineSettings settings = lineSettings(line);
    settings.xFactor = xFactor;
    settings.xOffset = xOffset;
    settings.yFactor = yFactor;
    settings.yOffset = yOffset;
    setLineSettings(line, settings);
}

void Figure::setSettings(const FigureSettings& settings)
{
    touched();
    FigureSettings next = settings;
    if (!usableBase(next.xLogBase)) {
        next.xLogBase = settings_.xLogBase;
    }
    if (!usableBase(next.yLogBase)) {
        next.yLogBase = settings_.yLogBase;
    }
    if (!usableBase(next.colourLogBase)) {
        next.colourLogBase = settings_.colourLogBase;
    }
    for (const auto member : {&FigureSettings::gridStepX, &FigureSettings::gridStepY,
                              &FigureSettings::colourLow, &FigureSettings::colourHigh}) {
        if (!std::isfinite(next.*member)) {
            next.*member = settings_.*member;
        }
    }
    next.colours.from = within(next.colours.from, 0.0, 1.0, settings_.colours.from);
    next.colours.to = within(next.colours.to, 0.0, 1.0, settings_.colours.to);
    const bool reset = next.xLog != settings_.xLog || next.yLog != settings_.yLog ||
                       next.flipped != settings_.flipped ||
                       (next.xLog && next.xLogBase != settings_.xLogBase) ||
                       (next.yLog && next.yLogBase != settings_.yLogBase);
    settings_ = next;
    if (reset) {
        resetView();
    }
}

void Figure::setStyle(const FigureStyle& style)
{
    touched();
    style_ = usable(style, style_);
    if (approximate_) {
        // A measure that needs no font is the style's own, so it follows it.
        measure_ = style_.approximateMeasure();
    }
}

void Figure::setMeasure(TextMeasure measure)
{
    touched();
    // Made whole before the one in force is let go: a host drops what a measure
    // refused calls into, and keeps what the old one does.
    if (!(measure.width && measure.height)) {
        measure_ = style_.approximateMeasure();
        approximate_ = true;
        return;
    }
    // A text a host has no size for has none, rather than one that is no number.
    const auto size = [](double value) { return within(value, 0.0, kLargestLength, 0.0); };
    TextMeasure held;
    held.width = [size, width = std::move(measure.width)](const std::string& text, TextRole role) {
        return size(width(text, role));
    };
    held.height = [size, height = std::move(measure.height)](TextRole role) {
        return size(height(role));
    };
    if (measure.digits) {
        held.digits = [size, digits = std::move(measure.digits)](TextRole role) {
            return size(digits(role));
        };
    }
    measure_ = std::move(held);
    approximate_ = false;
}

void Figure::setSize(double width, double height, double pixelRatio)
{
    // A host hands the size over every frame; only a new one is a change.
    const double w = within(width, 1.0, kLargestSide, 1.0);
    const double h = within(height, 1.0, kLargestSide, 1.0);
    const double r = pixelRatio > 0.0 ? within(pixelRatio, 1e-2, kLargestRatio, 1.0) : 1.0;
    if (w != width_ || h != height_ || r != pixelRatio_) {
        touched();
    }
    width_ = w;
    height_ = h;
    pixelRatio_ = r;
}

void Figure::resetView()
{
    touched();
    camera_.reset();
    axisHolds_.clear();
    // The four values belong to the curve, not to the view.
    // The whole of every line, which is where nothing is heading.
    source().clearFocus();
}

void Figure::setSource(LineSource* source)
{
    touched();
    source_ = source;
    pointMemory_.clear();
    columnMemory_.clear();
    // A drag holds a line by its number, and the numbers are the old source's.
    drag_ = Drag::None;
    banding_ = false;
    dragLine_ = -1;
}

void Figure::setViewRange(double x0, double x1, double y0, double y1)
{
    touched();
    refresh();
    camera_.area = layout().area;
    camera_.setViewRange(x0, x1, y0, y1);
}

void Figure::setXView(double x0, double x1)
{
    touched();
    refresh();
    const Layout lay = layout();
    camera_.area = lay.area;
    // The window as the axis clips it first: y is fitted to what is drawn,
    // not to what was asked for past the end of the lines.
    camera_.setViewRange(x0, x1, camera_.viewMinY(), camera_.viewMaxY());
    const Span common{camera_.viewMinX(), camera_.viewMaxX()};
    LineSource& lines = source();
    lines.setPaneColumns(
        columnsOf((settings_.flipped ? lay.area.height : lay.area.width) * pixelRatio_));
    tellView();

    // What each line on the common window holds between the two: a line's
    // fold of the window, whose every value is an element at an x of its own,
    // and a scatter's tree, by its nodes' boxes. A line on a window of its own
    // is no part of the common y, here as in the fit.
    double yMin = kInfinity;
    double yMax = -kInfinity;
    const auto take = [&](double v) {
        if (std::isfinite(v) && (!settings_.yLog || v > 0.0)) {
            yMin = std::min(yMin, v);
            yMax = std::max(yMax, v);
        }
    };
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        if (!commonLine(static_cast<int>(k))) {
            continue;
        }
        const auto [low, high] = drawn_[k].ownX ? xWindowOf(static_cast<int>(k)) : common;
        const int index = drawn_[k].line;
        const Span dataX = unmapXSpan(index, low, high);
        if (drawn_[k].kind == LineKind::Points) {
            const PointTree* tree = lines.drawPoints(index, settings_.xLog, settings_.yLog);
            double from = 0.0;
            double to = 0.0;
            if (tree != nullptr &&
                yRangeWithin(*tree, pointPosition(dataX.low, settings_.xLog),
                             pointPosition(dataX.high, settings_.xLog), from, to)) {
                take(mapY(index, settings_.yLog ? std::pow(10.0, from) : from));
                take(mapY(index, settings_.yLog ? std::pow(10.0, to) : to));
            }
            continue;
        }
        if (shaped(drawn_[k].kind)) {
            if (const std::optional<Span> found = shapeYWithin(static_cast<int>(k), low, high)) {
                take(found->low);
                take(found->high);
            }
            continue;
        }
        PlotLine line = lines.drawLine(index);
        PlotAxis axis = lines.drawAxis(index);
        TransformCopy copy;
        applyLineTransform(index, line, axis, copy);
        const bool steps = lineSettings(index).steps;
        double before = std::numeric_limits<double>::quiet_NaN();
        for (long long i = 0; i < line.count; ++i) {
            const double x = xOf(line, axis, i);
            if (steps && before < low && x > low) {
                // The value held into the window from the sample before it.
                take(line.values[i - 1]);
            }
            before = x;
            if (x >= low && x <= high) {
                take(line.values[i]);
            }
        }
    }
    if (!(yMax >= yMin)) {
        return;
    }
    const Span y = padded(yMin, yMax, settings_.yLog, settings_.yLogBase);
    camera_.setViewRange(common.low, common.high, y.low, y.high);
}

void Figure::removeLine(int line)
{
    touched();
    if (source_ == nullptr) {
        plot_.removeLine(line);
    }
    if (static_cast<std::size_t>(line) < lines_.size()) {
        lines_.erase(lines_.begin() + line);
    }
    if (static_cast<std::size_t>(line) < lineStamp_.size()) {
        lineStamp_.erase(lineStamp_.begin() + line);
    }
    if (settings_.highlighted == line) {
        settings_.highlighted = -1;
    }
    else if (settings_.highlighted > line) {
        --settings_.highlighted;
    }
    if (settings_.focusLine == line) {
        settings_.focusLine = -1;
    }
    else if (settings_.focusLine > line) {
        --settings_.focusLine;
    }
    if (dragLine_ == line) {
        drag_ = Drag::None;
        banding_ = false;
        dragLine_ = -1;
    }
    else if (dragLine_ > line) {
        --dragLine_;
    }
    // What was marked on the line goes with it.
    std::erase_if(references_, [&](const auto& held) { return held.second.line == line; });
    for (auto& [id, reference] : references_) {
        if (reference.line > line) {
            --reference.line;
        }
    }
    // A selection is kept by the line's number, so those after it move down.
    std::map<int, Chosen> kept;
    for (auto& [number, chosen] : selections_) {
        if (number != line) {
            kept.emplace(number > line ? number - 1 : number, std::move(chosen));
        }
    }
    if (kept.size() != selections_.size()) {
        ++selectionVersion_;
    }
    selections_ = std::move(kept);
    beforeClick_.reset();
    std::map<int, PointMemory> remembered;
    for (auto& [number, memory] : pointMemory_) {
        if (number != line) {
            remembered.emplace(number > line ? number - 1 : number, std::move(memory));
        }
    }
    pointMemory_ = std::move(remembered);
    // What a line's columns last answered goes with the line. Left under its
    // number, a line after the one removed took over its neighbour's answers,
    // and between the bar to enter bars by and the bar to leave them by,
    // those are what it was drawn as: a noisy line next to a smooth one
    // became a stroke the moment the smooth one went.
    std::map<int, ColumnMemory> answered;
    for (auto& [number, memory] : columnMemory_) {
        if (number != line) {
            answered.emplace(number > line ? number - 1 : number, std::move(memory));
        }
    }
    columnMemory_ = std::move(answered);
}

void Figure::clear()
{
    touched();
    plot_.clear();
    lines_.clear();
    lineStamp_.clear();
    heldLines_.reset();
    std::erase_if(references_, [](const auto& held) { return held.second.line >= 0; });
    clearSelection();
    beforeClick_.reset();
    pointMemory_.clear();
    columnMemory_.clear();
    settings_.highlighted = -1;
    settings_.focusLine = -1;
    drag_ = Drag::None;
    banding_ = false;
    dragLine_ = -1;
    camera_.reset();
    axisHolds_.clear();
}

int Figure::positionOf(int line) const
{
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        if (drawn_[k].line == line) {
            return static_cast<int>(k);
        }
    }
    return -1;
}

int Figure::axisKeyOf(int line) const
{
    const LineSettings own = lineSettings(line);
    if (own.axisGroup > 0) {
        return own.axisGroup;
    }
    if (own.ownAxis) {
        return -line - 1;
    }
    return 0;
}

std::vector<int> Figure::linesOnAxis(int group) const
{
    std::vector<int> found;
    for (const Drawn& line : drawn_) {
        const int key = axisKeyOf(line.line);
        if (group == 0 ? key == 0 : lineSettings(line.line).axisGroup == group) {
            found.push_back(line.line);
        }
    }
    return found;
}

bool Figure::commonLine(int position) const
{
    // A line on an axis of its own needs a second line to be beside: the
    // request is kept, so a second line brings the axis back. See H5Scope's CLAUDE.md.
    if (drawn_.size() < 2) {
        return true;
    }
    const LineSettings own = lineSettings(drawn_[static_cast<std::size_t>(position)].line);
    return !(axisKeyOf(drawn_[static_cast<std::size_t>(position)].line) != 0 || settings_.stacked ||
             own.scale != 1.0 || own.shift != 0.0);
}

bool Figure::spansCommon(int position) const
{
    // A moved or scaled line is still a reading on the common axis's units --
    // its window is a share of that axis's whole -- so it stays in the whole.
    // Taking it out would move the whole under it, and the line with it, on
    // the gesture that was meant to hold the value under the pointer still.
    if (drawn_.size() < 2) {
        return true;
    }
    return !(axisKeyOf(drawn_[static_cast<std::size_t>(position)].line) != 0 || settings_.stacked);
}

void Figure::refresh()
{
    const LineSource& lines = source();
    drawn_.clear();
    long long longest = 1;
    const int count = lines.lineCount();
    for (int i = 0; i < count; ++i) {
        if (!lineSettings(i).visible || !lines.ready(i)) {
            continue;
        }
        const long long length = lines.length(i);
        if (length <= 0) {
            continue;
        }
        longest = std::max(longest, length);
        const LineKind kind = lines.kind(i);
        // A line on the colour axis is one value, and runs it as a scatter's
        // values do.
        const bool valued = kind == LineKind::Points || kind == LineKind::Grid;
        LineExtent values = valued ? lines.valueExtent(i) : LineExtent{};
        if (const LineSettings own = lineSettings(i);
            !valued && own.colourByValue && std::isfinite(own.colourValue)) {
            values = LineExtent{true, own.colourValue, own.colourValue, own.colourValue > 0.0,
                                own.colourValue > 0.0 ? own.colourValue : 0.0};
        }
        drawn_.push_back(Drawn{i, lines.extent(i), lines.xExtent(i), lines.xPositiveMinimum(i),
                               kind, values, lineSettings(i).ownXAxis});
    }
    if (drawn_.size() < 2) {
        // As on a y axis of its own, a line needs another to be beside.
        for (Drawn& alone : drawn_) {
            alone.ownX = false;
        }
    }

    double xMin = kInfinity;
    double xMax = -kInfinity;
    double xPositive = 0.0;
    double yMin = kInfinity;
    double yMax = -kInfinity;
    double yPositive = 0.0;
    bool anyCommon = false;
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        const Drawn& line = drawn_[k];
        if (!line.ownX) {
            const double x0 = mapX(line.line, line.x.low);
            const double x1 = mapX(line.line, line.x.high);
            xMin = std::min(xMin, std::min(x0, x1));
            xMax = std::max(xMax, std::max(x0, x1));
            if (line.xPositive > 0.0) {
                const double xp = mapX(line.line, line.xPositive);
                if (xp > 0.0 && (xPositive == 0.0 || xp < xPositive)) {
                    xPositive = xp;
                }
            }
        }
        if (!spansCommon(static_cast<int>(k))) {
            continue;
        }
        const LineExtent& extent = line.extent;
        if (extent.finite) {
            const double a = mapY(line.line, extent.minimum);
            const double b = mapY(line.line, extent.maximum);
            yMin = std::min(yMin, std::min(a, b));
            yMax = std::max(yMax, std::max(a, b));
            anyCommon = true;
        }
        if (extent.positive) {
            const double yp = mapY(line.line, extent.positiveMinimum);
            if (yp > 0.0 && (yPositive == 0.0 || yp < yPositive)) {
                yPositive = yp;
            }
        }
    }
    // What the host asks a fit to take in, folded in as a line's extent is:
    // the values it names, and the references it marks for one.
    std::vector<double> fitXs{settings_.fitXLow, settings_.fitXHigh};
    std::vector<double> fitYs{settings_.fitYLow, settings_.fitYHigh};
    for (const auto& [id, reference] : references_) {
        if (reference.inFit) {
            // One on a line's axes is a y of the common one only while that
            // is the line's as well, and so of x.
            const int position = reference.line >= 0 ? positionOf(reference.line) : -1;
            if (reference.line >= 0 && position < 0) {
                continue;
            }
            std::vector<double> none;
            const bool ownX = position >= 0 && drawn_[static_cast<std::size_t>(position)].ownX;
            referenceExtent(reference, ownX ? none : fitXs,
                            position < 0 || commonLine(position) ? fitYs : none);
        }
    }
    for (const double x : fitXs) {
        if (std::isfinite(x) && (!settings_.xLog || x > 0.0)) {
            xMin = std::min(xMin, x);
            xMax = std::max(xMax, x);
            if (x > 0.0 && (xPositive == 0.0 || x < xPositive)) {
                xPositive = x;
            }
        }
    }
    for (const double y : fitYs) {
        if (std::isfinite(y) && (!settings_.yLog || y > 0.0)) {
            yMin = std::min(yMin, y);
            yMax = std::max(yMax, y);
            anyCommon = true;
            if (y > 0.0 && (yPositive == 0.0 || y < yPositive)) {
                yPositive = y;
            }
        }
    }
    if (!(xMax >= xMin)) {
        xMin = 0.0;
        xMax = 1.0;
    }
    // One x has no span to be an axis over; the unit either side of it is the
    // honest window, as `padded` gives a flat line one.
    const Span wholeX = heldSpan(xMin, xMax, 0.5);
    xMin = wholeX.low;
    xMax = wholeX.high;

    const auto spanOfX = [this] {
        const CameraAxis& x = camera_.x;
        return axisPosition(x.bounds.high, x.logarithmic, x.base) -
               axisPosition(x.bounds.low, x.logarithmic, x.base);
    };
    const double spanBefore = spanOfX();
    camera_.flipped = settings_.flipped;
    camera_.maxZoom = maxZoomFor(longest);
    camera_.asStated = settings_.viewAsStated;
    camera_.x.logarithmic = settings_.xLog;
    camera_.x.base = settings_.xLogBase;
    camera_.x.bounds = xBounds(xMin, xMax, xPositive, settings_.xLog, settings_.xLogBase);
    camera_.x.minimumSpan = std::abs(xMax - xMin) / camera_.maxZoom;
    if (const bool common = anyOnCommonX(); commonX_ != common) {
        // The axis has become a nominal one, or is no longer. The lines on
        // axes of their own show the share of theirs that the window is of the
        // common one, so that is what is kept.
        const double span = spanOfX();
        if (commonX_.has_value() && spanBefore > 0.0 && std::isfinite(span / spanBefore)) {
            camera_.x.view.pan *= span / spanBefore;
        }
        commonX_ = common;
    }

    camera_.y.logarithmic = settings_.yLog;
    camera_.y.base = settings_.yLogBase;
    if (!anyCommon) {
        // No line on the common axis: a nominal one for the gestures to run on,
        // which the frame numbers, names and rules none of.
        camera_.y.bounds = settings_.yLog ? Span{1.0, settings_.yLogBase} : Span{0.0, 1.0};
    }
    else {
        camera_.y.bounds =
            padded(settings_.yLog ? yPositive : yMin, yMax, settings_.yLog, settings_.yLogBase);
    }
    camera_.y.minimumSpan = 0.0;
}

// Where the window on the common axis sits within the whole of it, as
// a fraction from the bottom -- in the axis's own positions, so on a
// logarithmic common axis a zoom into the top decade is a zoom into the
// top of every separate axis too.
static double fractionOfWhole(const CameraAxis& axis, double value)
{
    const double from = axisPosition(axis.bounds.low, axis.logarithmic, axis.base);
    const double to = axisPosition(axis.bounds.high, axis.logarithmic, axis.base);
    if (!(to > from)) {
        return 0.0;
    }
    return (axisPosition(value, axis.logarithmic, axis.base) - from) / (to - from);
}

double Figure::commonFraction(double value) const
{
    return fractionOfWhole(camera_.y, value);
}

bool Figure::anyOnCommonX() const
{
    return drawn_.empty() ||
           std::any_of(drawn_.begin(), drawn_.end(), [](const Drawn& line) { return !line.ownX; });
}

Span Figure::xWindowOf(int position) const
{
    // The axis it would have if it were the only line on the plot, and of
    // that the share the common window is of the common whole.
    const Drawn& line = drawn_[static_cast<std::size_t>(position)];
    const bool log = settings_.xLog;
    const double base = settings_.xLogBase;
    double low = line.x.low;
    double high = line.x.high;
    if (!(high >= low)) {
        low = 0.0;
        high = 1.0;
    }
    const Span held = heldSpan(low, high, 0.5);
    const Span whole = xBounds(held.low, held.high, line.xPositive, log, base);
    const double from = axisPosition(whole.low, log, base);
    const double span = axisPosition(whole.high, log, base) - from;
    Span data{axisValue(from + fractionOfWhole(camera_.x, camera_.viewMinX()) * span, log, base),
              axisValue(from + fractionOfWhole(camera_.x, camera_.viewMaxX()) * span, log, base)};
    // As CameraAxis::window has it: a share too small for the doubles there.
    if (!(data.high > data.low && std::isfinite(data.high - data.low))) {
        data = whole;
    }
    const double a = mapX(line.line, data.low);
    const double b = mapX(line.line, data.high);
    return Span{std::min(a, b), std::max(a, b)};
}

void Figure::tellView()
{
    source().setView(camera_.viewMinX(), camera_.viewMaxX(), settings_.xLog);
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        const int line = drawn_[k].line;
        if (drawn_[k].ownX) {
            const Span window = xWindowOf(static_cast<int>(k));
            const Span data = unmapXSpan(line, window.low, window.high);
            source().setLineView(line, data.low, data.high);
        }
        else if (!identityX(line)) {
            // The source folds in the data's x; the pane shows the drawn x.
            const Span data = unmapXSpan(line, camera_.viewMinX(), camera_.viewMaxX());
            source().setLineView(line, data.low, data.high);
        }
    }
}

void Figure::drawnIn(PlotLine& line, const LineWindow& window)
{
    if (window.own) {
        line.ownY = true;
        line.yMin = window.low;
        line.yMax = window.high;
        line.ownYLog = window.logarithmic;
    }
    if (window.ownX) {
        line.ownX = true;
        line.xMin = window.xLow;
        line.xMax = window.xHigh;
    }
}

Figure::LineWindow Figure::windowOf(int position, bool always) const
{
    LineWindow window;
    const Drawn& drawnLine = drawn_[static_cast<std::size_t>(position)];
    if (drawnLine.ownX) {
        const Span x = xWindowOf(position);
        window.ownX = true;
        window.xLow = x.low;
        window.xHigh = x.high;
    }
    if (!always && commonLine(position)) {
        return window;
    }
    const LineSettings own = lineSettings(drawnLine.line);
    const bool yLog = settings_.yLog;
    const double base = settings_.yLogBase;
    const LineExtent& extent = drawnLine.extent;
    const auto drawn = static_cast<double>(drawn_.size());

    double low = 0.0;
    double high = 1.0;
    if ((own.ownAxis || own.axisGroup > 0) && !settings_.stacked) {
        // The line alone, and linear: the axis it would have if it were the
        // only one on the plot. Lines of one group share the union of their
        // extents, so they are read against the same numbers.
        double minimum = extent.minimum;
        double maximum = extent.maximum;
        bool finite = extent.finite;
        if (own.axisGroup > 0) {
            minimum = kInfinity;
            maximum = -kInfinity;
            finite = false;
            for (const Drawn& other : drawn_) {
                if (lineSettings(other.line).axisGroup != own.axisGroup || !other.extent.finite) {
                    continue;
                }
                minimum = std::min(minimum, other.extent.minimum);
                maximum = std::max(maximum, other.extent.maximum);
                finite = true;
            }
        }
        const Span whole = finite ? padded(minimum, maximum, false, 10.0) : Span{0.0, 1.0};
        window.logarithmic = false;
        low = whole.low;
        high = whole.high;
    }
    else if (settings_.stacked) {
        // Its own extent, on the common scale, in an equal band of the pane:
        // the first line drawn at the top.
        Span whole = Span{0.0, 1.0};
        if (yLog && extent.positive) {
            whole = padded(extent.positiveMinimum, extent.maximum, true, base);
        }
        else if (!yLog && extent.finite) {
            whole = padded(extent.minimum, extent.maximum, false, base);
        }
        else if (yLog) {
            whole = Span{1.0, base};
        }
        window.logarithmic = yLog;
        const double from = axisPosition(whole.low, yLog, base);
        const double to = axisPosition(whole.high, yLog, base);
        const double bandLow = 1.0 - static_cast<double>(position + 1) / drawn;
        const double bandHigh = 1.0 - static_cast<double>(position) / drawn;
        const double span = (to - from) / (bandHigh - bandLow);
        low = axisValue(from - bandLow * span, yLog, base);
        high = axisValue(from - bandLow * span + span, yLog, base);
    }
    else {
        // Moved or scaled on the common axis: a share of the common window,
        // on its scale.
        window.logarithmic = yLog;
        low = camera_.y.bounds.low;
        high = camera_.y.bounds.high;
    }

    const bool log = window.logarithmic;
    window.baseLow = axisPosition(low, log, base);
    window.baseHigh = axisPosition(high, log, base);
    const double centre = (window.baseLow + window.baseHigh) / 2.0;
    const double half = (window.baseHigh - window.baseLow) / 2.0 / own.scale;
    const double homeLow = centre - half + own.shift;
    const double homeSpan = 2.0 * half;
    window.fixed = own.axisFixed;
    double bottom = window.fixed ? 0.0 : commonFraction(camera_.viewMinY());
    double top = window.fixed ? 1.0 : commonFraction(camera_.viewMaxY());
    const int key = axisKeyOf(drawnLine.line);
    if (!window.fixed && key != 0) {
        if (const auto held = axisHolds_.find(key); held != axisHolds_.end() && held->second.held) {
            bottom = held->second.bottom;
            top = held->second.top;
        }
    }
    window.own = true;
    window.axis = own.ownAxis || own.axisGroup > 0 || settings_.stacked;
    window.low = axisValue(homeLow + bottom * homeSpan, log, base);
    window.high = axisValue(homeLow + top * homeSpan, log, base);
    if (!(window.high > window.low) || !std::isfinite(window.high - window.low)) {
        // Shifted or scaled to where the doubles have no window left: where it
        // would be drawn unmoved.
        window.low = low;
        window.high = high;
    }
    return window;
}

// --- the frame ----------------------------------------------------------------

void Figure::setTicks(FigureAxis axis, std::vector<double> values, std::vector<std::string> labels)
{
    touched();
    if (values.size() != labels.size()) {
        throw std::invalid_argument("an axis's ticks need a label each");
    }
    if (std::any_of(values.begin(), values.end(), [](double v) { return !std::isfinite(v); })) {
        throw std::invalid_argument("an axis's ticks are finite");
    }
    auto& named = namedTicks_[axis == FigureAxis::X ? 0 : 1];
    if (values.empty()) {
        named.reset();
        return;
    }
    named = NamedTicks{std::move(values), std::move(labels)};
}

TickSet Figure::ticksOn(FigureAxis axis, double extent, bool up, const TickStyle& style) const
{
    const CameraAxis& camera = axis == FigureAxis::X ? camera_.x : camera_.y;
    const auto& named = namedTicks_[axis == FigureAxis::X ? 0 : 1];
    if (!named && axis == FigureAxis::X && settings_.xClock && !camera.logarithmic) {
        return pointed(clockTicks(camera.viewLow(), camera.viewHigh(), extent, up, style));
    }
    if (!named) {
        return pointed(tickValues(camera.viewLow(), camera.viewHigh(), camera.logarithmic,
                                  camera.base, extent, up, style));
    }
    // The host's, where the view shows them; and only those, so nothing
    // between them is numbered, ruled or subdivided. Logarithmic as the axis
    // is, which is what the crosshair writes its reading by.
    TickSet out;
    out.logarithmic = camera.logarithmic;
    const double low = std::min(camera.viewLow(), camera.viewHigh());
    const double high = std::max(camera.viewLow(), camera.viewHigh());
    const double slack = (high - low) * 1e-9;
    for (std::size_t i = 0; i < named->values.size(); ++i) {
        const double v = named->values[i];
        if (v < low - slack || v > high + slack || (camera.logarithmic && !(v > 0.0))) {
            continue;
        }
        out.values.push_back(v);
        out.ticks.push_back(v);
        TickLabel label;
        label.base = label.text = named->labels[i];
        out.texts.push_back(std::move(label));
    }
    return out;
}

TickSet Figure::ticksBetween(FigureAxis axis, double low, double high, double extent) const
{
    const bool x = axis == FigureAxis::X;
    const bool log = x ? settings_.xLog : settings_.yLog;
    const bool up = x == settings_.flipped;
    const TickStyle style = tickStyle();
    return pointed(x && settings_.xClock && !log
                       ? clockTicks(low, high, extent, up, style)
                       : tickValues(low, high, log, x ? settings_.xLogBase : settings_.yLogBase,
                                    extent, up, style));
}

TickStyle Figure::tickStyle() const
{
    const auto digits = [&](TextRole role) {
        return measure_.digits ? measure_.digits(role) : 0.6 * measure_.height(role);
    };
    TickStyle style;
    style.target = style_.tickTarget;
    style.fontPixels = style_.tickPixels;
    style.denseFactor = style_.denseFactor;
    style.digitHeight = digits(TextRole::Tick);
    style.exponentRise =
        std::max(0.0, style_.exponentRaise + digits(TextRole::TickMinor) - style.digitHeight);
    style.width = [this](const TickLabel& label) { return widthOf(pointed(label)); };
    return style;
}

std::string Figure::pointed(std::string text) const
{
    if (settings_.decimalComma) {
        std::replace(text.begin(), text.end(), '.', ',');
    }
    return text;
}

TickLabel Figure::pointed(TickLabel label) const
{
    return {pointed(std::move(label.base)), pointed(std::move(label.exponent)),
            pointed(std::move(label.text))};
}

TickSet Figure::pointed(TickSet ticks) const
{
    for (TickLabel& label : ticks.texts) {
        label = pointed(std::move(label));
    }
    return ticks;
}

double Figure::widthOf(const TickLabel& label) const
{
    return measure_.width(label.base, TextRole::Tick) +
           (label.exponent.empty() ? 0.0 : measure_.width(label.exponent, TextRole::TickMinor));
}

std::string Figure::textOn(FigureAxis axis, double value, double low, double high) const
{
    const bool x = axis == FigureAxis::X;
    const bool log = x ? settings_.xLog : settings_.yLog;
    return pointed(x && settings_.xClock && !log ? clockLabel(value, low, high)
                                                 : axisLabel(value, low, high, log));
}

Figure::Layout Figure::layout() const
{
    Layout lay;
    const FigureStyle& s = style_;
    const TickStyle ticks = tickStyle();

    // Numbered while any line is a reading on it -- a moved one included,
    // whose window is a share of the common one's units.
    lay.common = drawn_.empty();
    for (std::size_t k = 0; k < drawn_.size() && !lay.common; ++k) {
        lay.common = spansCommon(static_cast<int>(k));
    }
    lay.commonX = anyOnCommonX();
    lay.tickHeight = measure_.height(TextRole::Tick);
    lay.minorHeight = measure_.height(TextRole::TickMinor);
    lay.nameHeight = measure_.height(TextRole::AxisName);
    lay.titleHeight = measure_.height(TextRole::Title);

    const bool flipped = settings_.flipped;
    const bool full = settings_.frame == FrameKind::Full;
    const bool showX = full && settings_.xAxis && lay.commonX;
    const bool showY = full && settings_.yAxis && lay.common;
    lay.leftNumbered = flipped ? showX : showY;
    lay.footNumbered = flipped ? showY : showX;
    lay.leftName = !lay.leftNumbered ? "" : flipped ? settings_.xLabel : settings_.yLabel;
    lay.footName = !lay.footNumbered ? "" : flipped ? settings_.yLabel : settings_.xLabel;
    const bool leftNumbered = lay.leftNumbered;
    const bool footNumbered = lay.footNumbered;
    const std::string& leftName = lay.leftName;
    const std::string& footName = lay.footName;

    // The side axes: every line drawn on a window of its own -- outside the
    // pane, so not in a bare frame.
    const auto count = full ? static_cast<int>(drawn_.size()) : 0;
    const Chrome sideChrome = chromeFor(settings_.dark, settings_.paper);
    for (int k = 0; k < count; ++k) {
        const LineWindow window = windowOf(k);
        if (!window.own || !window.axis) {
            continue;
        }
        const int line = drawn_[static_cast<std::size_t>(k)].line;
        const int key = axisKeyOf(line);
        const bool shared = lineSettings(line).axisGroup > 0;
        if (shared) {
            bool seen = false;
            for (const Layout::Side& side : lay.sides) {
                seen = seen || side.group == lineSettings(line).axisGroup;
            }
            if (seen) {
                continue;
            }
        }
        Layout::Side side;
        side.line = line;
        side.group = shared ? lineSettings(line).axisGroup : 0;
        side.order = lineSettings(line).axisOrder;
        side.window = Span{window.low, window.high};
        side.logarithmic = window.logarithmic;
        side.base = camera_.y.base;
        side.colour = lineColour(line, k);
        const LineSettings own = lineSettings(line);
        side.label = own.axisLabel;
        side.bar = own.valueBar && !own.valueColours.empty() && !flipped;
        side.rule = side.bar ? s.valueBarWidth : s.accentWidth;
        if (shared) {
            for (int other = 0; other < count; ++other) {
                const int otherLine = drawn_[static_cast<std::size_t>(other)].line;
                if (axisKeyOf(otherLine) != key) {
                    continue;
                }
                if (lineColour(otherLine, other) != side.colour) {
                    side.colour = sideChrome.ink;
                }
                if (side.label.empty()) {
                    side.label = lineSettings(otherLine).axisLabel;
                }
            }
        }
        lay.sides.push_back(side);
    }
    for (int k = 0; k < count; ++k) {
        if (!drawn_[static_cast<std::size_t>(k)].ownX) {
            continue;
        }
        const int line = drawn_[static_cast<std::size_t>(k)].line;
        const LineSettings own = lineSettings(line);
        Layout::Side side;
        side.line = line;
        side.ofX = true;
        side.window = xWindowOf(k);
        side.logarithmic = settings_.xLog;
        side.base = settings_.xLogBase;
        side.clock = own.xAxisClock && !settings_.xLog;
        side.colour = lineColour(line, k);
        side.label = own.xAxisLabel;
        side.rule = s.accentWidth;
        lay.sides.push_back(side);
    }
    std::stable_sort(lay.sides.begin(), lay.sides.end(), [](const Layout::Side& a, const Layout::Side& b) {
        if (a.ofX != b.ofX) {
            return !a.ofX && b.ofX;
        }
        if (a.ofX || (a.order == 0 && b.order == 0)) {
            return false;
        }
        const int ao = a.order == 0 ? 1'000'000 : a.order;
        const int bo = b.order == 0 ? 1'000'000 : b.order;
        return ao < bo;
    });
    // One of x is a row under the foot and one of y a column at the left, and
    // the other way round on a flipped pane.
    const auto isRow = [flipped](const Layout::Side& side) { return side.ofX != flipped; };
    const auto ticksOf = [&](const Layout::Side& side, double extent, bool up) {
        return pointed(side.clock ? clockTicks(side.window.low, side.window.high, extent, up, ticks)
                                  : tickValues(side.window.low, side.window.high, side.logarithmic,
                                               side.base, extent, up, ticks));
    };
    // The colours of the lines read against the common axis, each once: lines
    // of one quantity share a map, and two bars alike say nothing more.
    for (int k = 0; k < count && !flipped; ++k) {
        if (const LineWindow window = windowOf(k); window.own && window.axis) {
            continue;
        }
        const int line = drawn_[static_cast<std::size_t>(k)].line;
        const LineSettings own = lineSettings(line);
        const auto same = [&](int other) {
            return lineSettings(other).valueColours == own.valueColours;
        };
        if (own.valueBar && !own.valueColours.empty() &&
            std::none_of(lay.valueBars.begin(), lay.valueBars.end(), same)) {
            lay.valueBars.push_back(line);
        }
    }
    lay.valueBarsWidth = static_cast<double>(lay.valueBars.size()) * (s.valueBarWidth + s.gapXS);

    // PlotFrame.gutterTop, footCommonHeight, sideHeight and gutterBottom --
    // none of which depends on a number up the side, which is what lets the
    // height be settled before the left gutter is.
    // A bare frame is the pane, a border's width short of the figure on the
    // right and at the foot, where the border is drawn outside the pane.
    const double top =
        !full ? 0.0
              : s.gapS + (settings_.title.empty() ? 0.0 : std::ceil(lay.titleHeight) + s.gapS);
    lay.footHeight = !full ? s.ruleWidth
                           : (footNumbered ? std::ceil(lay.tickHeight) + s.gapS : s.gapS) +
                                 (footName.empty() ? 0.0 : std::ceil(lay.nameHeight) + s.gapXS);
    double sideHeight = 0.0;
    {
        const double numbers = s.accentWidth + s.s3 + std::ceil(lay.tickHeight);
        double at = 0.0;
        for (Layout::Side& side : lay.sides) {
            if (!isRow(side)) {
                continue;
            }
            side.at = at;
            side.extent =
                numbers + (side.label.empty() ? 0.0 : s.gapXS + std::ceil(lay.nameHeight));
            sideHeight = std::ceil(side.at + side.extent + s.gapS);
            at += side.extent + s.gapM;
        }
    }
    const double areaHeight = std::max(1.0, height_ - top - lay.footHeight - sideHeight);

    // The numbers up the side, measured up the pane -- PlotFrame.xValuesUp and
    // yValuesUp, which are what keep the left gutter out of a cycle with them.
    // Ruled whether or not they are numbered: the grid is drawn at them.
    if (flipped) {
        if (lay.commonX) {
            lay.xTicks = ticksOn(FigureAxis::X, areaHeight, true, ticks);
        }
    }
    else if (lay.common) {
        lay.yTicks = ticksOn(FigureAxis::Y, areaHeight, true, ticks);
    }
    if (leftNumbered) {
        lay.leftTicks = flipped ? lay.xTicks : lay.yTicks;
    }

    // Each side column, from the outside in: its name, its numbers, a gap, a
    // tick and a rule (PlotFrame.sideColumns).
    double sideWidth = 0.0;
    {
        double at = 0.0;
        for (Layout::Side& side : lay.sides) {
            if (isRow(side)) {
                continue;
            }
            side.ticks = ticksOf(side, areaHeight, true);
            for (const TickLabel& label : side.ticks.texts) {
                side.widest = std::max(side.widest, widthOf(label));
            }
            side.at = at;
            side.extent = (side.label.empty() ? 0.0 : std::ceil(lay.nameHeight) + s.gapXS) +
                          std::ceil(side.widest) + s.gapS + s.s3 + side.rule;
            sideWidth = std::ceil(side.at + side.extent + s.gapM);
            at += side.extent + s.gapM;
        }
    }
    lay.sideWidth = sideWidth;

    double widest = 0.0;
    for (const TickLabel& label : lay.leftTicks.texts) {
        widest = std::max(widest, widthOf(label));
    }
    lay.commonWidth = !full ? 0.0
                      : !leftNumbered
                          ? s.gapS
                          : std::max(s.labelMargin, std::ceil(widest) + s.gapM) +
                                (leftName.empty() ? 0.0 : std::ceil(lay.nameHeight) + s.gapXS);
    lay.commonWidth += lay.valueBarsWidth;
    const double left = sideWidth + lay.commonWidth;
    // The colour bar's column, right of the pane: a gap, the bar, a tick, a
    // gap, its numbers and its name -- or the plain gutter, without a bar.
    double right = full ? s.s9 : s.ruleWidth;
    if (full && settings_.colourBar && colourWindow(lay.colourLow, lay.colourHigh)) {
        lay.colourBar = true;
        lay.colourTicks = pointed(tickValues(lay.colourLow, lay.colourHigh, settings_.colourLog,
                                             settings_.colourLogBase, areaHeight, true, ticks));
        for (const TickLabel& label : lay.colourTicks.texts) {
            lay.colourWidest = std::max(lay.colourWidest, widthOf(label));
        }
        right = std::max(
            right, s.gapM + s.legendSwatch + s.s3 + s.gapS + std::ceil(lay.colourWidest) +
                       (settings_.colourLabel.empty() ? 0.0 : s.gapS + std::ceil(lay.nameHeight)) +
                       s.gapM);
    }
    lay.area = PaneRect{left, top, std::max(1.0, width_ - left - right), areaHeight};

    // The numbers along the foot, measured across it.
    if (flipped) {
        if (lay.common) {
            lay.yTicks = ticksOn(FigureAxis::Y, lay.area.width, false, ticks);
        }
    }
    else if (lay.commonX) {
        lay.xTicks = ticksOn(FigureAxis::X, lay.area.width, false, ticks);
    }
    for (Layout::Side& side : lay.sides) {
        if (isRow(side)) {
            side.ticks = ticksOf(side, lay.area.width, false);
        }
    }
    if (footNumbered) {
        lay.footTicks = flipped ? lay.yTicks : lay.xTicks;
    }
    return lay;
}

PlotView Figure::paneView(const Layout& lay) const
{
    PlotView pane;
    pane.xMin = camera_.viewMinX();
    pane.xMax = camera_.viewMaxX();
    pane.yMin = camera_.viewMinY();
    pane.yMax = camera_.viewMaxY();
    pane.xLog = settings_.xLog;
    pane.yLog = settings_.yLog;
    pane.xLogBase = settings_.xLogBase;
    pane.yLogBase = settings_.yLogBase;
    pane.width = lay.area.width;
    pane.height = lay.area.height;
    pane.pixelRatio = pixelRatio_;
    pane.transposed = settings_.flipped;
    // The vertices are the lines'; a scatter's dots have a budget of their own
    // (kMaxMarkers).
    int strokes = 0;
    for (const Drawn& line : drawn_) {
        strokes += line.kind == LineKind::Line ? 1 : 0;
    }
    pane.maxColumns = maxColumnsFor(strokes);
    return pane;
}

std::string Figure::reason() const
{
    // PlotSurface.logReason: asked of what the axes were offered, not of what
    // they settled on, because both settle on a nominal power.
    if (drawn_.empty()) {
        return {};
    }
    bool commonPositive = false;
    bool anyCommon = false;
    double positiveX = 0.0;
    double highestX = -kInfinity;
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        const Drawn& line = drawn_[k];
        highestX = std::max(highestX, line.x.high);
        if (line.xPositive > 0.0 && (positiveX == 0.0 || line.xPositive < positiveX)) {
            positiveX = line.xPositive;
        }
        if (spansCommon(static_cast<int>(k))) {
            anyCommon = true;
            commonPositive = commonPositive || (line.extent.finite && line.extent.maximum > 0.0);
        }
    }
    if (settings_.yLog && anyCommon && !commonPositive) {
        return "Nothing here is above zero, and a logarithmic y axis has no place to draw a "
               "value that is not.";
    }
    if (settings_.xLog && !(positiveX > 0.0 && highestX > positiveX)) {
        return "No x here is above zero, and a logarithmic x axis has no place to draw a value "
               "that is not.";
    }
    return {};
}

Scene Figure::scene(const SceneRequest& request)
{
    refresh();
    // A picture is laid out at its own size and in its own scope, and leaves
    // the pane's as they were: the figure goes on being the pane's, and the
    // next gesture is measured against the pane and not against the picture.
    struct Held
    {
        Figure& figure;
        double width;
        double height;
        double pixelRatio;
        bool paper;
        PaneRect area;
        ~Held()
        {
            figure.width_ = width;
            figure.height_ = height;
            figure.pixelRatio_ = pixelRatio;
            figure.settings_.paper = paper;
            figure.camera_.area = area;
        }
    };
    Held held{*this, width_, height_, pixelRatio_, settings_.paper, camera_.area};
    if (request.picture) {
        width_ = request.width > 0.0 ? within(request.width, 0.0, kLargestSide, width_) : width_;
        height_ =
            request.height > 0.0 ? within(request.height, 0.0, kLargestSide, height_) : height_;
        pixelRatio_ = request.pixelRatio > 0.0
                          ? within(request.pixelRatio, 1e-2, kLargestRatio, pixelRatio_)
                          : pixelRatio_;
    }
    settings_.paper = settings_.paper || request.paper;
    Scene composed = compose(request);
    if (!request.picture) {
        // The pane's own layout, which the gestures are measured against.
        held.area = camera_.area;
    }
    return composed;
}

const char* drawingName(LineDrawing drawing)
{
    switch (drawing) {
    case LineDrawing::Bars:
        return "bars";
    case LineDrawing::Adaptive:
        return "adaptive";
    case LineDrawing::Stroke:
        break;
    }
    return "stroke";
}

bool drawingOf(const std::string& name, LineDrawing& out)
{
    for (const LineDrawing drawing :
         {LineDrawing::Stroke, LineDrawing::Bars, LineDrawing::Adaptive}) {
        if (name == drawingName(drawing)) {
            out = drawing;
            return true;
        }
    }
    return false;
}

const char* wheelZoomName(WheelZoom zoom)
{
    switch (zoom) {
    case WheelZoom::Control:
        return "control";
    case WheelZoom::Never:
        return "never";
    case WheelZoom::Always:
        break;
    }
    return "always";
}

bool wheelZoomOf(const std::string& name, WheelZoom& out)
{
    for (const WheelZoom zoom : {WheelZoom::Always, WheelZoom::Control, WheelZoom::Never}) {
        if (name == wheelZoomName(zoom)) {
            out = zoom;
            return true;
        }
    }
    return false;
}

const char* zoomModifiersName(ZoomModifiers mode)
{
    return mode == ZoomModifiers::Keycaps ? "keycaps" : "viewer";
}

bool zoomModifiersOf(const std::string& name, ZoomModifiers& out)
{
    for (const ZoomModifiers mode : {ZoomModifiers::Viewer, ZoomModifiers::Keycaps}) {
        if (name == zoomModifiersName(mode)) {
            out = mode;
            return true;
        }
    }
    return false;
}

const char* dashName(Dash dash)
{
    switch (dash) {
    case Dash::Dashed:
        return "dashed";
    case Dash::Dotted:
        return "dotted";
    case Dash::Solid:
        break;
    }
    return "solid";
}

bool dashOf(const std::string& name, Dash& out)
{
    for (const Dash dash : {Dash::Solid, Dash::Dashed, Dash::Dotted}) {
        if (name == dashName(dash)) {
            out = dash;
            return true;
        }
    }
    return false;
}

const char* selectionStyleName(SelectionStyle style)
{
    return style == SelectionStyle::Mark ? "mark" : "dim";
}

bool selectionStyleOf(const std::string& name, SelectionStyle& out)
{
    for (const SelectionStyle style : {SelectionStyle::Dim, SelectionStyle::Mark}) {
        if (name == selectionStyleName(style)) {
            out = style;
            return true;
        }
    }
    return false;
}

const char* doubleClickName(DoubleClick click)
{
    return click == DoubleClick::Empty ? "empty" : "fit";
}

bool doubleClickOf(const std::string& name, DoubleClick& out)
{
    for (const DoubleClick click : {DoubleClick::Fit, DoubleClick::Empty}) {
        if (name == doubleClickName(click)) {
            out = click;
            return true;
        }
    }
    return false;
}

const char* bandButtonName(BandButton button)
{
    return button == BandButton::Left ? "left" : "right";
}

bool bandButtonOf(const std::string& name, BandButton& out)
{
    for (const BandButton button : {BandButton::Right, BandButton::Left}) {
        if (name == bandButtonName(button)) {
            out = button;
            return true;
        }
    }
    return false;
}

const char* frameName(FrameKind frame)
{
    return frame == FrameKind::Bare ? "bare" : "full";
}

bool frameOf(const std::string& name, FrameKind& out)
{
    for (const FrameKind frame : {FrameKind::Full, FrameKind::Bare}) {
        if (name == frameName(frame)) {
            out = frame;
            return true;
        }
    }
    return false;
}

const char* pointDrawingName(PointDrawing drawing)
{
    switch (drawing) {
    case PointDrawing::Markers:
        return "markers";
    case PointDrawing::Image:
        return "image";
    case PointDrawing::Adaptive:
        break;
    }
    return "adaptive";
}

bool pointDrawingOf(const std::string& name, PointDrawing& out)
{
    for (const PointDrawing drawing :
         {PointDrawing::Markers, PointDrawing::Image, PointDrawing::Adaptive}) {
        if (name == pointDrawingName(drawing)) {
            out = drawing;
            return true;
        }
    }
    return false;
}

bool Figure::barsOf(int index, const PlotLine& line, const PlotView& view, LineBars& out) const
{
    const bool adaptive = settings_.drawing == LineDrawing::Adaptive;
    const double ratio = std::max(view.pixelRatio, 1.0);
    const double measured = view.width * ratio;
    // A bar costs what a column of stroke costs, four vertices, but a stroke
    // can be shared out and a bar cannot: at ten thousand lines a line's share
    // is fifty columns, and a bar twenty pixels wide is a block.
    if (view.maxColumns > 0 && std::ceil(measured) > view.maxColumns) {
        return false;
    }
    std::optional<ColumnGrid> grid =
        columnGridFor(view.xMin, view.xMax, view.xLog, view.xLogBase, measured);
    const AxisMapping yMap = yMappingOf(view);
    if (!grid.has_value() || !yMap.usable) {
        return false;
    }

    // A stroke wider than a device column is drawn by widening what each column
    // holds, not by drawing wider bars: a steep stretch would otherwise be one
    // device pixel wide beside a flat stretch of two, and bars that overlapped
    // would blend twice at anything less than full strength.
    //
    // Under two device pixels that widening is a rounding, not a width: 1.5
    // points at a ratio of one became two columns, and a folded peak then
    // looked like a pixel bar simply drawn thicker.
    const double width = std::max(line.width, kMinStrokeWidth);
    const double device = width * ratio;
    const auto reach =
        device < 2.0 ? 1LL : std::max<long long>(std::llround(device), 1);
    const auto ahead = (reach - 1) / 2;
    const auto behind = reach - 1 - ahead;

    // Past the pane either side, by as far as anything drawn in it can depend
    // on. Asked of the pane alone, a line's widening stops at its edge and an
    // adaptive line's stretches are cut by it, and both change as it is panned.
    const ColumnRule rule = columnRuleFor(ratio);
    const int paneColumns = grid->count;
    const int margin = std::max(adaptive ? rule.margin() : 0, static_cast<int>(reach - 1));
    grid->first -= margin;
    grid->count += 2 * margin;
    grid->partial = adaptive;

    const LineSource& lines = source();
    const std::optional<ColumnGrid> foldedOn = dataGridOf(index, *grid);
    if (!foldedOn.has_value()) {
        return false;
    }
    const DrawnColumns folded = lines.drawColumns(index, *foldedOn);
    if (folded.lows == nullptr || folded.highs == nullptr || folded.count != grid->count) {
        return false;
    }
    std::vector<double> mappedLows;
    std::vector<double> mappedHighs;
    const double* lows = folded.lows;
    const double* highs = folded.highs;
    if (!identityY(index)) {
        const auto columns = static_cast<std::size_t>(folded.count);
        mappedLows.assign(folded.lows, folded.lows + columns);
        mappedHighs.assign(folded.highs, folded.highs + columns);
        const bool flip = lineSettings(index).yFactor < 0.0;
        for (std::size_t c = 0; c < columns; ++c) {
            const double low = mapY(index, mappedLows[c]);
            const double high = mapY(index, mappedHighs[c]);
            mappedLows[c] = flip ? high : low;
            mappedHighs[c] = flip ? low : high;
        }
        lows = mappedLows.data();
        highs = mappedHighs.data();
    }

    // Where each column's extremes are, down the pane, or NaN for no bar. On a
    // logarithmic axis a value at or below zero has no place, and a column's
    // smallest may be one with values above it that a fold does not name; the
    // bar is then only what the fold can place, its largest, rather than a
    // bar down to the edge of the pane that nothing in the data reaches.
    const auto columns = static_cast<std::size_t>(folded.count);
    const double nothing = std::numeric_limits<double>::quiet_NaN();
    const double h = view.height;
    std::vector<double> tops(columns, nothing);
    std::vector<double> bottoms(columns, nothing);
    for (std::size_t c = 0; c < columns; ++c) {
        const double high = highs[c];
        if (!yMap.draws(high)) {
            continue;
        }
        const double low = yMap.draws(lows[c]) ? lows[c] : high;
        tops[c] = h - yMap.fractionOf(high) * h;
        bottoms[c] = h - yMap.fractionOf(low) * h;
    }

    out.grid = *grid;
    out.margin = margin;
    if (adaptive) {
        std::vector<unsigned char> prior;
        if (const auto held = columnMemory_.find(index); held != columnMemory_.end()) {
            carriedColumns(held->second.grid, held->second.filled, *grid, prior);
        }
        const std::span<const unsigned char> kinds(folded.kinds,
                                                   folded.kinds != nullptr ? columns : 0);
        const std::span<const long long> samples(folded.counts,
                                                 folded.counts != nullptr ? columns : 0);
        std::vector<unsigned char> filled;
        filledColumns(tops, bottoms, kinds, prior, width, filled, samples);
        denseStretches(filled, kinds, rule, out.dense);
        if (out.remember) {
            out.memory = ColumnMemory{*grid, std::move(filled)};
        }
    }
    else {
        out.dense.assign(columns, 1);
    }

    const double half = width / 2.0;
    out.corners.reserve(2 * static_cast<std::size_t>(paneColumns));
    for (int c = 0; c < paneColumns; ++c) {
        double top = std::numeric_limits<double>::infinity();
        double bottom = -top;
        const auto at = static_cast<long long>(c) + margin;
        const auto first = static_cast<std::size_t>(std::max<long long>(at - behind, 0));
        const auto last =
            static_cast<std::size_t>(std::min(at + ahead, static_cast<long long>(columns) - 1));
        for (std::size_t k = first; k <= last; ++k) {
            if (out.dense[k] != 0 && (std::isfinite(tops[k]) || std::isfinite(bottoms[k]))) {
                top = std::min(top, tops[k]);
                bottom = std::max(bottom, bottoms[k]);
            }
        }
        // ...and a flat stretch is as thick as a stroke, half of it either side.
        top -= half;
        bottom += half;
        // Infinite on a logarithmic axis at a value too small to place, and off
        // the pane whenever the window has been zoomed past it. The host clips
        // to the pane, and it need only be handed what the clip leaves.
        if (!(bottom > 0.0) || !(top < h)) {
            continue;
        }
        out.corners.emplace_back(static_cast<double>(c) / ratio, std::max(top, -half));
        out.corners.emplace_back(static_cast<double>(c + 1) / ratio, std::min(bottom, h + half));
    }
    return true;
}

// --- scatters ---------------------------------------------------------------------

std::vector<Rgba> colourStops(const FigureSettings& settings)
{
    std::vector<Rgba> stops = settings.colourStops;
    if (stops.empty()) {
        stops = ramp(settings.colourMap).value_or(ramp("viridis").value_or(std::vector<Rgba>{}));
    }
    if (settings.colourReversed) {
        std::reverse(stops.begin(), stops.end());
    }
    return stops;
}

namespace {

/// `each(k)` for every `k` below `count`, spread over the pool in pieces: what a
/// frame works out of every point it draws -- where it is and what colour --
/// is half a million logarithms on a dense pane on logarithmic axes, and on
/// one thread that was most of the frame.
template<typename Each>
void eachOf(std::size_t count, Each&& each)
{
    constexpr std::size_t kPiece = 16384;
    if (count <= kPiece) {
        for (std::size_t k = 0; k < count; ++k) {
            each(k);
        }
        return;
    }
    parallelFor(static_cast<long long>((count + kPiece - 1) / kPiece), [&](long long piece) {
        const std::size_t from = static_cast<std::size_t>(piece) * kPiece;
        const std::size_t to = std::min(count, from + kPiece);
        for (std::size_t k = from; k < to; ++k) {
            each(k);
        }
    });
}

/// Bits set in a selection's words.
long long bitsIn(const std::vector<std::uint64_t>& bits)
{
    long long count = 0;
    for (const std::uint64_t word : bits) {
        count += std::popcount(word);
    }
    return count;
}

} // namespace

bool Figure::colourWindow(double& low, double& high) const
{
    // Run over the values of every drawn scatter and line coloured by them, as
    // the y axis runs over every line's extent -- or over the window chosen.
    bool any = false;
    double least = kInfinity;
    double most = -kInfinity;
    double positive = 0.0;
    for (const Drawn& line : drawn_) {
        if (!line.values.finite) {
            continue;
        }
        any = true;
        least = std::min(least, line.values.minimum);
        most = std::max(most, line.values.maximum);
        if (line.values.positive && (positive == 0.0 || line.values.positiveMinimum < positive)) {
            positive = line.values.positiveMinimum;
        }
    }
    if (!any) {
        return false;
    }
    const bool log = settings_.colourLog;
    const double base = settings_.colourLogBase;
    if (settings_.colourHigh > settings_.colourLow && (!log || settings_.colourLow > 0.0)) {
        low = settings_.colourLow;
        high = settings_.colourHigh;
        return true;
    }
    if (log) {
        if (!(positive > 0.0)) {
            // Nothing above zero: one empty power of the base, as an axis has.
            low = 1.0;
            high = base;
            return true;
        }
        least = positive;
    }
    if (!(most > least)) {
        // One value is no span to run a map over: the unit either side of it,
        // or half a power of the base either side on a logarithmic axis.
        low = log ? least / std::sqrt(base) : least - 0.5;
        high = log ? most * std::sqrt(base) : most + 0.5;
        return true;
    }
    low = least;
    high = most;
    return true;
}

Rgba Figure::valueColour(double value) const
{
    double low = 0.0;
    double high = 1.0;
    if (colourWindow(low, high)) {
        const AxisMapping map =
            mappingOver(low, high, settings_.colourLog, settings_.colourLogBase);
        if (map.usable && map.draws(value)) {
            return rampColor(colourStops(settings_), std::clamp(map.fractionOf(value), 0.0, 1.0));
        }
    }
    return settings_.colourMissing.value_or(chromeFor(settings_.dark, settings_.paper).faint);
}

Rgba Figure::lineColour(int line, int position) const
{
    const LineSettings own = lineSettings(line);
    if (own.colourByValue) {
        return valueColour(own.colourValue);
    }
    return seriesColor(settings_.colours, source().series(line), position,
                       static_cast<int>(drawn_.size()), settings_.paper, settings_.dark,
                       own.colour);
}

Marker Figure::markerOf(int line, int series) const
{
    // A highlighted scatter's dots are wider by what a highlighted line's
    // stroke is wider by: the same affordance, said in the scatter's terms.
    const FigureStyle& s = style_;
    const LineSettings own = lineSettings(line);
    Marker marker;
    marker.shape = own.marker;
    marker.filled = own.markerFilled;
    marker.radius = (own.markerSize > 0.0 ? own.markerSize : s.markerSize) / 2.0 +
                    (seriesWidth(series, settings_.highlighted, s.lineWidth) - s.lineWidth) / 2.0;
    marker.edge = markerEdgeFor(marker.radius, s.accentWidth);
    return marker;
}

PlotView Figure::viewOf(const PlotView& upright, const LineWindow& window) const
{
    PlotView view = upright;
    if (window.own) {
        view.yMin = window.low;
        view.yMax = window.high;
        view.yLog = window.logarithmic;
    }
    if (window.ownX) {
        view.xMin = window.xLow;
        view.xMax = window.xHigh;
    }
    return view;
}

const PointSelection* Figure::selectionOf(int line, const PointTree& tree)
{
    const auto found = selections_.find(line);
    if (found == selections_.end() || found->second.count == 0) {
        return nullptr;
    }
    Chosen& chosen = found->second;
    if (chosen.stale || chosen.onTree.generation != tree.generation) {
        chosen.onTree = selectionOn(tree, chosen.bits);
        chosen.stale = false;
    }
    return &chosen.onTree;
}

void Figure::drawScatter(int position, const PlotView& upright, const PlotView& pane,
                         const LineWindow& window, const Layout& lay, const SceneRequest& request,
                         DrawnLine& out)
{
    const auto count = static_cast<int>(drawn_.size());
    const int index = drawn_[static_cast<std::size_t>(position)].line;
    const int series = source().series(index);
    const FigureStyle& s = style_;
    const SceneOptions& want = request.geometry;
    const PlotView view = viewOf(upright, window);
    const Rgba colour = lineColour(index, position);
    // At part strength a scatter shows where its points are and not how many:
    // a cell draws its last point, and what is under it is not composited
    // through. Showing how many is a colouring of its own -- by density --
    // which is not this one.
    const double opacity =
        settings_.paper || lineSettings(index).emphasised
            ? 1.0
            : seriesOpacity(series, count, settings_.highlighted, settings_.bundle, settings_.dark);
    Rgba ink = colour;
    ink.alpha *= opacity;
    out.line = index;
    out.kind = LineKind::Points;
    out.colour = ink;
    out.width = seriesWidth(series, settings_.highlighted, s.lineWidth);
    const Marker marker = markerOf(index, series);
    out.markerRadius = marker.radius;
    out.markerShape = marker.shape;
    out.markerFilled = marker.filled;
    out.markerEdge = marker.edge;
    out.x = Span{view.xMin, view.xMax};
    out.ownX = window.ownX;
    out.y = Span{view.yMin, view.yMax};
    out.yLogarithmic = view.yLog;
    out.own = window.own;
    out.numbered = window.own && window.axis && settings_.frame == FrameKind::Full;

    const PointTree* tree = source().drawPoints(index, view.xLog, view.yLog);
    // The tree's logarithms are decimal whatever the axes are numbered in: a
    // base cancels out of where anything is drawn (Scatter.hpp).
    const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
    const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
    if (tree == nullptr || tree->empty() || !xMap.usable || !yMap.usable) {
        return;
    }
    const double ratio = std::max(view.pixelRatio, 1.0);
    const std::optional<ColumnGrid> columns =
        columnGridFor(view.xMin, view.xMax, view.xLog, 10.0, view.width * ratio);
    const std::optional<ColumnGrid> rows =
        columnGridFor(view.yMin, view.yMax, view.yLog, 10.0, view.height * ratio);
    if (!columns.has_value() || !rows.has_value()) {
        return;
    }
    // The window, widened by as far as a dot reaches past its centre and a
    // cell more, so a dot standing just off the pane draws its edge on it.
    const double reach = marker.reach() * ratio + 1.0;
    PointFrame frame;
    frame.cellX = columns->perColumn;
    frame.cellY = rows->perColumn;
    frame.xLow = xMap.low - reach * frame.cellX;
    frame.xHigh = xMap.high + reach * frame.cellX;
    frame.yLow = yMap.low - reach * frame.cellY;
    frame.yHigh = yMap.high + reach * frame.cellY;
    const bool moved = !identityX(index) || !identityY(index);
    if (moved) {
        // The tree is in the data's units; the pane shows the drawn ones.
        const auto dataPos = [&](double display, bool logarithmic, bool alongX) {
            const double value = logarithmic ? std::pow(10.0, display) : display;
            const double data = alongX ? unmapX(index, value) : unmapY(index, value);
            return pointPosition(data, logarithmic);
        };
        const double x0 = dataPos(frame.xLow, view.xLog, true);
        const double x1 = dataPos(frame.xHigh, view.xLog, true);
        const double y0 = dataPos(frame.yLow, view.yLog, false);
        const double y1 = dataPos(frame.yHigh, view.yLog, false);
        frame.xLow = std::min(x0, x1);
        frame.xHigh = std::max(x0, x1);
        frame.yLow = std::min(y0, y1);
        frame.yHigh = std::max(y0, y1);
        if (!view.xLog) {
            frame.cellX = columns->perColumn / std::abs(lineSettings(index).xFactor);
        }
        if (!view.yLog && lineSettings(index).yFactor != 0.0) {
            frame.cellY = rows->perColumn / std::abs(lineSettings(index).yFactor);
        }
    }
    const PointSelection* chosen = selectionOf(index, *tree);
    std::vector<std::uint32_t> slots;
    PointWalk walked;
    // The pane's frames remember what they knew whole, for the next pan; a
    // picture's grid is its own, and neither takes from them nor leaves them.
    // A transformed scatter's cells are not the pane's, so nothing is kept.
    drawnPoints(*tree, chosen, frame, pointScratch_, slots, &walked,
                request.picture || moved ? nullptr : &pointMemory_[index], selectionVersion_);
    pointsWalked_.nodes += walked.nodes;
    pointsWalked_.points += walked.points;
    pointsWalked_.candidates += walked.candidates;
    pointsWalked_.drawn += walked.drawn;

    // Each point's colour: its own, or its value through the colour axis, or
    // the scatter's -- at the scatter's strength, and at the strength a line
    // that is not highlighted is drawn at when it is not selected and
    // something of the scatter is.
    const bool own = !tree->rgba.empty();
    const bool valued = !own && !tree->values.empty();
    // Under the marking style a selection takes nothing from what is not in
    // it: its squares say it instead.
    const bool dims = chosen != nullptr && settings_.selectionStyle == SelectionStyle::Dim;
    const bool varied = own || valued || dims;
    if (own || valued) {
        inked_.push_back(index);
    }
    std::vector<Rgba> colours;
    if (varied) {
        const Chrome chrome = chromeFor(settings_.dark, settings_.paper);
        double low = 0.0;
        double high = 1.0;
        const bool axis = valued && colourWindow(low, high);
        const AxisMapping cMap =
            mappingOver(low, high, settings_.colourLog, settings_.colourLogBase);
        const std::vector<Rgba> stops = valued ? colourStops(settings_) : std::vector<Rgba>{};
        const double dimmed = seriesOpacity(0, 2, 1, false, settings_.dark && !settings_.paper);
        colours.resize(slots.size());
        eachOf(slots.size(), [&](std::size_t k) {
            const std::uint32_t slot = slots[k];
            Rgba c = colour;
            if (own) {
                const std::uint8_t* rgba = &tree->rgba[4 * std::size_t{slot}];
                c = Rgba::of(rgba[0] / 255.0, rgba[1] / 255.0, rgba[2] / 255.0, rgba[3] / 255.0);
            }
            else if (valued) {
                const double value = tree->values[slot];
                c = axis && cMap.usable && cMap.draws(value)
                        ? rampColor(stops, std::clamp(cMap.fractionOf(value), 0.0, 1.0))
                        : settings_.colourMissing.value_or(chrome.faint);
            }
            c.alpha *= opacity;
            if (dims && !chosen->has(slot)) {
                c.alpha *= dimmed;
            }
            colours[k] = c;
        });
    }

    // Where each is, on the pane: placed upright, as everything is, and turned
    // onto a flipped pane after.
    std::vector<Point> centres(slots.size());
    eachOf(slots.size(), [&](std::size_t k) {
        const std::uint32_t slot = slots[k];
        Point at(xMap.fractionOf(mapX(index, tree->x[slot])) * view.width,
                 view.height - yMap.fractionOf(mapY(index, tree->y[slot])) * view.height);
        if (pane.transposed) {
            at = transposedPoint(at, pane);
        }
        centres[k] = Point(at.x() + lay.area.x, at.y() + lay.area.y);
    });

    // The labelled points drawn on the pane, as markers or in the image: which
    // of them is labelled is worked out with every scatter's (compose).
    if (const std::vector<std::string>* labels = source().pointLabels(index);
        labels != nullptr && settings_.pointLabels) {
        const PaneRect& a = lay.area;
        for (std::size_t k = 0; k < slots.size(); ++k) {
            const std::uint32_t element = tree->element[slots[k]];
            const Point c = centres[k];
            if (element < labels->size() && !(*labels)[element].empty() && c.x() >= a.x &&
                c.x() <= a.x + a.width && c.y() >= a.y && c.y() <= a.y + a.height) {
                labelled_.push_back({index, element, c, marker.reach()});
            }
        }
    }

    // The selection as squares, one round each selected point drawn: the walk
    // draws a selected point last in its cell, so every cell that holds one
    // shows one, and there are never more than the pane has cells. One square
    // a square's width of pane, so a selected crowd is a field of squares and
    // not a smear of edges over each other.
    if (chosen != nullptr && chosen->count > 0 &&
        settings_.selectionStyle == SelectionStyle::Mark) {
        const double half = marker.reach() + 3.5;
        std::set<std::pair<long long, long long>> taken;
        for (std::size_t k = 0; k < slots.size(); ++k) {
            if (!chosen->has(slots[k])) {
                continue;
            }
            const Point c = centres[k];
            const std::pair<long long, long long> cell{
                static_cast<long long>(std::floor(c.x() / (2.0 * half))),
                static_cast<long long>(std::floor(c.y() / (2.0 * half)))};
            if (!taken.insert(cell).second) {
                continue;
            }
            selectionMarks_.push_back({c, half});
            if (static_cast<int>(selectionMarks_.size()) >= kMaxMarkers) {
                break;
            }
        }
    }

    const int scatters =
        static_cast<int>(std::count_if(drawn_.begin(), drawn_.end(), [](const Drawn& line) {
            return line.kind == LineKind::Points;
        }));
    const bool image =
        want.images && (settings_.pointDrawing == PointDrawing::Image ||
                        (settings_.pointDrawing == PointDrawing::Adaptive &&
                         static_cast<long long>(slots.size()) > maxMarkersFor(scatters)));
    if (!image) {
        out.markers = std::move(centres);
        out.markerColours = std::move(colours);
        out.markerElements.reserve(slots.size());
        for (const std::uint32_t slot : slots) {
            out.markerElements.push_back(tree->element[slot]);
        }
        if (want.values) {
            out.markerValues.reserve(slots.size());
            for (const std::uint32_t slot : slots) {
                out.markerValues.emplace_back(mapX(index, tree->x[slot]),
                                              mapY(index, tree->y[slot]));
            }
        }
        return;
    }

    // An image of as much of the pane as the dots reach, its corners on device
    // pixels, the dots painted into it in the order they are drawn.
    const PaneRect& a = lay.area;
    const double fine = imageRatio(a, ratio);
    const double dot = marker.reach() + 1.0 / fine;
    double left = a.x + a.width;
    double top = a.y + a.height;
    double right = a.x;
    double bottom = a.y;
    for (const Point& c : centres) {
        left = std::min(left, c.x() - dot);
        right = std::max(right, c.x() + dot);
        top = std::min(top, c.y() - dot);
        bottom = std::max(bottom, c.y() + dot);
    }
    const double x0 = std::floor(std::max(left, a.x) * fine);
    const double x1 = std::ceil(std::min(right, a.x + a.width) * fine);
    const double y0 = std::floor(std::max(top, a.y) * fine);
    const double y1 = std::ceil(std::min(bottom, a.y + a.height) * fine);
    if (!(x1 > x0) || !(y1 > y0)) {
        return;
    }
    PaneImage picture;
    picture.width = static_cast<int>(x1 - x0);
    picture.height = static_cast<int>(y1 - y0);
    picture.at = PaneRect{x0 / fine, y0 / fine, (x1 - x0) / fine, (y1 - y0) / fine};
    for (Point& c : centres) {
        c = Point(c.x() * fine - x0, c.y() * fine - y0);
    }
    if (colours.empty()) {
        colours.push_back(ink);
    }
    Marker device = marker;
    device.radius *= fine;
    device.edge *= fine;
    paintMarkers(centres, colours, device, picture.width, picture.height, picture.rgba);
    out.image = std::move(picture);
}

Point Figure::placeOn(int position, const PlotView& pane, double x, double y) const
{
    const PlotView view = viewOf(uprightView(pane), windowOf(position));
    const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
    const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
    Point at(xMap.fractionOf(x) * view.width, view.height - yMap.fractionOf(y) * view.height);
    return pane.transposed ? transposedPoint(at, pane) : at;
}

std::optional<PointPick> Figure::pickAt(int position, const PlotView& pane, double px, double py,
                                        double reach, const PointTree** treeOut)
{
    const int index = drawn_[static_cast<std::size_t>(position)].line;
    const PlotView view = viewOf(uprightView(pane), windowOf(position));
    const PointTree* tree = source().drawPoints(index, view.xLog, view.yLog);
    if (treeOut != nullptr) {
        *treeOut = tree;
    }
    const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
    const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
    if (tree == nullptr || tree->empty() || !xMap.usable || !yMap.usable || !(view.width > 0.0) ||
        !(view.height > 0.0)) {
        return std::nullopt;
    }
    Point at(px, py);
    if (pane.transposed) {
        at = uprightPoint(at, pane);
    }
    const double spanX = xMap.high - xMap.low;
    const double spanY = yMap.high - yMap.low;
    const double x = xMap.low + at.x() / view.width * spanX;
    const double y = yMap.low + (1.0 - at.y() / view.height) * spanY;
    PointFrame window;
    window.xLow = xMap.low;
    window.xHigh = xMap.high;
    window.yLow = yMap.low;
    window.yHigh = yMap.high;
    double pickX = x;
    double pickY = y;
    double perX = view.width / spanX;
    double perY = view.height / spanY;
    if (!identityX(index) || !identityY(index)) {
        const double displayX = view.xLog ? std::pow(10.0, x) : x;
        const double displayY = view.yLog ? std::pow(10.0, y) : y;
        pickX = pointPosition(unmapX(index, displayX), view.xLog);
        pickY = pointPosition(unmapY(index, displayY), view.yLog);
        const double x0 = pointPosition(
            unmapX(index, view.xLog ? std::pow(10.0, xMap.low) : xMap.low), view.xLog);
        const double x1 = pointPosition(
            unmapX(index, view.xLog ? std::pow(10.0, xMap.high) : xMap.high), view.xLog);
        const double y0 = pointPosition(
            unmapY(index, view.yLog ? std::pow(10.0, yMap.low) : yMap.low), view.yLog);
        const double y1 = pointPosition(
            unmapY(index, view.yLog ? std::pow(10.0, yMap.high) : yMap.high), view.yLog);
        window.xLow = std::min(x0, x1);
        window.xHigh = std::max(x0, x1);
        window.yLow = std::min(y0, y1);
        window.yHigh = std::max(y0, y1);
        if (window.xHigh > window.xLow) {
            perX = view.width / (window.xHigh - window.xLow);
        }
        if (window.yHigh > window.yLow) {
            perY = view.height / (window.yHigh - window.yLow);
        }
    }
    return pickPoint(*tree, selectionOf(index, *tree), pickX, pickY, perX, perY,
                     markerOf(index, source().series(index)).reach(), reach, &window);
}

std::vector<long long> Figure::selection(int line) const
{
    std::vector<long long> out;
    const auto found = selections_.find(line);
    if (found == selections_.end()) {
        return out;
    }
    const std::vector<std::uint64_t>& bits = found->second.bits;
    out.reserve(static_cast<std::size_t>(found->second.count));
    for (std::size_t word = 0; word < bits.size(); ++word) {
        std::uint64_t held = bits[word];
        while (held != 0) {
            const int bit = std::countr_zero(held);
            out.push_back(static_cast<long long>(word * 64 + static_cast<std::size_t>(bit)));
            held &= held - 1;
        }
    }
    return out;
}

long long Figure::selectionCount(int line) const
{
    const auto found = selections_.find(line);
    return found == selections_.end() ? 0 : found->second.count;
}

void Figure::setSelection(int line, std::span<const long long> elements)
{
    touched();
    if (line < 0) {
        return;
    }
    const long long length = line < source().lineCount() && source().kind(line) == LineKind::Points
                                 ? source().length(line)
                                 : 0;
    Chosen chosen;
    chosen.bits.assign(static_cast<std::size_t>((length + 63) / 64), 0);
    for (const long long element : elements) {
        if (element >= 0 && element < length) {
            chosen.bits[static_cast<std::size_t>(element >> 6)] |= std::uint64_t{1}
                                                                   << (element & 63);
        }
    }
    chosen.count = bitsIn(chosen.bits);
    if (chosen.count > 0) {
        selections_[line] = std::move(chosen);
    }
    else {
        selections_.erase(line);
    }
    ++selectionVersion_;
}

void Figure::clearSelection()
{
    touched();
    if (!selections_.empty()) {
        selections_.clear();
        ++selectionVersion_;
    }
}

bool Figure::selectable(std::size_t position) const
{
    const Drawn& line = drawn_[position];
    return line.kind == LineKind::Points && lineSettings(line.line).pickable;
}

bool Figure::anySelectable() const
{
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        if (selectable(k)) {
            return true;
        }
    }
    return false;
}

void Figure::selectClick(double px, double py, bool toggle)
{
    if (!anySelectable()) {
        return; // a click on a plot of lines selects nothing, and clears nothing
    }
    const std::optional<Picked> picked = pointAt(px, py, 12.0, true);
    beforeClick_ = selections_;
    if (!picked.has_value()) {
        if (!toggle) {
            clearSelection();
        }
        return;
    }
    if (!toggle) {
        selections_.clear();
    }
    Chosen& chosen = selections_[picked->line];
    const long long length = source().length(picked->line);
    chosen.bits.resize(static_cast<std::size_t>((length + 63) / 64), 0);
    const auto word = static_cast<std::size_t>(picked->element >> 6);
    const std::uint64_t bit = std::uint64_t{1} << (picked->element & 63);
    if (toggle) {
        chosen.bits[word] ^= bit;
    }
    else {
        chosen.bits[word] |= bit;
    }
    chosen.count = bitsIn(chosen.bits);
    chosen.stale = true;
    if (chosen.count == 0) {
        selections_.erase(picked->line);
    }
    ++selectionVersion_;
}

std::vector<std::pair<int, std::vector<std::uint64_t>>> Figure::bandPoints(Point from, Point to)
{
    // The band as the zoom takes it: clamped to the pane, in its pixels.
    std::vector<std::pair<int, std::vector<std::uint64_t>>> held;
    const PaneRect& a = camera_.area;
    const auto paneX = [&](double x) { return std::clamp(x - a.x, 0.0, a.width); };
    const auto paneY = [&](double y) { return std::clamp(y - a.y, 0.0, a.height); };
    const Layout lay = layout();
    const PlotView pane = paneView(lay);
    for (std::size_t k = 0; k < drawn_.size(); ++k) {
        if (!selectable(k)) {
            continue;
        }
        const int index = drawn_[k].line;
        const PlotView view = viewOf(uprightView(pane), windowOf(static_cast<int>(k)));
        const PointTree* tree = source().drawPoints(index, view.xLog, view.yLog);
        const AxisMapping xMap = mappingOver(view.xMin, view.xMax, view.xLog, 10.0);
        const AxisMapping yMap = mappingOver(view.yMin, view.yMax, view.yLog, 10.0);
        if (tree == nullptr || tree->empty() || !xMap.usable || !yMap.usable) {
            continue;
        }
        Point p(paneX(from.x()), paneY(from.y()));
        Point q(paneX(to.x()), paneY(to.y()));
        if (pane.transposed) {
            p = uprightPoint(p, pane);
            q = uprightPoint(q, pane);
        }
        const auto alongX = [&](double x) {
            return xMap.low + x / view.width * (xMap.high - xMap.low);
        };
        const auto upY = [&](double y) {
            return yMap.low + (1.0 - y / view.height) * (yMap.high - yMap.low);
        };
        std::vector<std::uint64_t> bits(static_cast<std::size_t>((tree->size() + 63) / 64), 0);
        double x0 = alongX(p.x());
        double x1 = alongX(q.x());
        double y0 = upY(p.y());
        double y1 = upY(q.y());
        if (!identityX(index) || !identityY(index)) {
            const auto dataPos = [&](double display, bool logarithmic, bool along) {
                const double value = logarithmic ? std::pow(10.0, display) : display;
                return pointPosition(along ? unmapX(index, value) : unmapY(index, value),
                                     logarithmic);
            };
            x0 = dataPos(alongX(p.x()), view.xLog, true);
            x1 = dataPos(alongX(q.x()), view.xLog, true);
            y0 = dataPos(upY(p.y()), view.yLog, false);
            y1 = dataPos(upY(q.y()), view.yLog, false);
        }
        if (pointsInside(*tree, x0, x1, y0, y1, bits) > 0) {
            held.emplace_back(index, std::move(bits));
        }
    }
    return held;
}

void Figure::selectBand(Point from, Point to, bool adding)
{
    std::vector<std::pair<int, std::vector<std::uint64_t>>> held = bandPoints(from, to);
    if (!adding) {
        selections_.clear();
    }
    for (auto& [index, bits] : held) {
        Chosen& chosen = selections_[index];
        chosen.bits.resize(std::max(chosen.bits.size(), bits.size()), 0);
        for (std::size_t i = 0; i < bits.size(); ++i) {
            chosen.bits[i] |= bits[i];
        }
        chosen.count = bitsIn(chosen.bits);
        chosen.stale = true;
        if (chosen.count == 0) {
            selections_.erase(index);
        }
    }
    ++selectionVersion_;
}

int Figure::addReference(const Reference& reference)
{
    touched();
    const int id = nextReference_++;
    references_.emplace_back(id, reference);
    return id;
}

// Numbered as they come and never again, so they stand in the order of their
// numbers: a host that adds ten thousand and sets six things of each does not
// look through half of them sixty thousand times.
std::vector<std::pair<int, Reference>>::iterator Figure::referenceOf(int id)
{
    const auto found =
        std::lower_bound(references_.begin(), references_.end(), id,
                         [](const auto& held, int wanted) { return held.first < wanted; });
    return found != references_.end() && found->first == id ? found : references_.end();
}

bool Figure::setReference(int id, const Reference& reference)
{
    touched();
    const auto found = referenceOf(id);
    if (found == references_.end()) {
        return false;
    }
    found->second = reference;
    return true;
}

std::optional<Reference> Figure::reference(int id) const
{
    auto& self = const_cast<Figure&>(*this);
    const auto found = self.referenceOf(id);
    return found != self.references_.end() ? std::optional<Reference>(found->second) : std::nullopt;
}

bool Figure::removeReference(int id)
{
    touched();
    const auto found = referenceOf(id);
    if (found == references_.end()) {
        return false;
    }
    references_.erase(found);
    return true;
}

void Figure::clearReferences()
{
    touched();
    references_.clear();
}

std::vector<int> Figure::referenceIds() const
{
    std::vector<int> ids;
    ids.reserve(references_.size());
    for (const auto& [id, reference] : references_) {
        ids.push_back(id);
    }
    return ids;
}

std::optional<ReferenceFrame> Figure::referenceFrame(const Reference& reference,
                                                     const PaneRect& area, Rgba ink) const
{
    const CameraAxis& cx = camera_.x;
    const CameraAxis& cy = camera_.y;
    const FigureStyle& s = style_;
    ReferenceFrame frame;
    frame.area = area;
    frame.x = {cx.viewLow(), cx.viewHigh(), cx.logarithmic, cx.base};
    frame.y = {cy.viewLow(), cy.viewHigh(), cy.logarithmic, cy.base};
    if (reference.line >= 0) {
        const int position = positionOf(reference.line);
        if (position < 0) {
            return std::nullopt;
        }
        const LineWindow window = windowOf(position);
        if (window.own) {
            frame.y = {window.low, window.high, window.logarithmic, cy.base};
        }
        if (window.ownX) {
            frame.x = {window.xLow, window.xHigh, cx.logarithmic, cx.base};
        }
    }
    frame.flipped = settings_.flipped;
    frame.ink = ink;
    frame.ruleWidth = s.ruleWidth;
    frame.dashLength = s.dashLength;
    frame.dashGap = s.dashGap;
    frame.dotGap = s.dotGap;
    frame.gap = s.gapXS;
    frame.markerSize = 2.0 * s.markerSize + s.ruleWidth;
    frame.tagWidth = s.tagWidth;
    return frame;
}

std::optional<ReferenceHit> Figure::referenceAt(double px, double py, double reach)
{
    for (auto tag = tags_.rbegin(); tag != tags_.rend(); ++tag) {
        const PaneRect& box = tag->second;
        if (px >= box.x && py >= box.y && px <= box.x + box.width && py <= box.y + box.height &&
            referenceOf(tag->first) != references_.end()) {
            return ReferenceHit{tag->first, ReferenceHit::Part::Tag};
        }
    }
    if (references_.empty()) {
        return std::nullopt;
    }
    refresh();
    const Layout lay = layout();
    camera_.area = lay.area;
    std::optional<ReferenceHit> hit;
    double least = 0.0;
    std::map<int, std::optional<ReferenceFrame>> frames;
    // The last drawn first, so of two as near it is the one on top.
    for (auto held = references_.rbegin(); held != references_.rend(); ++held) {
        const Reference& reference = held->second;
        const auto [frame, made] = frames.try_emplace(reference.line);
        if (made) {
            frame->second = referenceFrame(reference, lay.area, Rgba{});
        }
        if (!frame->second) {
            continue;
        }
        const std::optional<ReferenceNear> found =
            referenceNear(reference, *frame->second, Point(px, py), reach);
        if (found && (!hit || found->part < hit->part ||
                      (found->part == hit->part && found->distance < least))) {
            hit = ReferenceHit{held->first, found->part};
            least = found->distance;
        }
    }
    return hit;
}

std::vector<PointRef> Figure::pointsIn(double px0, double py0, double px1, double py1)
{
    refresh();
    camera_.area = layout().area;
    std::vector<PointRef> found;
    for (const auto& [index, bits] : bandPoints(Point(px0, py0), Point(px1, py1))) {
        for (std::size_t word = 0; word < bits.size(); ++word) {
            for (std::uint64_t left = bits[word]; left != 0; left &= left - 1) {
                found.push_back(
                    PointRef{index, static_cast<long long>(word) * 64 + std::countr_zero(left)});
            }
        }
    }
    return found;
}

namespace {

/// The colours a host may put in the place of the chrome's, by the names they
/// have in a view's state. Written there only once set, so that a view saved by
/// a host that has no use for them is the view it always was.
constexpr std::pair<const char*, std::optional<Rgba> FigureSettings::*> kHostColours[] = {
    {"groundColour", &FigureSettings::groundColour},
    {"paneColour", &FigureSettings::paneColour},
    {"bandFillColour", &FigureSettings::bandFillColour},
    {"bandEdgeColour", &FigureSettings::bandEdgeColour},
    {"readoutGroundColour", &FigureSettings::readoutGroundColour},
    {"readoutInkColour", &FigureSettings::readoutInkColour},
};

/// What is said in the pane is written in, and on: the veil and the text every
/// veil carries, or the host's own.
struct ReadoutColours
{
    Rgba ground;
    Rgba ink;
};

ReadoutColours readoutColours(const FigureSettings& settings, const Chrome& chrome)
{
    if (settings.paper) {
        return {chrome.veil, chrome.text};
    }
    return {settings.readoutGroundColour.value_or(chrome.veil),
            settings.readoutInkColour.value_or(chrome.text)};
}

} // namespace

/// What a line comes to in a frame: what the rest of the scene reads of it,
/// what is painted, and which of its columns were filled.
struct Figure::DrawnStroke
{
    PlotLine line;
    PlotAxis axis;
    LineWindow window;
    std::vector<DrawnLine> drawn;
    LegendEntry legend;
    std::optional<ColumnMemory> columns;
};

void Figure::drawStrokes(const PlotView& upright, const PlotView& pane, const Layout& lay,
                         const SceneRequest& request, std::vector<DrawnStroke>& out,
                         const std::vector<char>* redraw) const
{
    out.resize(drawn_.size());
    // Over the pool where there is enough of them to be worth waking it: a
    // hundred lines over a whole pane are most of a frame on one thread. The
    // threads share nothing but what they read, and what each line draws is
    // put together in the lines' order afterwards.
    constexpr long long kAlone = 8192;
    const auto columns = static_cast<long long>(
        std::max(1.0, std::ceil(upright.width * std::max(upright.pixelRatio, 1.0))));
    std::vector<int> shared;
    long long points = 0;
    for (int k = 0; k < static_cast<int>(drawn_.size()); ++k) {
        const Drawn& drawn = drawn_[static_cast<std::size_t>(k)];
        if (drawn.kind != LineKind::Line) {
            continue;
        }
        if (redraw != nullptr && !(*redraw)[static_cast<std::size_t>(k)]) {
            continue;
        }
        if (source().concurrent(drawn.line)) {
            shared.push_back(k);
            points += std::min(source().length(drawn.line), 2 * columns);
        }
        else {
            drawStroke(k, upright, pane, lay, request, out[static_cast<std::size_t>(k)]);
        }
    }
    const auto draw = [&](long long i) {
        const int k = shared[static_cast<std::size_t>(i)];
        drawStroke(k, upright, pane, lay, request, out[static_cast<std::size_t>(k)]);
    };
    const auto lines = static_cast<long long>(shared.size());
    if (points > kAlone) {
        parallelFor(lines, draw);
    }
    else {
        for (long long i = 0; i < lines; ++i) {
            draw(i);
        }
    }
}

void Figure::drawStroke(int position, const PlotView& upright, const PlotView& pane,
                        const Layout& lay, const SceneRequest& request, DrawnStroke& out) const
{
    const FigureStyle& s = style_;
    const SceneOptions& want = request.geometry;
    const auto count = static_cast<int>(drawn_.size());
    const int index = drawn_[static_cast<std::size_t>(position)].line;
    const int series = source().series(index);
    PlotLine line = source().drawLine(index);
    const Rgba colour = lineColour(index, position);
    line.colour = colour;
    // A line on paper is drawn solid, whatever is highlighted and however
    // many there are -- PlotPicture's one deliberate departure from the
    // light theme it otherwise draws in. On screen a bundle separates by
    // piling up; on a page a line drawn at part strength is a line
    // somebody will complain about (Theme.paperSeriesOpacity).
    line.opacity = settings_.paper ? 1.0
                                   : seriesOpacity(series, count, settings_.highlighted,
                                                   settings_.bundle, settings_.dark);
    const LineSettings own = lineSettings(index);
    line.width =
        seriesWidth(series, settings_.highlighted, own.width > 0.0 ? own.width : s.lineWidth);
    if (own.emphasised) {
        line.opacity = 1.0;
        line.width = std::max(line.width, s.accentWidth);
    }
    const LineWindow window = windowOf(position);
    drawnIn(line, window);
    PlotAxis axis = source().drawAxis(index);
    applyLineTransform(position, index, line, axis);
    out.line = line;
    out.axis = axis;
    out.window = window;

    line.steps = own.steps;

    std::vector<Point> points;
    std::vector<PlotRun> runs;
    const PlotView view = plotcore::lineView(line, upright);
    const PlotProjected result = projectLine(line, axis, view, points, runs);
    // The way back to the values, through the view that projected them,
    // before the points are turned onto a flipped pane.
    const double xFrom = axisPosition(view.xMin, view.xLog, view.xLogBase);
    const double xTo = axisPosition(view.xMax, view.xLog, view.xLogBase);
    const double yFrom = axisPosition(view.yMin, view.yLog, view.yLogBase);
    const double yTo = axisPosition(view.yMax, view.yLog, view.yLogBase);
    const auto valueOf = [&](const Point& p) {
        const double across = view.width > 0.0 ? p.x() / view.width : 0.0;
        const double up = view.height > 0.0 ? 1.0 - p.y() / view.height : 0.0;
        return Point(axisValue(xFrom + across * (xTo - xFrom), view.xLog, view.xLogBase),
                     axisValue(yFrom + up * (yTo - yFrom), view.yLog, view.yLogBase));
    };
    // Whether bars take any of this line, and which. Done now, because the
    // stroke the values and the triangles are made of depends on it.
    const bool marks =
        own.markers.value_or(settings_.markers) && !line.summarised && !result.decimated;
    LineBars bars;
    bars.remember = !request.picture;
    const bool barred =
        (settings_.drawing == LineDrawing::Bars || settings_.drawing == LineDrawing::Adaptive) &&
        want.bars && barsOf(index, line, view, bars);
    const bool adaptive = barred && settings_.drawing == LineDrawing::Adaptive;
    const double ratio = std::max(view.pixelRatio, 1.0);
    // A marker marks a sample, whichever form the sample is drawn in, so
    // they are taken before any of the stroke is left out.
    std::vector<Point> marked;
    if (marks) {
        for (const PlotRun& run : runs) {
            marked.insert(marked.end(), points.begin() + run.first,
                          points.begin() + run.first + run.count - (run.held ? 1 : 0));
        }
    }
    if (own.steps) {
        stepRuns(points, runs);
    }
    if (adaptive) {
        strokeAround(bars.grid, bars.dense, view, points, runs);
    }
    else if (barred) {
        points.clear();
        runs.clear();
    }
    // Dashed where the line says, or where its source does: cut here, in
    // the upright pane and before anything is made of the stroke, so that
    // its values, its triangles and its runs are cut alike, and by length
    // on the pane, so that a dash is a dash at every zoom.
    const std::vector<Span> stretches = source().dashedStretches(index);
    if ((own.dash != Dash::Solid || !stretches.empty()) && !points.empty()) {
        std::vector<unsigned char> cut(points.size(), stretches.empty() ? 1 : 0);
        if (!stretches.empty()) {
            std::vector<Span> sorted = stretches;
            for (Span& span : sorted) {
                const double a = mapX(index, span.low);
                const double b = mapX(index, span.high);
                span.low = std::min(a, b);
                span.high = std::max(a, b);
            }
            std::sort(sorted.begin(), sorted.end(),
                      [](const Span& p, const Span& q) { return p.low < q.low; });
            // The stretch a point's x is in, or none.
            const auto within = [&](const Point& point) -> std::ptrdiff_t {
                const double x = valueOf(point).x();
                const auto after =
                    std::upper_bound(sorted.begin(), sorted.end(), x,
                                     [](double at, const Span& span) { return at < span.low; });
                if (after == sorted.begin() || !(x <= std::prev(after)->high)) {
                    return -1;
                }
                return std::distance(sorted.begin(), after) - 1;
            };
            for (const PlotRun& run : runs) {
                std::ptrdiff_t from = within(points[static_cast<std::size_t>(run.first)]);
                for (int i = run.first; i + 1 < run.first + run.count; ++i) {
                    const std::ptrdiff_t to = within(points[static_cast<std::size_t>(i) + 1]);
                    cut[static_cast<std::size_t>(i)] = from >= 0 && from == to ? 1 : 0;
                    from = to;
                }
            }
        }
        const bool dotted = own.dash == Dash::Dotted;
        dashRuns(points, runs, cut, dotted ? std::max(line.width, 1.0) : s.dashLength,
                 dotted ? s.dotGap : s.dashGap);
    }
    // Coloured by its values: each a height of the upright pane, where
    // the stroke is cut, so that every piece of it goes from one colour
    // to another in a straight line.
    std::vector<Shade> shades = shadesOver(own.valueColours, view.yMin, view.yMax, view.yLog,
                                           view.yLogBase, 0.0, view.height);
    for (Shade& shade : shades) {
        shade.colour.alpha *= line.opacity;
    }
    cutAtShades(points, runs, shades);
    std::vector<Point> values;
    if (want.values) {
        values.reserve(points.size());
        for (const Point& point : points) {
            values.push_back(valueOf(point));
        }
    }
    if (adaptive) {
        const AxisMapping xMap = xMappingOf(view);
        for (Point& point : points) {
            point = onColumns(point, bars.grid, bars.margin, view, xMap, ratio);
        }
        for (Point& point : marked) {
            point = onColumns(point, bars.grid, bars.margin, view, xMap, ratio);
        }
    }
    if (pane.transposed) {
        for (Point& point : points) {
            point = transposedPoint(point, pane);
        }
        for (Point& point : marked) {
            point = transposedPoint(point, pane);
        }
    }
    DrawnLine drawnLine;
    drawnLine.line = index;
    Rgba ink = colour;
    ink.alpha *= line.opacity;
    drawnLine.colour = ink;
    drawnLine.width = line.width;
    {
        const LineSettings own = lineSettings(index);
        drawnLine.markerRadius = (own.markerSize > 0.0 ? own.markerSize : s.markerSize) / 2.0;
        drawnLine.markerShape = own.marker;
        drawnLine.markerFilled = own.markerFilled;
        drawnLine.markerEdge = markerEdgeFor(drawnLine.markerRadius, s.accentWidth);
    }
    drawnLine.x = Span{view.xMin, view.xMax};
    drawnLine.ownX = window.ownX;
    drawnLine.y = Span{view.yMin, view.yMax};
    drawnLine.yLogarithmic = view.yLog;
    drawnLine.own = window.own;
    drawnLine.numbered = window.own && window.axis && settings_.frame == FrameKind::Full;
    // Across a column a bar is on device pixels, which needs the pane's own
    // edge to be: at a ratio of one and a half, a gutter of a whole logical
    // pixel may not land on one. A stroke beside bars stands on the same
    // edge, or it would stand that fraction away from them.
    const double left = barred ? std::round(lay.area.x * ratio) / ratio : lay.area.x;
    const double bottom = barred ? std::round((lay.area.y + lay.area.height) * ratio) / ratio
                                 : lay.area.y + lay.area.height;
    const double strokeLeft = pane.transposed ? lay.area.x : left;
    const double strokeTop = pane.transposed ? bottom - pane.height : lay.area.y;
    const auto barsInto = [&](const std::vector<Point>& corners, DrawnLine& to) {
        to.bars.reserve(corners.size());
        if (want.values) {
            to.barValues.reserve(corners.size());
        }
        for (std::size_t c = 0; c + 1 < corners.size(); c += 2) {
            if (want.values) {
                to.barValues.push_back(valueOf(corners[c]));
                to.barValues.push_back(valueOf(corners[c + 1]));
            }
            if (pane.transposed) {
                // The flip turns the corners over, so the bar's bottom right
                // comes back as what is now its top left.
                const Point a = transposedPoint(corners[c + 1], pane);
                const Point b = transposedPoint(corners[c], pane);
                to.bars.emplace_back(a.x() + strokeLeft, a.y() + strokeTop);
                to.bars.emplace_back(b.x() + strokeLeft, b.y() + strokeTop);
            }
            else {
                to.bars.emplace_back(corners[c].x() + strokeLeft, corners[c].y() + strokeTop);
                to.bars.emplace_back(corners[c + 1].x() + strokeLeft,
                                     corners[c + 1].y() + strokeTop);
            }
        }
    };
    const auto strokesInto = [&](DrawnLine& to) {
        for (const PlotRun& run : runs) {
            std::vector<Point> stroke;
            stroke.reserve(static_cast<std::size_t>(run.count));
            for (int i = 0; i < run.count; ++i) {
                const Point& p = points[static_cast<std::size_t>(run.first + i)];
                stroke.emplace_back(p.x() + strokeLeft, p.y() + strokeTop);
            }
            if (want.triangles || want.strips) {
                std::vector<Point> strip;
                strokeRunInto(stroke.data(), static_cast<int>(stroke.size()), to.width,
                              [&](double px, double py) { strip.emplace_back(px, py); });
                if (want.triangles) {
                    trianglesOf(strip, to.triangles);
                }
                if (want.strips) {
                    to.strips.push_back(std::move(strip));
                }
            }
            if (want.runs) {
                to.runs.push_back(std::move(stroke));
            }
            if (want.values) {
                to.values.emplace_back(values.begin() + run.first,
                                       values.begin() + run.first + run.count);
            }
        }
    };
    if (own.casingWidth > 0.0 && own.casing.alpha > 0.0) {
        // The same line, wider, under it: an edge no host has to know of.
        // Around its bars in both directions: up and down alone left the
        // edge only at a peak, where a neighbour did not cover it. Wider
        // bars of one colour overlap, and the line covers what they share.
        DrawnLine edge;
        edge.line = index;
        edge.casing = true;
        edge.colour = own.casing;
        edge.colour.alpha *= line.opacity;
        edge.width = line.width + 2.0 * own.casingWidth;
        edge.x = drawnLine.x;
        edge.ownX = drawnLine.ownX;
        edge.y = drawnLine.y;
        edge.yLogarithmic = drawnLine.yLogarithmic;
        edge.own = drawnLine.own;
        edge.numbered = drawnLine.numbered;
        if (barred) {
            std::vector<Point> around = bars.corners;
            for (std::size_t c = 0; c + 1 < around.size(); c += 2) {
                around[c].setX(around[c].x() - own.casingWidth);
                around[c + 1].setX(around[c + 1].x() + own.casingWidth);
                around[c].setY(around[c].y() - own.casingWidth);
                around[c + 1].setY(around[c + 1].y() + own.casingWidth);
            }
            barsInto(around, edge);
        }
        strokesInto(edge);
        out.drawn.push_back(std::move(edge));
    }
    if (barred) {
        // Cut on a row of device pixels, where the pane has them upright:
        // two pieces that part-covered one between them would show a seam.
        const auto row = [&](double at) {
            return pane.transposed ? at : std::round((at + strokeTop) * ratio) / ratio - strokeTop;
        };
        barsInto(cutBars(bars.corners, shades, row), drawnLine);
    }
    drawnLine.markers.reserve(marked.size());
    for (const Point& point : marked) {
        drawnLine.markers.emplace_back(point.x() + strokeLeft, point.y() + strokeTop);
    }
    if (!out.drawn.empty() && out.drawn.back().casing && out.drawn.back().line == index) {
        // The same markers, larger, in the casing colour: the line covers what they share.
        DrawnLine& edge = out.drawn.back();
        edge.markers = drawnLine.markers;
        edge.markerRadius = drawnLine.markerRadius + own.casingWidth;
        edge.markerShape = drawnLine.markerShape;
        edge.markerFilled = drawnLine.markerFilled;
        edge.markerEdge = markerEdgeFor(edge.markerRadius, s.accentWidth);
    }
    strokesInto(drawnLine);
    // ...and those heights where the pane is, or across it once flipped,
    // where what was up is to the right.
    drawnLine.shadesAcross = pane.transposed;
    for (Shade& shade : shades) {
        shade.at = pane.transposed ? transposedPoint(Point(0.0, shade.at), pane).x() + strokeLeft
                                   : shade.at + strokeTop;
    }
    if (pane.transposed) {
        std::reverse(shades.begin(), shades.end());
    }
    if (!shades.empty()) {
        for (const Point& at : drawnLine.markers) {
            drawnLine.markerColours.push_back(shadeAt(shades, pane.transposed ? at.x() : at.y()));
        }
    }
    drawnLine.shades = std::move(shades);
    out.drawn.push_back(std::move(drawnLine));
    out.legend = LegendEntry{index, LineKind::Line, source().name(index), colour, {}, {}, {}};
    out.columns = std::move(bars.memory);
}

namespace {

// Where on the pane the lines run, in whichever form they were drawn: what
// the tag of a point stands off. Past a few hundred thousand points the pane is
// full of them, and there is nowhere left to say it is not.
TagCells whereLinesRun(const std::vector<DrawnLine>& lines, const PaneRect& area)
{
    TagCells cells(area);
    std::size_t left = 400000;
    const auto along = [&](std::span<const Point> points, std::size_t step, auto&& at) {
        const std::size_t count = std::min(points.size() / step, left);
        for (std::size_t i = 1; i < count; ++i) {
            cells.line(at(points, i - 1), at(points, i));
        }
        left -= count;
    };
    for (const DrawnLine& line : lines) {
        for (std::size_t i = 0; i + 1 < line.bars.size() && left > 0; i += 2, --left) {
            const Point& p = line.bars[i];
            const Point& q = line.bars[i + 1];
            const double x = (p.x() + q.x()) / 2.0;
            cells.line({x, p.y()}, {x, q.y()});
        }
        if (!line.runs.empty()) {
            for (const std::vector<Point>& run : line.runs) {
                along(run, 1, [](std::span<const Point> p, std::size_t i) { return p[i]; });
            }
        }
        else if (!line.strips.empty()) {
            for (const std::vector<Point>& strip : line.strips) {
                along(strip, 2, [](std::span<const Point> p, std::size_t i) {
                    return Point((p[2 * i].x() + p[2 * i + 1].x()) / 2.0,
                                 (p[2 * i].y() + p[2 * i + 1].y()) / 2.0);
                });
            }
        }
        else {
            const std::size_t count = std::min(line.triangles.size() / 3, left);
            for (std::size_t i = 0; i < count; ++i) {
                cells.line(line.triangles[3 * i], line.triangles[3 * i + 2]);
            }
            left -= count;
        }
    }
    return cells;
}

/// A bar of a folded line, in figure pixels, y down.
struct BarHit
{
    int line = -1;
    double x0 = 0.0;
    double x1 = 0.0;
    double y0 = 0.0;
    double y1 = 0.0;
};

/// Whether (`px`, `py`) lies in a bar of `drawn`. Casing is not a line to read.
std::optional<BarHit> barIn(const DrawnLine& drawn, double px, double py)
{
    if (drawn.casing || drawn.bars.size() < 2) {
        return std::nullopt;
    }
    for (std::size_t c = 0; c + 1 < drawn.bars.size(); c += 2) {
        const Point& a = drawn.bars[c];
        const Point& b = drawn.bars[c + 1];
        const double x0 = std::min(a.x(), b.x());
        const double x1 = std::max(a.x(), b.x());
        const double y0 = std::min(a.y(), b.y());
        const double y1 = std::max(a.y(), b.y());
        if (px >= x0 && px <= x1 && py >= y0 && py <= y1) {
            return BarHit{drawn.line, x0, x1, y0, y1};
        }
    }
    return std::nullopt;
}

/// The sample of `line` that makes the edge of `bar` at `edge`, both in figure
/// pixels, on a pane at `area`: of the samples drawn in the bar's column, the
/// one nearest the edge. A bar reaches to the first sample of the column after
/// it (the seam, Levels.hpp), and a fold's bucket can straddle two columns, so
/// a column that holds no drawn sample asks the one on either side as well.
std::optional<NearestSample> barSample(const PlotLine& line, const PlotAxis& axis,
                                       const PlotView& pane, const BarHit& bar, const Point& edge,
                                       const PaneRect& area, bool alongY)
{
    const Point at(edge.x() - area.x, edge.y() - area.y);
    for (const double wider : {0.0, 1.0}) {
        const double dx = alongY ? wider * std::max(bar.x1 - bar.x0, 1.0) : 0.0;
        const double dy = alongY ? 0.0 : wider * std::max(bar.y1 - bar.y0, 1.0);
        const std::optional<NearestSample> found =
            sampleInColumns(line, axis, pane, Point(bar.x0 - area.x - dx, bar.y0 - area.y - dy),
                            Point(bar.x1 - area.x + dx, bar.y1 - area.y + dy), at);
        if (found.has_value()) {
            return found;
        }
    }
    return std::nullopt;
}

/// The front line whose bar covers (`px`, `py`): later in `lines` is drawn over earlier.
template <typename Pickable>
std::optional<BarHit> barUnder(const std::vector<DrawnLine>& lines, double px, double py,
                               Pickable pickable)
{
    std::optional<BarHit> hit;
    for (const DrawnLine& drawn : lines) {
        if (!pickable(drawn.line)) {
            continue;
        }
        if (const std::optional<BarHit> one = barIn(drawn, px, py)) {
            hit = one;
        }
    }
    return hit;
}

} // namespace

Scene Figure::compose(const SceneRequest& request)
{
    const Layout lay = layout();
    camera_.area = lay.area;
    const FigureStyle& s = style_;
    Chrome chrome = chromeFor(settings_.dark, settings_.paper);
    const std::optional<Rgba> paneGround = settings_.paper ? std::nullopt : settings_.paneColour;
    if (!settings_.paper && settings_.groundColour.has_value()) {
        chrome.ground = *settings_.groundColour;
    }
    if (!settings_.paper) {
        chrome.bandFill = settings_.bandFillColour.value_or(chrome.bandFill);
        chrome.bandEdge = settings_.bandEdgeColour.value_or(chrome.bandEdge);
    }
    const SceneOptions& want = request.geometry;

    Scene scene;
    selectionMarks_.clear();
    inked_.clear();
    labelled_.clear();
    scene.width = width_;
    scene.height = height_;
    scene.ground = chrome.ground;
    if (request.transparent) {
        scene.ground.alpha = 0.0;
    }
    scene.chrome = chrome;
    scene.area = lay.area;
    scene.x = {camera_.viewMinX(), camera_.viewMaxX()};
    scene.y = {camera_.viewMinY(), camera_.viewMaxY()};
    scene.message = reason();

    // --- the lines ---------------------------------------------------------
    const PlotView pane = paneView(lay);
    const PlotView upright = uprightView(pane);
    if (!request.picture) {
        // The news, for a source that folds or reads by it. A picture asks for
        // nothing: it is drawn from what the lines hold for the pane.
        const double columns = (settings_.flipped ? lay.area.height : lay.area.width) * pixelRatio_;
        source().setPaneColumns(columnsOf(columns));
        tellView();
    }

    const auto count = static_cast<int>(drawn_.size());
    std::vector<PlotLine> projected;
    std::vector<PlotAxis> axes;
    std::vector<LineWindow> windows;
    // The lines the host holds, while they are still what would be drawn and
    // in the forms asked for: left out, and what the rest of the scene reads
    // off them -- the reading, the legend, the marks they found places for --
    // taken from the scene that drew them. Everything after this loop is the
    // same either way, so the frame, the legend and the crosshair are laid
    // out exactly as they would be with the lines.
    const std::uint64_t linesNow = request.picture ? 0 : linesGeneration();
    // Whether a point's tag looks for a place off the lines, and so has to be
    // told where they run.
    const bool avoided = std::any_of(references_.begin(), references_.end(), [](const auto& held) {
        return held.second.tag && held.second.kind != Reference::Kind::XRule &&
               held.second.kind != Reference::Kind::YRule &&
               held.second.kind != Reference::Kind::Box;
    });
    const bool reused = !request.picture && request.linesHeld != 0 &&
                        request.linesHeld == linesNow && heldLines_ != nullptr &&
                        heldLines_->generation == linesNow && heldLines_->geometry == want &&
                        (!avoided || heldLines_->busy.has_value());
    std::optional<TagCells> busy;
    scene.linesGeneration = linesNow;
    scene.linesLeftOut = reused;
    if (reused) {
        projected = heldLines_->projected;
        axes = heldLines_->axes;
        windows = heldLines_->windows;
        scene.legend = heldLines_->legend;
        selectionMarks_ = heldLines_->selectionMarks;
        inked_ = heldLines_->inked;
        labelled_ = heldLines_->labelled;
        busy = heldLines_->busy;
    }
    else {
        ++linesDrawn_;
    }
    if (static_cast<int>(lineStamp_.size()) < source().lineCount()) {
        lineStamp_.resize(static_cast<std::size_t>(source().lineCount()), 1);
    }
    const auto retarget = [](const double*& pointer, const std::vector<double>& was,
                             const std::vector<double>& now) {
        if (pointer != nullptr && !was.empty() && pointer == was.data()) {
            pointer = now.data();
        }
    };
    const auto rebind = [&](PlotLine& line, PlotAxis& axis, const TransformCopy& was,
                            TransformCopy& now) {
        retarget(line.values, was.values, now.values);
        retarget(line.xs, was.xs, now.xs);
        retarget(axis.values, was.axis, now.axis);
        retarget(axis.closerValues, was.closer, now.closer);
    };
    // A line's bars, stroke and opacity depend on how many lines share the
    // pane, so a count that moved draws every line again. The source still
    // holds the folds of a line whose samples did not change.
    //
    // One line's setting can change what another is drawn in, and a stamp of
    // its own does not say so: an axis of its own widens the gutter and so
    // narrows the pane, a line that joins a group or a stack moves the
    // others' windows, and a line that leaves the common axis changes what
    // that one fits. The golden script caught the first: a line kept the
    // 1404 vertices of a pane 726 wide after the pane became 670. So the
    // pane and the common view are asked of all, and a line's window and
    // colour of each.
    const std::array<double, 4> viewNow{camera_.viewMinX(), camera_.viewMaxX(),
                                            camera_.viewMinY(), camera_.viewMaxY()};
    const auto sameArea = [](const PaneRect& a, const PaneRect& b) {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    };
    const auto sameWindow = [](const LineWindow& a, const LineWindow& b) {
        return a.own == b.own && a.axis == b.axis && a.low == b.low && a.high == b.high &&
               a.logarithmic == b.logarithmic && a.fixed == b.fixed && a.baseLow == b.baseLow &&
               a.baseHigh == b.baseHigh && a.ownX == b.ownX && a.xLow == b.xLow &&
               a.xHigh == b.xHigh;
    };
    const bool canHold = !request.picture && source().generation() != 0 && heldLines_ != nullptr &&
                         heldLines_->viewStamp == viewStamp_ && heldLines_->geometry == want &&
                         heldLines_->ones.size() == static_cast<std::size_t>(count) &&
                         sameArea(heldLines_->area, lay.area) && heldLines_->view == viewNow;
    const auto heldOf = [&](int line, int position) -> const HeldLines::One* {
        if (!canHold) {
            return nullptr;
        }
        // A scatter is drawn every time. Drawing one is what says which of
        // its points are marked as selected, labelled and inked, and a held
        // one said none of it: a scene asked twice lost the squares round
        // its selection. Its walk has a memory of its own (PointMemory).
        if (position < 0 || static_cast<std::size_t>(position) >= drawn_.size() ||
            drawn_[static_cast<std::size_t>(position)].kind == LineKind::Points) {
            return nullptr;
        }
        const std::uint64_t id = source().lineId(line);
        const std::uint64_t data = source().lineGeneration(line);
        const std::uint64_t stamp =
            line >= 0 && static_cast<std::size_t>(line) < lineStamp_.size()
                ? lineStamp_[static_cast<std::size_t>(line)]
                : 1;
        for (const HeldLines::One& one : heldLines_->ones) {
            if (one.id == id && one.dataGeneration == data && one.lineStamp == stamp) {
                return sameWindow(one.window, windowOf(position)) &&
                               one.colour == lineColour(line, position)
                           ? &one
                           : nullptr;
            }
        }
        return nullptr;
    };
    std::vector<char> redraw(static_cast<std::size_t>(count), 1);
    if (!reused) {
        transformCopies_.resize(drawn_.size());
        for (int k = 0; k < count; ++k) {
            const int index = drawn_[static_cast<std::size_t>(k)].line;
            if (heldOf(index, k) != nullptr) {
                redraw[static_cast<std::size_t>(k)] = 0;
            }
        }
    }
    std::vector<DrawnStroke> strokes;
    if (!reused) {
        drawStrokes(upright, pane, lay, request, strokes, &redraw);
    }
    for (int k = 0; !reused && k < count; ++k) {
        const int index = drawn_[static_cast<std::size_t>(k)].line;
        const std::size_t before = scene.lines.size();
        if (const HeldLines::One* held = heldOf(index, k)) {
            transformCopies_[static_cast<std::size_t>(k)] = held->transform;
            projected.push_back(held->projected);
            axes.push_back(held->axis);
            windows.push_back(held->window);
            rebind(projected.back(), axes.back(), held->transform,
                   transformCopies_[static_cast<std::size_t>(k)]);
            for (DrawnLine drawn : held->drawn) {
                drawn.line = index;
                scene.lines.push_back(std::move(drawn));
            }
            LegendEntry entry = held->legend;
            entry.line = index;
            scene.legend.push_back(std::move(entry));
            if (held->columns.has_value()) {
                columnMemory_[index] = *held->columns;
            }
            continue;
        }
        if (drawn_[static_cast<std::size_t>(k)].kind == LineKind::Points) {
            // A scatter has no stroke to fold: its points, as dots or as an
            // image, and nothing in the vectors the lines' crosshair reads.
            const LineWindow window = windowOf(k);
            projected.emplace_back();
            axes.emplace_back();
            windows.push_back(window);
            DrawnLine dots;
            drawScatter(k, upright, pane, window, lay, request, dots);
            LegendEntry entry;
            entry.line = index;
            entry.kind = LineKind::Points;
            entry.name = source().name(index);
            entry.colour = lineColour(index, k);
            entry.marker = dots.markerShape;
            entry.markerFilled = dots.markerFilled;
            if (std::find(inked_.begin(), inked_.end(), index) != inked_.end()) {
                // Drawn by its values, or in colours of its own: no colour
                // stands for them -- the colour bar says what they mean -- and
                // the swatch says what the scatter is by its shape, in ink.
                entry.colour = chromeFor(settings_.dark, settings_.paper).ink;
            }
            scene.lines.push_back(std::move(dots));
            scene.legend.push_back(std::move(entry));
        }
        else if (shaped(drawn_[static_cast<std::size_t>(k)].kind)) {
            // A path and the kinds after it: drawn, read and picked by what
            // they are (FigureKinds.cpp), and nothing in the vectors the
            // lines' crosshair reads.
            const LineWindow window = windowOf(k);
            projected.emplace_back();
            axes.emplace_back();
            windows.push_back(window);
            DrawnLine shape;
            drawShape(k, upright, pane, window, lay, request, shape);
            LegendEntry entry;
            entry.line = index;
            entry.kind = shape.kind;
            entry.name = source().name(index);
            entry.colour = lineColour(index, k);
            scene.lines.push_back(std::move(shape));
            scene.legend.push_back(std::move(entry));
        }
        else {
            DrawnStroke& stroke = strokes[static_cast<std::size_t>(k)];
            projected.push_back(stroke.line);
            axes.push_back(stroke.axis);
            windows.push_back(stroke.window);
            std::move(stroke.drawn.begin(), stroke.drawn.end(), std::back_inserter(scene.lines));
            scene.legend.push_back(std::move(stroke.legend));
            if (stroke.columns.has_value()) {
                columnMemory_[index] = std::move(*stroke.columns);
            }
        }
        const std::uint64_t stamp = stampOf(index);
        for (std::size_t i = before; i < scene.lines.size(); ++i) {
            scene.lines[i].stamp = stamp;
        }
    }
    if (avoided && !reused) {
        busy = whereLinesRun(scene.lines, lay.area);
    }
    // Kept only for a source that can say what its lines are at: for one that
    // cannot, nothing is ever reused, and the viewer's ten thousand legend
    // names would be copied in every frame for nothing.
    if (!reused && !request.picture && linesNow != 0 && source().generation() != 0) {
        if (heldLines_ == nullptr) {
            heldLines_ = std::make_unique<HeldLines>();
        }
        HeldLines& held = *heldLines_;
        held.generation = linesNow;
        held.viewStamp = viewStamp_;
        held.area = lay.area;
        held.view = viewNow;
        held.geometry = want;
        held.projected = projected;
        held.axes = axes;
        held.windows = windows;
        held.legend = scene.legend;
        held.selectionMarks = selectionMarks_;
        held.inked = inked_;
        held.labelled = labelled_;
        held.busy = busy;
        held.ones.clear();
        held.ones.reserve(static_cast<std::size_t>(count));
        std::size_t drawnAt = 0;
        for (int k = 0; k < count; ++k) {
            const int index = drawn_[static_cast<std::size_t>(k)].line;
            HeldLines::One one;
            one.id = source().lineId(index);
            one.dataGeneration = source().lineGeneration(index);
            one.lineStamp = index >= 0 && static_cast<std::size_t>(index) < lineStamp_.size()
                                ? lineStamp_[static_cast<std::size_t>(index)]
                                : 1;
            one.projected = projected[static_cast<std::size_t>(k)];
            one.axis = axes[static_cast<std::size_t>(k)];
            one.window = windows[static_cast<std::size_t>(k)];
            one.colour = lineColour(index, k);
            one.legend = scene.legend[static_cast<std::size_t>(k)];
            if (static_cast<std::size_t>(k) < transformCopies_.size()) {
                one.transform = transformCopies_[static_cast<std::size_t>(k)];
                retarget(one.projected.values, transformCopies_[static_cast<std::size_t>(k)].values,
                         one.transform.values);
                retarget(one.projected.xs, transformCopies_[static_cast<std::size_t>(k)].xs,
                         one.transform.xs);
                retarget(one.axis.values, transformCopies_[static_cast<std::size_t>(k)].axis,
                         one.transform.axis);
                retarget(one.axis.closerValues, transformCopies_[static_cast<std::size_t>(k)].closer,
                         one.transform.closer);
            }
            while (drawnAt < scene.lines.size() && scene.lines[drawnAt].line == index) {
                one.drawn.push_back(scene.lines[drawnAt]);
                ++drawnAt;
            }
            // After a sort the casing and the line still share the number, but
            // they need not sit together: take every drawing of this line.
            if (one.drawn.empty()) {
                for (const DrawnLine& drawn : scene.lines) {
                    if (drawn.line == index) {
                        one.drawn.push_back(drawn);
                    }
                }
            }
            const auto memory = columnMemory_.find(index);
            if (memory != columnMemory_.end()) {
                one.columns = memory->second;
            }
            held.ones.push_back(std::move(one));
        }
    }
    // The legend's rows: a line without one has none, and the lines of a group
    // share the first's, named for the group.
    {
        std::vector<LegendEntry> rows;
        rows.reserve(scene.legend.size());
        std::vector<std::string> groups;
        for (LegendEntry& entry : scene.legend) {
            const LineSettings own = lineSettings(entry.line);
            if (!own.legend) {
                continue;
            }
            if (!own.legendGroup.empty()) {
                if (std::find(groups.begin(), groups.end(), own.legendGroup) != groups.end()) {
                    continue;
                }
                groups.push_back(own.legendGroup);
                entry.name = own.legendGroup;
            }
            rows.push_back(std::move(entry));
        }
        scene.legend = std::move(rows);
    }
    // A line the pointer does not find is drawn over the lines it does: a
    // preview over what it previews. An emphasised or front line is drawn over
    // both. The legend keeps the lines' order.
    const auto rank = [&](const DrawnLine& line) {
        const LineSettings own = lineSettings(line.line);
        return own.emphasised || own.front ? 2 : own.pickable ? 0 : 1;
    };
    std::stable_sort(scene.lines.begin(), scene.lines.end(),
                     [&](const DrawnLine& a, const DrawnLine& b) { return rank(a) < rank(b); });
    if (!request.picture) {
        pickBars_.clear();
        const auto take = [&](const DrawnLine& drawn) {
            if (drawn.casing || drawn.bars.size() < 2 || !lineSettings(drawn.line).pickable) {
                return;
            }
            pickBars_.push_back(PickBars{drawn.line, drawn.bars});
        };
        if (reused && heldLines_ != nullptr) {
            std::vector<DrawnLine> held;
            for (const HeldLines::One& one : heldLines_->ones) {
                held.insert(held.end(), one.drawn.begin(), one.drawn.end());
            }
            std::stable_sort(held.begin(), held.end(),
                             [&](const DrawnLine& a, const DrawnLine& b) { return rank(a) < rank(b); });
            for (const DrawnLine& drawn : held) {
                take(drawn);
            }
        }
        else {
            for (const DrawnLine& drawn : scene.lines) {
                take(drawn);
            }
        }
        pickStamp_ = linesNow;
    }

    // --- what is painted, as marks -----------------------------------------------
    // Positions are whole pixels wherever the viewer's frame rounds them
    // (Math.round, which is jsRound), and every rule is a filled hairline
    // rather than a segment: a box of one pixel is one pixel in every toolkit,
    // and a stroke one pixel wide is two half-covered rows in some of them.
    const auto written = [&](TextItem item, Mark::Layer layer = Mark::Layer::Frame,
                             bool clipped = false) {
        Mark mark;
        mark.kind = Mark::Kind::Text;
        mark.layer = layer;
        mark.clipped = clipped;
        item.raise = s.exponentRaise;
        mark.from = item.at;
        mark.text = std::move(item);
        return mark;
    };
    const auto boxed = [](const PaneRect& rect, Rgba fill, Rgba edge, double width,
                          Mark::Layer layer, double radius = 0.0, bool clipped = false) {
        Mark mark;
        mark.kind = Mark::Kind::Box;
        mark.layer = layer;
        mark.clipped = clipped;
        mark.from = Point(rect.x, rect.y);
        mark.to = Point(rect.x + rect.width, rect.y + rect.height);
        mark.fill = fill;
        mark.stroke = edge;
        mark.width = width;
        mark.radius = radius;
        return mark;
    };
    const Rgba clear = Rgba::of(0.0, 0.0, 0.0, 0.0);
    const auto filled = [&](double x, double y, double width, double height, Rgba colour,
                            Mark::Layer layer = Mark::Layer::Frame, bool clipped = false) {
        return boxed(PaneRect{x, y, width, height}, colour, clear, 0.0, layer, 0.0, clipped);
    };
    const double hairline = s.ruleWidth;

    // --- the pane's own ground, under the rules --------------------------------
    if (paneGround.has_value() && !request.transparent) {
        scene.under.push_back(boxed(lay.area, *paneGround, clear, 0.0, Mark::Layer::Grid));
    }

    // --- the rules, under everything ----------------------------------------
    const PaneRect& a = lay.area;
    const auto alongX = [&](double fraction) { return jsRound(a.x + fraction * a.width); };
    const auto upY = [&](double fraction) { return jsRound(a.y + (1.0 - fraction) * a.height); };
    const CameraAxis& cx = camera_.x;
    const CameraAxis& cy = camera_.y;
    const TickStyle ticks = tickStyle();
    // An axis the host numbered is ruled where it is numbered and nowhere
    // else: a rule between two parameters' axes would be a value of neither.
    const auto ruled = [&](FigureAxis axis, const CameraAxis& camera, double step,
                           const TickSet& found) {
        if (namedTicks_[axis == FigureAxis::X ? 0 : 1]) {
            return settings_.grid == GridMode::None ? std::vector<double>{} : found.values;
        }
        if (axis == FigureAxis::X && settings_.xClock && !found.logarithmic &&
            (settings_.grid == GridMode::Loose || settings_.grid == GridMode::Dense)) {
            // A clock's steps are its own, and so are the rules between them.
            return settings_.grid == GridMode::Loose || found.values.size() < 2
                       ? found.values
                       : plotcore::ticksBetween(camera.viewLow(), camera.viewHigh(),
                                                clockStep(camera.viewHigh() - camera.viewLow(),
                                                          ticks.target * ticks.denseFactor));
        }
        return gridValues(settings_.grid, camera.viewLow(), camera.viewHigh(), step, found, ticks);
    };
    const std::vector<double> xGrid =
        lay.commonX ? ruled(FigureAxis::X, cx, settings_.gridStepX, lay.xTicks)
                    : std::vector<double>{};
    const std::vector<double> yGrid =
        lay.common ? ruled(FigureAxis::Y, cy, settings_.gridStepY, lay.yTicks)
                   : std::vector<double>{};
    // PlotFrame.acrossRules and downRules: a hairline the width or the height
    // of the pane, at the rule's place rounded to a pixel.
    const auto rule = [&](double fraction, bool ofX, bool major) {
        const Rgba colour = major ? chrome.ruleMajor : chrome.ruleMinor;
        if (ofX != settings_.flipped) {
            return filled(alongX(fraction), a.y, hairline, a.height, colour, Mark::Layer::Grid);
        }
        return filled(a.x, upY(fraction), a.width, hairline, colour, Mark::Layer::Grid);
    };
    // What each common axis is numbered and ruled at, kept on the scene in
    // its own values as well as painted (SceneAxis).
    const auto commonAxis = [](const CameraAxis& axis, const TickSet& ticks) {
        SceneAxis out;
        out.window = {axis.viewLow(), axis.viewHigh()};
        out.logarithmic = axis.logarithmic;
        out.base = axis.base;
        out.ticks = ticks;
        return out;
    };
    scene.xAxis = commonAxis(cx, lay.xTicks);
    scene.yAxis = commonAxis(cy, lay.yTicks);
    scene.yAxis.box = settings_.flipped ? PaneRect{a.x, a.y + a.height, a.width, lay.footHeight}
                                        : PaneRect{lay.sideWidth, a.y, lay.commonWidth, a.height};
    scene.xAxis.box = settings_.flipped
                          ? PaneRect{0.0, a.y, lay.sideWidth + lay.commonWidth, a.height}
                          : PaneRect{a.x, a.y + a.height, a.width, lay.footHeight};
    scene.xAxis.grid = gridAt(settings_.grid, xGrid, lay.xTicks.values, cx.viewLow(), cx.viewHigh(),
                              cx.logarithmic, cx.base);
    scene.yAxis.grid = gridAt(settings_.grid, yGrid, lay.yTicks.values, cy.viewLow(), cy.viewHigh(),
                              cy.logarithmic, cy.base);
    for (const Rule& found : scene.xAxis.grid) {
        if (found.at >= 0.0 && found.at <= 1.0) {
            scene.under.push_back(rule(found.at, true, found.major));
        }
    }
    for (const Rule& found : scene.yAxis.grid) {
        if (found.at >= 0.0 && found.at <= 1.0) {
            scene.under.push_back(rule(found.at, false, found.major));
        }
    }

    // --- the references ---------------------------------------------------------
    // Under the lines after the grid, or over them before the pane's edge, as
    // each asks: a bound is something the data is read against, and the frame
    // is what both stop at.
    std::vector<Tag> tags;
    {
        std::map<int, std::optional<ReferenceFrame>> frames;
        for (const auto& [id, reference] : references_) {
            const auto [frame, made] = frames.try_emplace(reference.line);
            if (made) {
                frame->second = referenceFrame(reference, a, chrome.faint);
            }
            if (frame->second) {
                composeReference(id, reference, *frame->second, scene.under, scene.over, tags);
            }
        }
    }
    // The selection's squares, over every line and under the frame.
    for (const auto& [centre, half] : selectionMarks_) {
        Mark square;
        square.kind = Mark::Kind::Box;
        square.layer = Mark::Layer::Data;
        square.clipped = true;
        square.from = Point(centre.x() - half, centre.y() - half);
        square.to = Point(centre.x() + half, centre.y() + half);
        square.stroke = chrome.ink;
        square.width = s.ruleWidth;
        scene.over.push_back(square);
    }
    selectionMarks_.clear();

    // Labels beside their points, over the lines: the point drawn on top
    // first, so where two would overlap the one left out is the one under,
    // as its point is. Kept apart on a grid of cells, each holding the labels
    // over it; a label whose first letter would fall on one is not measured
    // at all, and a frame measures a few times as many as it may draw and
    // no more, so a cloud of a million labelled points costs what a few
    // hundred do.
    if (!labelled_.empty()) {
        const double height = measure_.height(TextRole::Note);
        constexpr double kCell = 32.0;
        std::vector<PaneRect> placed;
        std::map<std::pair<long long, long long>, std::vector<std::size_t>> cells;
        // Of a label as wide as it likes, what the figure shows of it: two that
        // overlap past its edge are no more in each other's way than one is.
        const auto cellsOf = [&](const PaneRect& box, auto&& each) {
            const auto cellOf = [&](double at, double most) {
                return static_cast<long long>(std::floor(std::clamp(at, 0.0, most) / kCell));
            };
            for (auto cy = cellOf(box.y, height_); cy <= cellOf(box.y + box.height, height_);
                 ++cy) {
                for (auto cx = cellOf(box.x, width_); cx <= cellOf(box.x + box.width, width_);
                     ++cx) {
                    if (each(std::pair{cx, cy})) {
                        return true;
                    }
                }
            }
            return false;
        };
        const auto taken = [&](const PaneRect& box) {
            return cellsOf(box, [&](const std::pair<long long, long long>& cell) {
                const auto found = cells.find(cell);
                if (found == cells.end()) {
                    return false;
                }
                return std::any_of(found->second.begin(), found->second.end(), [&](std::size_t i) {
                    const PaneRect& o = placed[i];
                    return box.x < o.x + o.width && o.x < box.x + box.width &&
                           box.y < o.y + o.height && o.y < box.y + box.height;
                });
            });
        };
        int measured = 0;
        for (auto it = labelled_.rbegin(); it != labelled_.rend(); ++it) {
            if (static_cast<int>(placed.size()) >= kMaxPointLabels ||
                measured >= 4 * kMaxPointLabels) {
                break;
            }
            const double left = it->centre.x() + it->reach + s.gapXS;
            const double top = it->centre.y() - height / 2.0;
            if (taken(PaneRect{left, top, 1.0, height})) {
                continue;
            }
            const std::string& text = (*source().pointLabels(it->line))[it->element];
            ++measured;
            const PaneRect box{left, top, measure_.width(text, TextRole::Note), height};
            if (taken(box)) {
                continue;
            }
            placed.push_back(box);
            (void)cellsOf(box, [&](const std::pair<long long, long long>& cell) {
                cells[cell].push_back(placed.size() - 1);
                return false;
            });
            TextItem said;
            said.text = said.base = text;
            said.at = Point(left, it->centre.y());
            said.down = TextItem::Align::Middle;
            said.role = TextRole::Note;
            said.colour = chrome.text;
            scene.over.push_back(written(std::move(said), Mark::Layer::Data, true));
        }
    }
    labelled_.clear();
    // Where the references' tags go once the legend has its place.
    const std::size_t tagsAt = scene.over.size();

    // --- the frame ------------------------------------------------------------------
    // All four sides, a hairline wider and taller than the pane: the left rule
    // on the pane's first column and the bottom one on the row under its last
    // -- PlotFrame's bordered rectangle, which is what gives the pane an edge
    // a trace leaving the window stops at.
    const Rgba axisColour = chrome.axisRule;
    scene.over.push_back(filled(a.x, a.y, a.width + hairline, hairline, axisColour));
    scene.over.push_back(filled(a.x, a.y + a.height, a.width + hairline, hairline, axisColour));
    scene.over.push_back(filled(a.x, a.y, hairline, a.height + hairline, axisColour));
    scene.over.push_back(filled(a.x + a.width, a.y, hairline, a.height + hairline, axisColour));

    // --- the numbers on the common axes ------------------------------------------
    // Beside the pane with a gap and no tick: the grid is what a number is
    // read against, and a tick under a rule would be the rule drawn twice.
    const bool leftOfX = settings_.flipped;
    const auto leftFraction = [&](double value) {
        return leftOfX ? fractionOn(value, cx.viewLow(), cx.viewHigh(), cx.logarithmic, cx.base)
                       : fractionOn(value, cy.viewLow(), cy.viewHigh(), cy.logarithmic, cy.base);
    };
    const auto footFraction = [&](double value) {
        return leftOfX ? fractionOn(value, cy.viewLow(), cy.viewHigh(), cy.logarithmic, cy.base)
                       : fractionOn(value, cx.viewLow(), cx.viewHigh(), cx.logarithmic, cx.base);
    };
    const auto addText = [&](const TickLabel& label, Point at, TextItem::Align across,
                             TextItem::Align down, TextRole role, Rgba colour) {
        TextItem item;
        item.text = label.text;
        item.base = label.base;
        item.exponent = label.exponent;
        item.at = at;
        item.across = across;
        item.down = down;
        item.role = role;
        item.colour = colour;
        scene.over.push_back(written(std::move(item)));
    };
    const auto addName = [&](const std::string& text, Point at, TextItem::Align down, double room,
                             double turn, Rgba colour) {
        TextItem name;
        name.text = name.base = elided(text, room, TextRole::AxisName);
        name.at = at;
        name.across = TextItem::Align::Middle;
        name.down = down;
        name.role = TextRole::AxisName;
        name.colour = colour;
        name.turn = turn;
        scene.over.push_back(written(std::move(name)));
    };
    const double bottom = a.y + a.height;
    // The bars of the lines coloured by their values stand between the pane
    // and the numbers, which are theirs as much as the pane's.
    const double numbersRight = a.x - s.gapS - lay.valueBarsWidth;
    // A bar as tall as the pane, each height of it in the colour a line has
    // there: a box from each change to the next, filled from one to the other.
    const auto valueBar = [&](const PaneRect& bar, const std::vector<Shade>& shades) {
        std::vector<double> rows{bar.y};
        for (const Shade& shade : shades) {
            const double row = jsRound(shade.at);
            if (row > rows.back() && row < bar.y + bar.height - hairline) {
                rows.push_back(row);
            }
        }
        rows.push_back(bar.y + bar.height);
        for (std::size_t i = 0; i + 1 < rows.size(); ++i) {
            Mark piece = boxed(PaneRect{bar.x, rows[i], bar.width, rows[i + 1] - rows[i]},
                               shadeAt(shades, rows[i]), clear, 0.0, Mark::Layer::Frame);
            piece.fillTo = shadeAt(shades, rows[i + 1]);
            scene.over.push_back(piece);
        }
    };
    for (std::size_t i = 0; i < lay.valueBars.size(); ++i) {
        const LineSettings own = lineSettings(lay.valueBars[i]);
        const double at = a.x - static_cast<double>(i + 1) * (s.valueBarWidth + s.gapXS);
        valueBar(PaneRect{at, a.y, s.valueBarWidth, a.height + hairline},
                 shadesOver(own.valueColours, cy.viewLow(), cy.viewHigh(), cy.logarithmic, cy.base,
                            a.y, a.height));
    }
    for (std::size_t i = 0; i < lay.leftTicks.values.size(); ++i) {
        const double f = leftFraction(lay.leftTicks.values[i]);
        if (f < -1e-9 || f > 1.0 + 1e-9) {
            continue;
        }
        addText(lay.leftTicks.texts[i], Point(numbersRight, upY(f)), TextItem::Align::End,
                TextItem::Align::Middle, TextRole::Tick, chrome.ink);
    }
    const bool footNumbered = lay.footNumbered;
    if (footNumbered) {
        for (std::size_t i = 0; i < lay.footTicks.values.size(); ++i) {
            const double f = footFraction(lay.footTicks.values[i]);
            if (f < -1e-9 || f > 1.0 + 1e-9) {
                continue;
            }
            addText(lay.footTicks.texts[i], Point(alongX(f), bottom + s.s3),
                    TextItem::Align::Middle, TextItem::Align::Start, TextRole::Tick, chrome.ink);
        }
    }

    // The digits between two numbers, in the smallest face (minorNumbersOf).
    const double minorWidth = measure_.width("0", TextRole::TickMinor);
    const auto minors = [&](const std::vector<double>& grid, const TickSet& found,
                            const CameraAxis& axis, bool up, double extent) {
        std::vector<MinorNumber> numbers = minorNumbersOf(
            settings_.minorNumbers, settings_.grid, grid, found, axis.viewLow(), axis.viewHigh(),
            axis.base, extent, up ? std::ceil(lay.minorHeight) : s.gapS, up ? 0.0 : minorWidth);
        for (MinorNumber& number : numbers) {
            number.text = pointed(std::move(number.text));
        }
        return numbers;
    };
    // By axis rather than by side, so that the scene can say which are x's:
    // the axis numbered up the left is y's, or x's when the plot is flipped.
    if (!namedTicks_[0]) {
        scene.xAxis.minor = minors(xGrid, lay.xTicks, cx, settings_.flipped,
                                   settings_.flipped ? a.height : a.width);
    }
    if (!namedTicks_[1]) {
        scene.yAxis.minor = minors(yGrid, lay.yTicks, cy, !settings_.flipped,
                                   settings_.flipped ? a.width : a.height);
    }
    const std::vector<MinorNumber>& leftMinor =
        settings_.flipped ? scene.xAxis.minor : scene.yAxis.minor;
    const std::vector<MinorNumber>& footMinor =
        settings_.flipped ? scene.yAxis.minor : scene.xAxis.minor;
    if (lay.leftNumbered) {
        for (const MinorNumber& number : leftMinor) {
            addText(TickLabel{number.text, "", number.text}, Point(numbersRight, upY(number.at)),
                    TextItem::Align::End, TextItem::Align::Middle, TextRole::TickMinor, chrome.ink);
        }
    }
    if (footNumbered) {
        for (const MinorNumber& number : footMinor) {
            addText(TickLabel{number.text, "", number.text},
                    Point(alongX(number.at), bottom + s.s3), TextItem::Align::Middle,
                    TextItem::Align::Start, TextRole::TickMinor, chrome.ink);
        }
    }

    // The names and the title, each cut to the side it names.
    const std::string& leftName = lay.leftName;
    const std::string& footName = lay.footName;
    if (!leftName.empty()) {
        addName(leftName,
                Point(lay.sideWidth + std::ceil(lay.nameHeight) / 2.0, a.y + a.height / 2.0),
                TextItem::Align::Middle, a.height, -90.0, chrome.ink);
    }
    if (!footName.empty()) {
        addName(footName,
                Point(a.x + a.width / 2.0,
                      bottom + (footNumbered ? s.s3 + std::ceil(lay.tickHeight) : 0.0) + s.gapXS),
                TextItem::Align::Start, a.width, 0.0, chrome.ink);
    }
    if (!settings_.title.empty() && settings_.frame == FrameKind::Full) {
        TextItem title;
        title.text = title.base = elided(settings_.title, a.width, TextRole::Title);
        title.at = Point(a.x + a.width / 2.0, s.gapS);
        title.across = TextItem::Align::Middle;
        title.down = TextItem::Align::Start;
        title.role = TextRole::Title;
        title.colour = chrome.ink;
        scene.over.push_back(written(std::move(title)));
    }

    // --- the axes of their own ------------------------------------------------
    // In the colour of the line each is the axis of, which is the whole of how
    // a reader tells which axis a line is read against; the rule at the
    // accent's weight, because a hairline of colour on black is a colour
    // nobody can name.
    for (const Layout::Side& side : lay.sides) {
        const bool row = side.ofX != settings_.flipped;
        SceneAxis own;
        own.line = side.line;
        own.group = side.group;
        own.ofX = side.ofX;
        own.window = side.window;
        own.logarithmic = side.logarithmic;
        own.base = side.base;
        own.ticks = side.ticks;
        own.colour = side.colour;
        own.label = side.label;
        own.box = row ? PaneRect{a.x, bottom + lay.footHeight + side.at, a.width, side.extent}
                      : PaneRect{side.at, a.y, side.extent, a.height};
        scene.sideAxes.push_back(std::move(own));
        if (!row) {
            // A column: its name, its numbers, a gap, a tick and a rule, right
            // to left from the rule.
            const double right = side.at + side.extent;
            if (side.bar) {
                valueBar(PaneRect{right - side.rule, a.y, side.rule, a.height + hairline},
                         shadesOver(lineSettings(side.line).valueColours, side.window.low,
                                    side.window.high, side.logarithmic, side.base, a.y, a.height));
            }
            else {
                scene.over.push_back(
                    filled(right - side.rule, a.y, side.rule, a.height + hairline, side.colour));
            }
            for (std::size_t i = 0; i < side.ticks.values.size(); ++i) {
                const double f = fractionOn(side.ticks.values[i], side.window.low, side.window.high,
                                            side.logarithmic, side.base);
                if (f < -1e-9 || f > 1.0 + 1e-9) {
                    continue;
                }
                const double at = a.y + jsRound((1.0 - f) * a.height);
                const double tick = right - side.rule - s.s3;
                scene.over.push_back(filled(tick, at, s.s3, hairline, side.colour));
                addText(side.ticks.texts[i], Point(tick - s.gapS, at), TextItem::Align::End,
                        TextItem::Align::Middle, TextRole::Tick, side.colour);
            }
            if (!side.label.empty()) {
                addName(side.label,
                        Point(side.at + std::ceil(lay.nameHeight) / 2.0, a.y + a.height / 2.0),
                        TextItem::Align::Middle, a.height, -90.0, side.colour);
            }
            continue;
        }
        // A row under the foot: a rule, a tick, its numbers and its name, top
        // to bottom.
        const double top = bottom + lay.footHeight + side.at;
        scene.over.push_back(filled(a.x, top, a.width + hairline, s.accentWidth, side.colour));
        for (std::size_t i = 0; i < side.ticks.values.size(); ++i) {
            const double f = fractionOn(side.ticks.values[i], side.window.low, side.window.high,
                                        side.logarithmic, side.base);
            if (f < -1e-9 || f > 1.0 + 1e-9) {
                continue;
            }
            const double at = a.x + jsRound(f * a.width);
            scene.over.push_back(filled(at, top + s.accentWidth, hairline, s.s3, side.colour));
            addText(side.ticks.texts[i], Point(at, top + s.accentWidth + s.s3),
                    TextItem::Align::Middle, TextItem::Align::Start, TextRole::Tick, side.colour);
        }
        if (!side.label.empty()) {
            addName(side.label,
                    Point(a.x + a.width / 2.0,
                          top + s.accentWidth + s.s3 + std::ceil(lay.tickHeight) + s.gapXS),
                    TextItem::Align::Start, a.width, 0.0, side.colour);
        }
    }

    // --- the colour axis --------------------------------------------------------------
    // A bar right of the pane, low values at its foot, numbered as an axis is
    // numbered and named turned to read down it. The ramp is a box between each
    // two stops, filled from one to the next, which is the ramp exactly: a
    // ramp mixes in a straight line between its stops.
    if (lay.colourBar) {
        const PaneRect bar{a.x + a.width + s.gapM, a.y, s.legendSwatch, a.height};
        const std::vector<Rgba> stops = colourStops(settings_);
        const auto spans = static_cast<double>(std::max<std::size_t>(stops.size(), 2) - 1);
        for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
            const double from = static_cast<double>(i) / spans;
            const double to = static_cast<double>(i + 1) / spans;
            const double barTop = a.y + (1.0 - to) * a.height;
            const double barBottom = a.y + (1.0 - from) * a.height;
            Mark band = boxed(PaneRect{bar.x, barTop, bar.width, barBottom - barTop}, stops[i + 1],
                              clear, 0.0, Mark::Layer::Frame);
            band.fillTo = stops[i];
            scene.over.push_back(band);
        }
        if (stops.size() == 1) {
            scene.over.push_back(boxed(bar, stops.front(), clear, 0.0, Mark::Layer::Frame));
        }
        scene.over.push_back(boxed(bar, clear, axisColour, hairline, Mark::Layer::Frame));
        const double numbers = bar.x + bar.width + s.s3 + s.gapS;
        for (std::size_t i = 0; i < lay.colourTicks.values.size(); ++i) {
            const double f = fractionOn(lay.colourTicks.values[i], lay.colourLow, lay.colourHigh,
                                        settings_.colourLog, settings_.colourLogBase);
            if (f < -1e-9 || f > 1.0 + 1e-9) {
                continue;
            }
            const double at = a.y + jsRound((1.0 - f) * a.height);
            scene.over.push_back(filled(bar.x + bar.width, at, s.s3, hairline, axisColour));
            addText(lay.colourTicks.texts[i], Point(numbers, at), TextItem::Align::Start,
                    TextItem::Align::Middle, TextRole::Tick, chrome.ink);
        }
        if (!settings_.colourLabel.empty()) {
            addName(settings_.colourLabel,
                    Point(numbers + std::ceil(lay.colourWidest) + s.gapS +
                              std::ceil(lay.nameHeight) / 2.0,
                          a.y + a.height / 2.0),
                    TextItem::Align::Middle, a.height, 90.0, chrome.ink);
        }
        SceneAxis colourAxis;
        colourAxis.window = {lay.colourLow, lay.colourHigh};
        colourAxis.logarithmic = settings_.colourLog;
        colourAxis.base = settings_.colourLogBase;
        colourAxis.ticks = lay.colourTicks;
        colourAxis.label = settings_.colourLabel;
        colourAxis.box = bar;
        scene.colourAxis = std::move(colourAxis);
    }

    // --- the reading under the pointer -----------------------------------------
    // Which line, which sample, and where it was drawn in the pane: taken from
    // the pointer on the pane, or named outright for a picture nobody is
    // pointing at.
    //
    // Off while a band is being drawn (PlotSurface.selecting), and only then:
    // what the reader is doing during a band is choosing an interval, the band
    // writes that interval out, and a second readout snapped to whichever
    // sample is nearest would be a second answer to a question nobody asked
    // twice. A pan is not that, and reads as it goes.
    struct Taken
    {
        int position = -1;
        double x = 0.0;
        double y = 0.0;
        double px = 0.0;
        double py = 0.0;
        long long element = -1;
        double value = std::numeric_limits<double>::quiet_NaN();
        /// A bin's edges, which it is read as in place of its x, and a band's
        /// curves, in place of its y.
        std::optional<Span> xRange = std::nullopt;
        std::optional<Span> yRange = std::nullopt;
        double mean = std::numeric_limits<double>::quiet_NaN();
    };
    std::optional<Taken> taken;
    if (!request.picture && settings_.cursor && pointer_.has_value() && !banding_ &&
        scene.message.empty()) {
        const double px = pointer_->x() - a.x;
        const double py = pointer_->y() - a.y;
        if (px >= 0.0 && py >= 0.0 && px <= a.width && py <= a.height && !projected.empty()) {
            double bestDistance = kInfinity;
            // One line at a time, each with its own x axis -- a line may carry
            // a time of its own -- and the nearest of all of them taken.
            for (std::size_t k = 0; k < projected.size(); ++k) {
                if (!lineSettings(drawn_[k].line).pickable) {
                    continue;
                }
                if (drawn_[k].kind == LineKind::Points) {
                    // The point nearest the pointer of those on screen, or the
                    // one drawn on top where a dot covers it.
                    const PointTree* tree = nullptr;
                    const std::optional<PointPick> pick =
                        pickAt(static_cast<int>(k), pane, px, py, kInfinity, &tree);
                    if (!pick.has_value()) {
                        continue;
                    }
                    const double distance = pick->distance * pick->distance;
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        const std::uint32_t slot = pick->slot;
                        const Point at =
                            placeOn(static_cast<int>(k), pane, mapX(drawn_[k].line, tree->x[slot]),
                                    mapY(drawn_[k].line, tree->y[slot]));
                        taken = Taken{static_cast<int>(k),
                                      mapX(drawn_[k].line, tree->x[slot]),
                                      mapY(drawn_[k].line, tree->y[slot]),
                                      at.x(),
                                      at.y(),
                                      tree->element[slot],
                                      tree->rgba.empty() && !tree->values.empty()
                                          ? tree->values[slot]
                                          : std::numeric_limits<double>::quiet_NaN()};
                    }
                    continue;
                }
                if (shaped(drawn_[k].kind)) {
                    const std::optional<ShapePick> pick =
                        pickShape(static_cast<int>(k), pane, px, py);
                    // Off the pane is not on screen to read, as a line's clip
                    // neighbour is not.
                    if (!pick.has_value() || pick->px < 0.0 || pick->py < 0.0 ||
                        pick->px > a.width || pick->py > a.height) {
                        continue;
                    }
                    const double distance = pick->covers ? 0.0 : pick->distance * pick->distance;
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        taken = Taken{static_cast<int>(k),
                                      pick->x,
                                      pick->y,
                                      pick->px,
                                      pick->py,
                                      pick->element,
                                      pick->value,
                                      pick->xRange,
                                      pick->yRange,
                                      pick->mean};
                    }
                    continue;
                }
                const std::optional<NearestSample> found =
                    nearestSample(std::span<const PlotLine>(&projected[k], 1),
                                  std::span<const PlotAxis>(&axes[k], 1), pane, px, py);
                if (!found.has_value()) {
                    continue;
                }
                // A sample drawn off the pane is a clip neighbour, kept so the
                // stroke reaches the edge, and not something on screen to read.
                const double along = settings_.flipped ? found->py : found->px;
                if (along < 0.0 || along > (settings_.flipped ? a.height : a.width)) {
                    continue;
                }
                const double distance =
                    (found->px - px) * (found->px - px) + (found->py - py) * (found->py - py);
                if (distance < bestDistance) {
                    bestDistance = distance;
                    taken = Taken{static_cast<int>(k), found->x,  found->y,
                                  found->px,           found->py, found->element};
                }
            }
        }
        // A pointer in a folded bar reads that line, on the nearer edge of
        // the envelope: the fill covers the samples of every line under it.
        if (pickStamp_ == linesNow) {
            std::optional<BarHit> hit;
            for (const PickBars& drawn : pickBars_) {
                DrawnLine line;
                line.line = drawn.line;
                line.bars = drawn.bars;
                if (const std::optional<BarHit> one = barIn(line, pointer_->x(), pointer_->y())) {
                    hit = one;
                }
            }
            if (hit.has_value()) {
                const int position = positionOf(hit->line);
                if (position >= 0) {
                    const bool alongY = !settings_.flipped;
                    const double low = alongY ? hit->y0 : hit->x0;
                    const double high = alongY ? hit->y1 : hit->x1;
                    const double pointer = alongY ? pointer_->y() : pointer_->x();
                    const double column = alongY ? (hit->x0 + hit->x1) / 2.0 : (hit->y0 + hit->y1) / 2.0;
                    const double dLow = std::abs(pointer - low);
                    const double dHigh = std::abs(pointer - high);
                    bool highEdge = dHigh < dLow;
                    constexpr double kHold = 4.0;
                    if (barHold_.line == hit->line && std::abs(barHold_.column - column) < 0.75) {
                        const double held = barHold_.high ? dHigh : dLow;
                        const double other = barHold_.high ? dLow : dHigh;
                        if (other + kHold >= held) {
                            highEdge = barHold_.high;
                        }
                    }
                    barHold_ = BarHold{hit->line, column, highEdge};
                    const double edge = highEdge ? high : low;
                    const double edgeX = alongY ? pointer_->x() : edge;
                    const double edgeY = alongY ? edge : pointer_->y();
                    const std::optional<Point> data = dataAt(edgeX, edgeY, hit->line);
                    // The sample that makes that edge, and the mark where it
                    // is: see sampleInColumns. With none drawn in the column
                    // the edge itself is read, and is no element.
                    taken = Taken{position,
                                  data.has_value() ? data->x() : 0.0,
                                  data.has_value() ? data->y() : 0.0,
                                  edgeX - a.x,
                                  edgeY - a.y,
                                  -1};
                    if (position < static_cast<int>(projected.size())) {
                        const std::optional<NearestSample> found = barSample(
                            projected[static_cast<std::size_t>(position)],
                            axes[static_cast<std::size_t>(position)], pane, *hit,
                            Point(edgeX, edgeY), a, alongY);
                        if (found.has_value()) {
                            taken = Taken{position,  found->x,  found->y,
                                          found->px, found->py, found->element};
                        }
                    }
                }
            }
            else {
                barHold_ = BarHold{};
            }
        }
    }
    else if (request.reading.has_value() && scene.message.empty()) {
        // PlotFrame.placeReading: the sample is what crosses over, not the
        // place it was drawn, and where it lands is this layout's own
        // arithmetic -- through the line's own axis when it has one, which is
        // the only place its curve is.
        const PinnedSample& sample = *request.reading;
        const int position = positionOf(sample.line);
        if (position >= 0) {
            const LineWindow& window = windows[static_cast<std::size_t>(position)];
            const double along =
                window.ownX
                    ? fractionOn(sample.x, window.xLow, window.xHigh, cx.logarithmic, cx.base)
                    : fractionOn(sample.x, cx.viewLow(), cx.viewHigh(), cx.logarithmic, cx.base);
            const double up =
                window.own
                    ? fractionOn(sample.y, window.low, window.high, window.logarithmic, cy.base)
                    : fractionOn(sample.y, cy.viewLow(), cy.viewHigh(), cy.logarithmic, cy.base);
            const bool flipped = settings_.flipped;
            taken = Taken{position, sample.x, sample.y, (flipped ? up : along) * a.width,
                          a.height - (flipped ? along : up) * a.height};
        }
    }
    if (taken.has_value() && (std::isnan(taken->px) || std::isnan(taken->py))) {
        // Pinned to what has no place here: no number, or none on this scale.
        taken.reset();
    }
    if (taken.has_value()) {
        taken->px = std::clamp(taken->px, -kFarMark, kFarMark);
        taken->py = std::clamp(taken->py, -kFarMark, kFarMark);
        Reading& reading = scene.reading;
        reading.valid = true;
        reading.line = drawn_[static_cast<std::size_t>(taken->position)].line;
        reading.x = taken->x;
        reading.y = taken->y;
        reading.at = Point(a.x + taken->px, a.y + taken->py);
        const LineSettings read = lineSettings(reading.line);
        const bool ownX = windows[static_cast<std::size_t>(taken->position)].ownX;
        const bool clock = (ownX ? read.xAxisClock : settings_.xClock) && !settings_.xLog;
        const auto xReading = [&](double value) {
            return pointed(clock ? clockText(value, 6, true) : readingText(value));
        };
        const auto yReading = [&](double value) { return pointed(readingText(value)); };
        reading.xText = taken->xRange.has_value() ? xReading(taken->xRange->low) + "\xE2\x80\x93" +
                                                        xReading(taken->xRange->high)
                                                  : xReading(taken->x);
        reading.yText = taken->yRange.has_value() ? yReading(taken->yRange->low) + "\xE2\x80\x93" +
                                                        yReading(taken->yRange->high)
                                                  : yReading(taken->y);
        if (std::isfinite(taken->mean)) {
            reading.yText += " (mean " + yReading(taken->mean) + ")";
        }
        reading.element = taken->element;
        if (read.colourByValue) {
            // A line on the colour axis reads as its value, wherever on it.
            taken->value = read.colourValue;
        }
        if (std::isfinite(taken->value)) {
            // Written as the colour bar writes its numbers, to the decimals its
            // span asks for.
            reading.value = taken->value;
            double low = 0.0;
            double high = 1.0;
            reading.valueText = pointed(
                colourWindow(low, high) ? axisLabel(taken->value, low, high, settings_.colourLog)
                                        : readingText(taken->value));
        }
        // Clipped to the pane, which answers every way the sample can be off
        // it at once: the rule through an x on screen stays, and the rule and
        // the ring at a y above the pane go, because what they mark is not
        // there to be marked.
        scene.over.push_back(filled(a.x, a.y + jsRound(taken->py), a.width, hairline, axisColour,
                                    Mark::Layer::Overlay, true));
        scene.over.push_back(filled(a.x + jsRound(taken->px), a.y, hairline, a.height, axisColour,
                                    Mark::Layer::Overlay, true));
        // The sample itself, ringed in the accent so the reader can see which
        // one was taken: as wide as a marker and its ring, the ring inside.
        Mark ring;
        ring.kind = Mark::Kind::Circle;
        ring.layer = Mark::Layer::Overlay;
        ring.clipped = true;
        ring.from = reading.at;
        ring.radius = (s.markerSize + s.accentWidth) / 2.0 - s.accentWidth / 2.0;
        ring.stroke = chrome.cursorInk;
        ring.width = s.accentWidth;
        scene.over.push_back(ring);
    }

    // --- the legend on the plot ------------------------------------------------
    // PlotOverlayLegend: a caption in a corner, part of the picture that
    // leaves -- so it names the lines rather than merely showing that there
    // are some. It names the first plotLegendRows of them and counts the
    // rest: a legend ten thousand rows tall is the picture replaced by a list
    // of what is in it. No wider than half the pane, with a name too long for
    // it cut in the middle, where a path keeps its two ends.
    if (settings_.legend && !scene.legend.empty()) {
        // As many rows as the style names, or as fit when it names none; and
        // never more than the height it may take holds, the last of those
        // then the count of the rest.
        const double row = std::ceil(measure_.height(TextRole::Legend)) + s.gapXS;
        const double tallest = s.legendHeight > 0.0 ? s.legendHeight * a.height
                               : s.legendRows <= 0  ? a.height - s.gapM * 2.0
                                                    : kInfinity;
        const std::size_t total = scene.legend.size();
        const std::size_t fit = std::isfinite(tallest)
                                    ? static_cast<std::size_t>(std::clamp(
                                          std::floor((tallest - s.gapS * 2.0) / std::max(row, 1.0)),
                                          0.0, static_cast<double>(total) + 1.0))
                                    : total + 1;
        std::size_t named =
            s.legendRows > 0 ? std::min(total, static_cast<std::size_t>(s.legendRows)) : total;
        if (named + (named < total ? 1 : 0) > fit) {
            named = fit > 0 ? fit - 1 : 0;
        }
        const std::size_t unnamed = total - named;
        std::string longest;
        for (std::size_t i = 0; i < named; ++i) {
            if (textLength(scene.legend[i].name) > textLength(longest)) {
                longest = scene.legend[i].name;
            }
        }
        const double wanted = s.gapM * 2.0 + s.legendSwatch + s.gapS +
                              std::ceil(measure_.width(longest, TextRole::Legend));
        // Reaching, a share of the figure, as far as from its left edge to the
        // pane's right: it reaches left, over the numbers, and never over the
        // pane's right edge.
        const double across = s.legendReach
                                  ? std::min(width_ * s.legendWidth, a.x + a.width - s.gapM * 2.0)
                                  : a.width * s.legendWidth;
        const double width = std::min(wanted, std::max(0.0, across));
        const double rows = static_cast<double>(named) + (unnamed > 0 ? 1.0 : 0.0);
        const double height = row * rows + s.gapS * 2.0;
        const bool atLeft = settings_.legendCorner == Corner::TopLeft ||
                            settings_.legendCorner == Corner::BottomLeft;
        const bool atTop =
            settings_.legendCorner == Corner::TopLeft || settings_.legendCorner == Corner::TopRight;
        // In the pane's corner -- or, reaching, as far left over the gutter as
        // a legend wider than the pane needs, and no further than the figure.
        double x = atLeft ? a.x + s.gapM : a.x + a.width - width - s.gapM;
        if (s.legendReach) {
            x = std::max(s.gapM, std::min(x, a.x + a.width - width - s.gapM));
        }
        scene.legendRect =
            PaneRect{x, atTop ? a.y + s.gapM : a.y + a.height - height - s.gapM, width, height};
        const PaneRect& box = scene.legendRect;
        scene.over.push_back(
            boxed(box, chrome.veil, chrome.legendEdge, hairline, Mark::Layer::Frame, s.radius));
        const double left = box.x + s.gapM;
        const double room = width - s.gapM * 2.0 - s.legendSwatch - s.gapS;
        for (std::size_t i = 0; i < named; ++i) {
            LegendEntry& entry = scene.legend[i];
            const double middle = box.y + s.gapS + row * static_cast<double>(i) + row / 2.0;
            entry.from = Point(left, middle);
            entry.to = Point(left + s.legendSwatch, middle);
            entry.textAt = Point(left + s.legendSwatch + s.gapS, middle);
            // A stroke of line rather than a block of colour, because what it
            // stands for is a stroke -- and for a scatter a dot, for the same
            // reason, as wide as a marker and its ring.
            if (entry.kind == LineKind::Points) {
                Mark dot;
                dot.kind = Mark::Kind::Circle;
                dot.layer = Mark::Layer::Frame;
                dot.from = Point(left + s.legendSwatch / 2.0, middle);
                dot.radius = (s.markerSize + s.accentWidth) / 2.0;
                dot.fill = entry.colour;
                // Of the scatter's shape, at the swatch's size whatever its
                // markers' size is: a legend is read at one size.
                Marker marker;
                marker.shape = entry.marker;
                marker.filled = entry.markerFilled;
                marker.radius = dot.radius;
                if (marker.shape != MarkerShape::Circle || !marker.filled) {
                    dot.kind = Mark::Kind::Marker;
                    dot.shape = marker.shape;
                    dot.width = markerEdgeFor(marker.radius, s.accentWidth);
                    dot.stroke = marker.stroked() ? entry.colour : clear;
                    dot.fill = marker.stroked() ? clear : entry.colour;
                }
                scene.over.push_back(dot);
            }
            else if (entry.kind == LineKind::Grid) {
                // A map is its colours: the ramp's, low, middle and high, as
                // three tiles.
                const std::vector<Rgba> stops = colourStops(settings_);
                const double tall = std::round(row * 0.6);
                const double third = s.legendSwatch / 3.0;
                for (int k = 0; k < 3; ++k) {
                    Rgba tile = rampColor(stops, static_cast<double>(k) / 2.0);
                    tile.alpha *= entry.colour.alpha;
                    scene.over.push_back(boxed(PaneRect{left + third * static_cast<double>(k),
                                                        middle - tall / 2.0, third, tall},
                                               tile, clear, 0.0, Mark::Layer::Frame, 0.0));
                }
            }
            else if (entry.kind == LineKind::Bins || entry.kind == LineKind::Band) {
                // A bar: filled as the bars are, and edged in the line's
                // colour as their outline is; a band's piece of area, filled
                // as it is and edged by nothing, as it is not.
                const bool bins = entry.kind == LineKind::Bins;
                const double tall = std::round(row * 0.6);
                Rgba filled = entry.colour;
                filled.alpha *= bins ? s.binFill : s.bandFill;
                scene.over.push_back(boxed(
                    PaneRect{left, middle - tall / 2.0, s.legendSwatch, tall}, filled,
                    bins ? entry.colour : clear, bins ? hairline : 0.0, Mark::Layer::Frame, 0.0));
            }
            else {
                // As heavy as the line where it is heavier than the accent,
                // and cut as the line is: into as many dashes, or dots, as fit
                // the swatch with the line's gap between them, and two at the
                // least.
                const LineSettings own = lineSettings(entry.line);
                const double thick = std::max(s.accentWidth, own.width);
                if (!own.valueColours.empty()) {
                    // Its colours, low to high, a tile each up to as many as
                    // are told apart on a swatch.
                    const std::size_t tiles = std::min<std::size_t>(own.valueColours.size(), 6);
                    const double wide = s.legendSwatch / static_cast<double>(tiles);
                    for (std::size_t k = 0; k < tiles; ++k) {
                        const std::size_t of =
                            tiles < 2 ? 0 : k * (own.valueColours.size() - 1) / (tiles - 1);
                        scene.over.push_back(boxed(PaneRect{left + wide * static_cast<double>(k),
                                                            middle - thick / 2.0, wide, thick},
                                                   own.valueColours[of].colour, clear, 0.0,
                                                   Mark::Layer::Frame, 0.0));
                    }
                }
                const bool dotted = own.dash == Dash::Dotted;
                const bool dashed =
                    own.dash != Dash::Solid || !source().dashedStretches(entry.line).empty();
                const double on = !dashed ? s.legendSwatch : dotted ? thick : s.dashLength;
                const double gap = dotted ? s.dotGap : s.dashGap;
                const int pieces =
                    !dashed ? 1
                            : static_cast<int>(std::clamp(
                                  (s.legendSwatch + gap) / std::max(on + gap, 1e-3), 2.0, 256.0));
                const double length =
                    (s.legendSwatch - gap * static_cast<double>(pieces - 1)) / pieces;
                for (int piece = own.valueColours.empty() ? 0 : pieces; piece < pieces; ++piece) {
                    scene.over.push_back(
                        boxed(PaneRect{left + static_cast<double>(piece) * (length + gap),
                                       middle - thick / 2.0, length, thick},
                              entry.colour, clear, 0.0, Mark::Layer::Frame,
                              dashed ? std::min(s.radius, length / 2.0) : s.radius));
                }
            }
            TextItem name;
            name.text = name.base = s.legendUnits
                                        ? elidedKeepingUnits(entry.name, room, TextRole::Legend)
                                        : elided(entry.name, room, TextRole::Legend, true);
            name.at = entry.textAt;
            name.down = TextItem::Align::Middle;
            name.role = TextRole::Legend;
            name.colour = chrome.text;
            scene.over.push_back(written(std::move(name)));
        }
        scene.legend.resize(named);
        if (unnamed > 0) {
            TextItem more;
            more.text = more.base = "+" + std::to_string(unnamed) + " more";
            more.at = Point(left, box.y + s.gapS + row * static_cast<double>(named) + row / 2.0);
            more.down = TextItem::Align::Middle;
            more.role = TextRole::Note;
            more.colour = chrome.faint;
            scene.over.push_back(written(std::move(more)));
        }
    }
    else {
        scene.legend.clear();
    }

    // --- the references' tags --------------------------------------------------
    // Placed now that the legend is, which they stay off, and painted where
    // the rest of the references are: over the lines, under the frame.
    std::vector<std::pair<int, PaneRect>> said;
    if (!tags.empty()) {
        TagCells cells = busy.value_or(TagCells(a));
        for (const Tag& tag : tags) {
            if (tag.place == Tag::Place::Around) {
                cells.take(tag.of, TagCells::Taken::Mark);
            }
        }
        if (scene.legendRect.width > 0.0) {
            cells.take(scene.legendRect, TagCells::Taken::Tag);
        }
        TagStyle look;
        look.height = std::ceil(measure_.height(TextRole::Note)) + 2.0 * s.gapXS;
        look.gap = s.gapXS;
        look.pad = s.gapS;
        look.radius = s.radius;
        look.width = [&](const std::string& text) { return measure_.width(text, TextRole::Note); };
        look.elided = [&](const std::string& text, double width) {
            return elided(text, width, TextRole::Note);
        };
        std::vector<Mark> marks;
        for (const PlacedTag& tag : placeTags(tags, a, cells, look, marks)) {
            said.emplace_back(tag.id, tag.box);
        }
        scene.over.insert(scene.over.begin() + static_cast<std::ptrdiff_t>(tagsAt),
                          std::make_move_iterator(marks.begin()),
                          std::make_move_iterator(marks.end()));
    }
    if (!request.picture) {
        tags_ = std::move(said);
    }

    // --- what the reading says, in the pane ------------------------------------
    // For a host with nowhere else to say it: the viewer prints it in the bar
    // under its plot and turns this off. On the veil the band's numbers stand
    // on, and in their face.
    if (scene.reading.valid && settings_.readout) {
        TextItem said;
        // A path is read by its name: a contour is named for its level, and
        // its x and y say only where on it the pointer is.
        const int read = positionOf(scene.reading.line);
        const bool named =
            read >= 0 && drawn_[static_cast<std::size_t>(read)].kind == LineKind::Path;
        said.text = said.base =
            (named ? source().name(scene.reading.line) + "   " : std::string()) + "x " +
            scene.reading.xText + "   y " + scene.reading.yText +
            (scene.reading.valueText.empty() ? std::string() : "   c " + scene.reading.valueText);
        said.role = TextRole::Tick;
        const ReadoutColours colours = readoutColours(settings_, chrome);
        said.colour = colours.ink;
        const double width = std::ceil(measure_.width(said.text, TextRole::Tick)) + s.gapXS * 2.0;
        const double height = std::ceil(measure_.height(TextRole::Tick)) + s.gapXS * 2.0;
        const PaneRect ground{a.x + s.gapM, a.y + s.gapM, width, height};
        said.at = Point(ground.x + width / 2.0, ground.y + height / 2.0);
        said.across = TextItem::Align::Middle;
        said.down = TextItem::Align::Middle;
        scene.over.push_back(
            boxed(ground, colours.ground, clear, 0.0, Mark::Layer::Overlay, s.radius, true));
        scene.over.push_back(written(std::move(said), Mark::Layer::Overlay, true));
    }

    // --- the band ------------------------------------------------------------------
    if (!request.picture && drag_ == Drag::Band && banding_) {
        // The band is clamped to the pane rather than merely clipped, because
        // its corners are what the numbers are read out of as well as what the
        // rectangle is drawn from: the band, the numbers beside it and the
        // window they get on release are one statement. A modifier takes one
        // direction, and the rectangle is then the pane's whole extent the
        // other way, which the numbers say nothing of: the zoom keeps it.
        scene.band = bandRectangle(a);
        scene.over.push_back(boxed(*scene.band, chrome.bandFill, chrome.bandEdge, s.accentWidth,
                                   Mark::Layer::Overlay, 0.0, true));
        if (settings_.bandReadout) {
            bandReadout(scene, lay);
        }
    }

    // --- the focus --------------------------------------------------------------
    // A ring over everything, a little wider than a selection's square, round
    // the element a host is on: it neither dims nor selects. Drawn where the
    // element is, through its line's own axis when it has one.
    if (settings_.focusLine >= 0 && settings_.focusElement >= 0 && scene.message.empty()) {
        const int k = positionOf(settings_.focusLine);
        const std::optional<Point> sample =
            k >= 0 ? source().sampleAt(settings_.focusLine, settings_.focusElement) : std::nullopt;
        if (sample) {
            const Point at = placeOn(k, pane, mapX(settings_.focusLine, sample->x()),
                                     mapY(settings_.focusLine, sample->y()));
            const Point centre(at.x() + a.x, at.y() + a.y);
            if (std::abs(centre.x()) <= kFarMark && std::abs(centre.y()) <= kFarMark) {
                const bool points = drawn_[static_cast<std::size_t>(k)].kind == LineKind::Points;
                Mark ring;
                ring.kind = Mark::Kind::Circle;
                ring.layer = Mark::Layer::Data;
                ring.clipped = true;
                ring.from = centre;
                ring.radius =
                    (points ? markerOf(settings_.focusLine, source().series(settings_.focusLine))
                                  .reach()
                            : s.markerSize / 2.0) +
                    4.5;
                ring.stroke = chrome.ink;
                ring.width = s.accentWidth;
                scene.over.push_back(ring);
            }
        }
    }

    // --- why there is nothing to see ---------------------------------------------
    if (!scene.message.empty()) {
        scene.messageTitle = "nothing on this scale";
    }
    if (!scene.message.empty() && settings_.paneMessage) {
        const std::vector<std::string> lines =
            wrapped(scene.message, std::max(1.0, a.width - 2.0 * s.gapL), TextRole::AxisName);
        const double line = measure_.height(TextRole::AxisName);
        const double top = a.y + a.height / 2.0 - line * static_cast<double>(lines.size()) / 2.0;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            TextItem said;
            said.text = said.base = lines[i];
            said.at = Point(a.x + a.width / 2.0, top + line * static_cast<double>(i));
            said.across = TextItem::Align::Middle;
            said.role = TextRole::AxisName;
            said.colour = chrome.ink;
            scene.over.push_back(written(std::move(said), Mark::Layer::Overlay));
        }
    }
    return scene;
}

PaneRect Figure::bandRectangle(const PaneRect& area) const
{
    const double left = std::clamp(std::min(pressed_.x(), last_.x()), area.x, area.x + area.width);
    const double right = std::clamp(std::max(pressed_.x(), last_.x()), area.x, area.x + area.width);
    const double top = std::clamp(std::min(pressed_.y(), last_.y()), area.y, area.y + area.height);
    const double bottom =
        std::clamp(std::max(pressed_.y(), last_.y()), area.y, area.y + area.height);
    // The strip runs along the data axis the keys named. Upright, x is the
    // full height and y the full width; flipped, those two trade places, so
    // the rectangle and the window stay one statement.
    const bool xAcross = !settings_.flipped;
    if (bandAxes_ == ZoomAxes::X) {
        return xAcross ? PaneRect{left, area.y, right - left, area.height}
                       : PaneRect{area.x, top, area.width, bottom - top};
    }
    if (bandAxes_ == ZoomAxes::Y) {
        return xAcross ? PaneRect{area.x, top, area.width, bottom - top}
                       : PaneRect{left, area.y, right - left, area.height};
    }
    return {left, top, right - left, bottom - top};
}

void Figure::bandReadout(Scene& scene, const Layout& lay) const
{
    // PlotBand.qml. The band on its own says *where* the reader is about to
    // look and nothing about *what* they are about to see. Somebody dragging
    // one over the second half of a pulse is choosing an interval, and the
    // interval is the thing they want written down: where the drag started,
    // where it has reached, and how wide and how tall it has become by now.
    // Those are the four numbers the axes are about to be set to.
    //
    // They are asked of the camera rather than worked out again -- dataXAt
    // and dataYAt are what zoomToRegion resolves the band itself with. A
    // second copy of that mapping would be a readout that can disagree with
    // the window it names.
    //
    // Where the numbers go is the rest of this, and one rule carries it:
    // **nothing is drawn over the band, over the pane's edge, over another
    // number, or under the pointer.** A coordinate is drawn at the corner it
    // names, pushed away from the band -- and past the cursor where that push
    // would go under it, because the corner that follows the pointer is the
    // one the reader is covering with their own hand. A length is drawn
    // against its own edge only where there is room for one, and the two that
    // measure the sides read along them. A length that does not fit is left
    // out rather than squeezed in: the corners are the reading, the lengths
    // are the subtraction between them, and the subtraction is what a crowded
    // pane can afford to lose.
    const FigureStyle& s = style_;
    const ReadoutColours colours =
        readoutColours(settings_, chromeFor(settings_.dark, settings_.paper));
    const PaneRect& a = lay.area;
    const CameraAxis& cx = camera_.x;
    const CameraAxis& cy = camera_.y;

    // The band in the pane's own pixels, clamped as the zoom clamps.
    const auto paneX = [&](double px) { return std::clamp(px - a.x, 0.0, a.width); };
    const auto paneY = [&](double py) { return std::clamp(py - a.y, 0.0, a.height); };
    const double startX = paneX(pressed_.x());
    const double startY = paneY(pressed_.y());
    const double endX = paneX(last_.x());
    const double endY = paneY(last_.y());
    const PaneRect bandRect{std::min(startX, endX), std::min(startY, endY), std::abs(endX - startX),
                            std::abs(endY - startY)};

    // ...and in the axes' own numbers. Both coordinates of each corner go to
    // both questions, because on a flipped pane x is read off the height.
    const double startValueX = camera_.dataXAt(pressed_.x(), pressed_.y());
    const double startValueY = camera_.dataYAt(pressed_.y(), pressed_.x());
    const double endValueX = camera_.dataXAt(last_.x(), last_.y());
    const double endValueY = camera_.dataYAt(last_.y(), last_.x());
    // Each number written by the axis it is on, which takes its decimals off
    // the span on screen: so these say what the ticks beneath them say, to
    // the same precision, and a reader zooming in is given digits as the
    // ticks close up.
    const auto xNumber = [&](double value) {
        return pointed(settings_.xClock && !settings_.xLog
                           ? clockLabel(value, cx.viewLow(), cx.viewHigh())
                           : axisLabel(value, cx.viewLow(), cx.viewHigh(), lay.xTicks.logarithmic));
    };
    const auto yNumber = [&](double value) {
        return pointed(axisLabel(value, cy.viewLow(), cy.viewHigh(), lay.yTicks.logarithmic));
    };
    // A corner is two numbers and a comma, or a semicolon where the numbers
    // have commas of their own -- only the x when there is no
    // common y axis, whose y is a different number on every line's own, and
    // only the y when there is no common x axis. And
    // only the axis the keys took, when they took one: of the other the band
    // is the whole pane, so what the pointer happens to be at along it is no
    // edge of the zoom, and written down it read as one.
    const bool namesX = lay.commonX && bandAxes_ != ZoomAxes::Y;
    const bool namesY = lay.common && bandAxes_ != ZoomAxes::X;
    const auto coordinate = [&](double x, double y) {
        const char* between = settings_.decimalComma ? "; " : ", ";
        return (namesX ? xNumber(x) : std::string()) + (namesX && namesY ? between : "") +
               (namesY ? yNumber(y) : std::string());
    };
    // A length carries U+2206 INCREMENT, so a lone number against an edge
    // does not read as one more coordinate -- and not U+0394, which the mono
    // face the viewer ships does not carry.
    const std::string increment = "\xE2\x88\x86";
    const std::string startText = coordinate(startValueX, startValueY);
    const std::string endText = coordinate(endValueX, endValueY);
    const std::string xSpan =
        lay.commonX ? increment + xNumber(std::abs(endValueX - startValueX)) : std::string();
    const std::string ySpan =
        lay.common ? increment + yNumber(std::abs(endValueY - startValueY)) : std::string();
    // The band's width is a length of whichever data axis runs across the
    // pane, which on a flipped one is y. A data axis the keys did not take
    // spans the full pane on screen; its delta is the current view extent,
    // not a chosen interval, and is left out.
    const ZoomAxes acrossAxis = settings_.flipped ? ZoomAxes::Y : ZoomAxes::X;
    const ZoomAxes upAxis = settings_.flipped ? ZoomAxes::X : ZoomAxes::Y;
    const std::string widthText =
        bandAxes_ != upAxis ? (settings_.flipped ? ySpan : xSpan) : std::string{};
    const std::string heightText =
        bandAxes_ != acrossAxis ? (settings_.flipped ? xSpan : ySpan) : std::string{};

    // The air between a number and whatever it is kept off: one distance for
    // the band, the pane's edge and another number, because they are one rule.
    const double gap = s.gapS;
    const auto boxFor = [&](const std::string& text) {
        return PaneRect{0.0, 0.0, std::ceil(measure_.width(text, TextRole::Tick)) + s.gapXS * 2.0,
                        std::ceil(measure_.height(TextRole::Tick)) + s.gapXS * 2.0};
    };
    // Clear of one another with the gap between them -- a little more than
    // not overlapping: two numbers a pixel apart read as one number twice as
    // long. Satisfied exactly at the gap.
    const auto clears = [&](const PaneRect& p, const PaneRect& q) {
        return p.x + p.width + gap <= q.x || q.x + q.width + gap <= p.x ||
               p.y + p.height + gap <= q.y || q.y + q.height + gap <= p.y;
    };
    const auto inside = [&](const PaneRect& box) {
        return box.x >= 0.0 && box.y >= 0.0 && box.x + box.width <= a.width &&
               box.y + box.height <= a.height;
    };
    // A cursor is drawn from its hotspot down and to the right, so a number
    // in that quadrant is one the reader is covering with what they are
    // pointing with -- the end corner, every time.
    const PaneRect pointer{endX, endY, s.pointerSize, s.pointerSize};
    const auto stands = [&](const PaneRect& box, std::initializer_list<PaneRect> avoid) {
        if (!inside(box)) {
            return false;
        }
        return std::all_of(avoid.begin(), avoid.end(),
                           [&](const PaneRect& other) { return clears(box, other); });
    };
    const auto clampTo = [](double value, double size, double extent) {
        return std::max(0.0, std::min(extent - size, value));
    };
    // A corner's number is pushed away from the band on both axes; where that
    // push is into the pointer's quadrant it is a pointer's width and the gap.
    // Four placements are tried in order and the first that stands clear is
    // taken: the preferred one, the same sliding the other way, and the two
    // that fold back over the corner -- which at the pane's edge is where one
    // of the pushes has room. A band drawn into the corner of the pane leaves
    // its own corner nowhere outside it to stand, and the number then stands
    // on the band, which is a veil and not a cover.
    const auto place = [&](double atX, double atY, double awayX, double awayY,
                           const PaneRect& size) {
        const double outX = awayX > 0.0 && awayY > 0.0 ? s.pointerSize + gap : gap;
        const double wantX = awayX < 0.0 ? atX - gap - size.width : atX + outX;
        const double wantY = awayY < 0.0 ? atY - gap - size.height : atY + gap;
        const double backX = awayX < 0.0 ? atX + gap : atX - gap - size.width;
        const double backY = awayY < 0.0 ? atY + gap : atY - gap - size.height;
        const auto at = [&](double x, double y) { return PaneRect{x, y, size.width, size.height}; };
        const PaneRect tries[] = {at(clampTo(wantX, size.width, a.width), wantY),
                                  at(wantX, clampTo(wantY, size.height, a.height)),
                                  at(clampTo(wantX, size.width, a.width), backY),
                                  at(backX, clampTo(wantY, size.height, a.height))};
        for (const PaneRect& tried : tries) {
            if (stands(tried, {bandRect, pointer})) {
                return tried;
            }
        }
        return at(clampTo(wantX, size.width, a.width), clampTo(wantY, size.height, a.height));
    };

    struct Placed
    {
        BandLabel label;
        PaneRect box;
    };
    std::vector<Placed> placed;
    // Diagonally opposite corners, so the two pushes are exact opposites --
    // which holds the two coordinates apart when the band is small enough
    // that they would otherwise meet.
    const double runsRight = endX >= startX ? 1.0 : -1.0;
    const double runsDown = endY >= startY ? 1.0 : -1.0;
    // Neither axis has a number to give: y alone, and an axis for each line.
    if (startText.empty()) {
        return;
    }
    const PaneRect startBox = place(startX, startY, -runsRight, -runsDown, boxFor(startText));
    const PaneRect endBox = place(endX, endY, runsRight, runsDown, boxFor(endText));
    placed.push_back(Placed{BandLabel{"start", startText, {}, 0.0}, startBox});
    placed.push_back(Placed{BandLabel{"end", endText, {}, 0.0}, endBox});

    // The lengths, on both of the band's x lines and both of its y lines,
    // because a reader measuring an edge is already looking at it -- offered
    // only where one fits between the two corners it measures, and kept only
    // where it is inside the pane and clear of the corners, which are placed
    // first and never give way.
    std::vector<Placed> candidates;
    const PaneRect widthSize = boxFor(widthText);
    const PaneRect written = boxFor(heightText);
    // The height reads along the side it measures, turned the quarter the y
    // axis's name is turned by -- and the two turned opposite ways, so each
    // letter's top faces away from the band: a pair on either side of one
    // rectangle reads as one when each is the other reflected. Turned, it
    // costs a line's height beside the band and its length along it.
    const PaneRect heightSize{0.0, 0.0, written.height, written.width};
    const double midX = bandRect.x + bandRect.width / 2.0;
    const double midY = bandRect.y + bandRect.height / 2.0;
    if (!widthText.empty() && widthSize.width <= bandRect.width) {
        candidates.push_back(
            Placed{BandLabel{"widthAbove", widthText, {}, 0.0},
                   PaneRect{midX - widthSize.width / 2.0, bandRect.y - gap - widthSize.height,
                            widthSize.width, widthSize.height}});
        candidates.push_back(
            Placed{BandLabel{"widthBelow", widthText, {}, 0.0},
                   PaneRect{midX - widthSize.width / 2.0, bandRect.y + bandRect.height + gap,
                            widthSize.width, widthSize.height}});
    }
    if (!heightText.empty() && heightSize.height <= bandRect.height) {
        candidates.push_back(
            Placed{BandLabel{"heightLeft", heightText, {}, -90.0},
                   PaneRect{bandRect.x - gap - heightSize.width, midY - heightSize.height / 2.0,
                            heightSize.width, heightSize.height}});
        candidates.push_back(
            Placed{BandLabel{"heightRight", heightText, {}, 90.0},
                   PaneRect{bandRect.x + bandRect.width + gap, midY - heightSize.height / 2.0,
                            heightSize.width, heightSize.height}});
    }
    // Each delta is placed at most once: the first side that is inside the
    // pane and clear of both corners. Two labels for the same span read as
    // one label shown twice.
    bool placedWidth = false;
    bool placedHeight = false;
    for (const Placed& candidate : candidates) {
        const bool isWidth = candidate.label.key.starts_with("width");
        if ((isWidth && placedWidth) || (!isWidth && placedHeight)) {
            continue;
        }
        if (inside(candidate.box) && clears(candidate.box, startBox) &&
            clears(candidate.box, endBox)) {
            placed.push_back(candidate);
            (isWidth ? placedWidth : placedHeight) = true;
        }
    }

    // Drawn on the veil, in whole pixels: a line of ten-pixel type laid out
    // on a half pixel is a line of blurred type.
    for (Placed& one : placed) {
        BandLabel label = one.label;
        label.box = PaneRect{a.x + one.box.x, a.y + one.box.y, one.box.width, one.box.height};
        const PaneRect drawn{a.x + jsRound(one.box.x), a.y + jsRound(one.box.y), one.box.width,
                             one.box.height};
        Mark ground;
        ground.kind = Mark::Kind::Box;
        ground.layer = Mark::Layer::Overlay;
        ground.clipped = true;
        ground.from = Point(drawn.x, drawn.y);
        ground.to = Point(drawn.x + drawn.width, drawn.y + drawn.height);
        ground.fill = colours.ground;
        ground.stroke = Rgba::of(0.0, 0.0, 0.0, 0.0);
        ground.radius = s.radius;
        scene.over.push_back(ground);
        Mark text;
        text.kind = Mark::Kind::Text;
        text.layer = Mark::Layer::Overlay;
        text.clipped = true;
        text.text.text = text.text.base = label.text;
        text.text.at = Point(drawn.x + drawn.width / 2.0, drawn.y + drawn.height / 2.0);
        text.text.across = TextItem::Align::Middle;
        text.text.down = TextItem::Align::Middle;
        text.text.role = TextRole::Tick;
        text.text.colour = colours.ink;
        text.text.turn = label.turn;
        text.text.raise = s.exponentRaise;
        text.from = text.text.at;
        scene.over.push_back(std::move(text));
        scene.bandLabels.push_back(std::move(label));
    }
}

namespace {

/// A UTF-8 string cut into its code points, so an ellipsis is never put in the
/// middle of one.
std::vector<std::string> codePoints(const std::string& text)
{
    std::vector<std::string> points;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80        ? 1
                                   : lead >> 5 == 0x6 ? 2
                                   : lead >> 4 == 0xE ? 3
                                                      : 4;
        points.push_back(text.substr(i, length));
        i += length;
    }
    return points;
}

} // namespace

std::string Figure::elided(const std::string& text, double width, TextRole role, bool middle) const
{
    if (measure_.width(text, role) <= width) {
        return text;
    }
    // As many code points as fit with the ellipsis, from the start -- or half
    // from each end, the start's half the larger, as Qt keeps a path's two
    // ends.
    const std::string ellipsis = "\xE2\x80\xA6";
    const std::vector<std::string> points = codePoints(text);
    const auto keep = [&](std::size_t count) {
        std::string out;
        const std::size_t front = middle ? (count + 1) / 2 : count;
        for (std::size_t i = 0; i < front; ++i) {
            out += points[i];
        }
        out += ellipsis;
        if (middle) {
            for (std::size_t i = points.size() - (count - front); i < points.size(); ++i) {
                out += points[i];
            }
        }
        return out;
    };
    std::size_t low = 0;
    std::size_t high = points.size();
    while (low < high) {
        const std::size_t mid = (low + high + 1) / 2;
        if (measure_.width(keep(mid), role) <= width) {
            low = mid;
        }
        else {
            high = mid - 1;
        }
    }
    return keep(low);
}

std::string Figure::elidedKeepingUnits(const std::string& text, double width, TextRole role) const
{
    // A name is what tells two hundred runs apart, and its units are what
    // tells what it is: `run_0001 [m]` cut in the middle to `run…[m]` keeps
    // both ends and loses both.
    const std::size_t open = text.rfind(" [");
    if (measure_.width(text, role) <= width || text.empty() || text.back() != ']' ||
        open == std::string::npos || open == 0) {
        return elided(text, width, role, true);
    }
    const std::string units = text.substr(open);
    const double room = width - measure_.width(units, role);
    if (measure_.width(units, role) > width / 2.0 || room <= 0.0) {
        return elided(text, width, role, true);
    }
    return elided(text.substr(0, open), room, role, true) + units;
}

std::vector<std::string> Figure::wrapped(const std::string& text, double width, TextRole role) const
{
    // Word by word, as a toolkit wraps a paragraph: a word that fits on the
    // line goes on it, and one that does not starts the next.
    std::vector<std::string> lines;
    std::string line;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t space = text.find(' ', at);
        const std::size_t ends = space == std::string::npos ? text.size() : space;
        const std::string word = text.substr(at, ends - at);
        at = ends + (space == std::string::npos ? 0 : 1);
        if (word.empty()) {
            continue;
        }
        const std::string longer = line.empty() ? word : line + " " + word;
        if (!line.empty() && measure_.width(longer, role) > width) {
            lines.push_back(line);
            line = word;
        }
        else {
            line = longer;
        }
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

// --- gestures -------------------------------------------------------------------

std::string Figure::xNumber(double value)
{
    refresh();
    const Layout lay = layout();
    return pointed(
        settings_.xClock && !settings_.xLog
            ? clockLabel(value, camera_.x.viewLow(), camera_.x.viewHigh())
            : axisLabel(value, camera_.x.viewLow(), camera_.x.viewHigh(), lay.xTicks.logarithmic));
}

std::string Figure::yNumber(double value)
{
    refresh();
    const Layout lay = layout();
    return pointed(
        axisLabel(value, camera_.y.viewLow(), camera_.y.viewHigh(), lay.yTicks.logarithmic));
}

int Figure::lineAt(double px, double py, double reach)
{
    const std::optional<Picked> picked = pointAt(px, py, reach);
    return picked.has_value() ? picked->line : -1;
}

std::optional<Figure::Seen> Figure::seenOn(int line) const
{
    Seen seen{Span{camera_.viewMinX(), camera_.viewMaxX()},
              Span{camera_.viewMinY(), camera_.viewMaxY()}, settings_.yLog};
    if (line >= 0) {
        const int k = positionOf(line);
        if (k < 0) {
            return std::nullopt;
        }
        const LineWindow window = windowOf(k);
        if (window.ownX) {
            seen.x = Span{window.xLow, window.xHigh};
        }
        if (window.own) {
            seen.y = Span{window.low, window.high};
            seen.yLog = window.logarithmic;
        }
    }
    return seen;
}

std::optional<std::array<Span, 2>> Figure::lineView(int line)
{
    refresh();
    const std::optional<Seen> seen = seenOn(line);
    if (!seen.has_value()) {
        return std::nullopt;
    }
    return std::array<Span, 2>{seen->x, seen->y};
}

std::optional<Point> Figure::dataAt(double px, double py, int line)
{
    refresh();
    camera_.area = layout().area;
    const PaneRect& a = camera_.area;
    const std::optional<Seen> seen = seenOn(line);
    if (!(a.width > 0.0) || !(a.height > 0.0) || !seen.has_value()) {
        return std::nullopt;
    }
    // The fraction along x and up y, before the pane was turned.
    const double right = (px - a.x) / a.width;
    const double down = (py - a.y) / a.height;
    const double alongX = settings_.flipped ? 1.0 - down : right;
    const double upY = settings_.flipped ? right : 1.0 - down;
    return Point(valueAlong(seen->x.low, seen->x.high, alongX, settings_.xLog, settings_.xLogBase),
                 valueAlong(seen->y.low, seen->y.high, upY, seen->yLog, settings_.yLogBase));
}

std::optional<Point> Figure::pixelAt(double x, double y, int line)
{
    refresh();
    camera_.area = layout().area;
    const PaneRect& a = camera_.area;
    const std::optional<Seen> seen = seenOn(line);
    if (!seen.has_value() || !std::isfinite(x) || !std::isfinite(y) ||
        (settings_.xLog && !(x > 0.0)) || (seen->yLog && !(y > 0.0))) {
        return std::nullopt;
    }
    const double alongX =
        fractionOn(x, seen->x.low, seen->x.high, settings_.xLog, settings_.xLogBase);
    const double upY = fractionOn(y, seen->y.low, seen->y.high, seen->yLog, settings_.yLogBase);
    if (settings_.flipped) {
        return Point(a.x + upY * a.width, a.y + (1.0 - alongX) * a.height);
    }
    return Point(a.x + alongX * a.width, a.y + (1.0 - upY) * a.height);
}

std::optional<Picked> Figure::pointAt(double px, double py, double reach, bool pointsOnly)
{
    if (!isPlace(px, py)) {
        return std::nullopt;
    }
    refresh();
    const Layout lay = layout();
    camera_.area = lay.area;
    const PlotView pane = paneView(lay);
    source().setPaneColumns(
        columnsOf((settings_.flipped ? lay.area.height : lay.area.width) * pixelRatio_));
    tellView();
    const double x = px - lay.area.x;
    const double y = py - lay.area.y;
    // A dot that covers the pointer is what is under it, the last drawn of any
    // -- later lines are drawn over earlier ones; failing that, whatever is
    // nearest, a later line winning a tie as it is drawn over.
    std::optional<Picked> best;
    double bestDistance = reach * reach;
    bool covered = false;
    std::vector<int> order(drawn_.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const auto rank = [&](int at) {
            const LineSettings own = lineSettings(drawn_[static_cast<std::size_t>(at)].line);
            return own.emphasised || own.front ? 2 : own.pickable ? 0 : 1;
        };
        return rank(a) < rank(b);
    });
    for (const int k : order) {
        const int index = drawn_[static_cast<std::size_t>(k)].line;
        if (!lineSettings(index).pickable) {
            continue;
        }
        if (drawn_[k].kind == LineKind::Points) {
            const PointTree* tree = nullptr;
            const std::optional<PointPick> pick =
                pickAt(static_cast<int>(k), pane, x, y, reach, &tree);
            if (!pick.has_value()) {
                continue;
            }
            const double distance = pick->distance * pick->distance;
            if (pick->covers || (!covered && distance <= bestDistance)) {
                covered = covered || pick->covers;
                bestDistance = distance;
                best = Picked{index, tree->element[pick->slot], mapX(index, tree->x[pick->slot]),
                              mapY(index, tree->y[pick->slot])};
            }
            continue;
        }
        if (pointsOnly || covered) {
            continue;
        }
        if (shaped(drawn_[k].kind)) {
            const std::optional<ShapePick> pick = pickShape(static_cast<int>(k), pane, x, y);
            if (!pick.has_value()) {
                continue;
            }
            const double distance = pick->distance * pick->distance;
            if (pick->covers || distance <= bestDistance) {
                covered = pick->covers;
                bestDistance = pick->covers ? 0.0 : distance;
                best = Picked{index, pick->element, pick->x, pick->y};
            }
            continue;
        }
        PlotLine line = source().drawLine(index);
        const LineWindow window = windowOf(static_cast<int>(k));
        drawnIn(line, window);
        PlotAxis axis = source().drawAxis(index);
        TransformCopy copy;
        applyLineTransform(index, line, axis, copy);
        const std::optional<NearestSample> found = nearestSample(
            std::span<const PlotLine>(&line, 1), std::span<const PlotAxis>(&axis, 1), pane, x, y);
        if (!found.has_value()) {
            continue;
        }
        const double dx = found->px - x;
        const double dy = found->py - y;
        if (dx * dx + dy * dy <= bestDistance) {
            bestDistance = dx * dx + dy * dy;
            best = Picked{index, found->element, found->x, found->y};
        }
    }
    if (!pointsOnly && !covered) {
        if (const std::optional<std::array<double, 5>> hit = barAt(px, py)) {
            const int line = static_cast<int>((*hit)[0]);
            const bool alongY = !settings_.flipped;
            const double low = alongY ? (*hit)[3] : (*hit)[1];
            const double high = alongY ? (*hit)[4] : (*hit)[2];
            const double pointer = alongY ? py : px;
            const double edge = std::abs(pointer - high) < std::abs(pointer - low) ? high : low;
            const double edgeX = alongY ? px : edge;
            const double edgeY = alongY ? edge : py;
            const int position = positionOf(line);
            if (position >= 0) {
                PlotLine drawn = source().drawLine(line);
                const LineWindow window = windowOf(position);
                drawnIn(drawn, window);
                PlotAxis axis = source().drawAxis(line);
                TransformCopy copy;
                applyLineTransform(line, drawn, axis, copy);
                const std::optional<NearestSample> found =
                    barSample(drawn, axis, pane, BarHit{line, (*hit)[1], (*hit)[2], (*hit)[3], (*hit)[4]},
                              Point(edgeX, edgeY), lay.area, alongY);
                if (found.has_value()) {
                    best = Picked{line, found->element, found->x, found->y};
                }
                else if (const std::optional<Point> data = dataAt(edgeX, edgeY, line)) {
                    best = Picked{line, -1, data->x(), data->y()};
                }
            }
        }
    }
    return best;
}

std::optional<std::array<double, 5>> Figure::barAt(double px, double py)
{
    if (pickStamp_ == 0 || pickStamp_ != linesGeneration()) {
        return std::nullopt;
    }
    std::optional<BarHit> hit;
    for (const PickBars& drawn : pickBars_) {
        DrawnLine line;
        line.line = drawn.line;
        line.bars = drawn.bars;
        if (const std::optional<BarHit> one = barIn(line, px, py)) {
            hit = one;
        }
    }
    if (!hit.has_value()) {
        return std::nullopt;
    }
    return std::array<double, 5>{static_cast<double>(hit->line), hit->x0, hit->x1, hit->y0, hit->y1};
}

void Figure::scaleLine(int line, double py, double factor)
{
    // The value under the pointer stays under it, and the next pan, wheel or
    // band takes the same share of this line's window as of every other.
    const int position = positionOf(line);
    if (position < 0 || !(factor > 0.0) || !std::isfinite(factor)) {
        return;
    }
    if (drawn_.size() < 2) {
        return; // a lone line's axis is the common one, and the wheel moves it
    }
    // A line on the common axis is drawn in exactly the window a moved one
    // with a scale of one and no shift would have, so that is what is scaled.
    const LineWindow window = windowOf(position, true);
    ensureLine(line);
    LineSettings& held = lines_[static_cast<std::size_t>(line)];
    const double base = settings_.yLogBase;
    const double low = axisPosition(window.low, window.logarithmic, base);
    const double high = axisPosition(window.high, window.logarithmic, base);
    const PaneRect& a = camera_.area;
    const double up = settings_.flipped ? (py - a.x) / a.width : 1.0 - (py - a.y) / a.height;
    const double held_ = low + std::clamp(up, 0.0, 1.0) * (high - low);
    const double span = (high - low) / factor;
    const double nextLow = held_ - std::clamp(up, 0.0, 1.0) * span;
    const double bottom = window.fixed ? 0.0 : commonFraction(camera_.viewMinY());
    const double top = window.fixed ? 1.0 : commonFraction(camera_.viewMaxY());
    if (!(top > bottom)) {
        return;
    }
    const double homeSpan = span / (top - bottom);
    const double homeLow = nextLow - bottom * homeSpan;
    const double baseSpan = window.baseHigh - window.baseLow;
    const double centre = (window.baseLow + window.baseHigh) / 2.0;
    if (!(homeSpan > 0.0) || !(baseSpan > 0.0)) {
        return;
    }
    held.scale = std::clamp(baseSpan / homeSpan, 1e-12, 1e12);
    held.shift = within(homeLow + homeSpan / 2.0 - centre, -kFarthest, kFarthest, 0.0);
}

void Figure::shiftLine(int line, double pixels)
{
    const int position = positionOf(line);
    if (position < 0 || drawn_.size() < 2) {
        return;
    }
    const LineWindow window = windowOf(position, true);
    const double base = settings_.yLogBase;
    const double span = axisPosition(window.high, window.logarithmic, base) -
                        axisPosition(window.low, window.logarithmic, base);
    const PaneRect& a = camera_.area;
    const double extent = settings_.flipped ? a.width : a.height;
    if (!(extent > 0.0)) {
        return;
    }
    ensureLine(line);
    LineSettings& held = lines_[static_cast<std::size_t>(line)];
    // Down the pane moves the line down, which is its window moving up; across
    // a flipped one, right moves it right.
    held.shift = within(held.shift + (settings_.flipped ? -pixels : pixels) / extent * span,
                        -kFarthest, kFarthest, 0.0);
}

void Figure::holdSideAxes()
{
    for (const Drawn& line : drawn_) {
        const int key = axisKeyOf(line.line);
        if (key == 0) {
            continue;
        }
        AxisHold& hold = axisHolds_[key];
        if (hold.held) {
            continue;
        }
        const LineSettings own = lineSettings(line.line);
        hold.held = true;
        hold.bottom = own.axisFixed ? 0.0 : commonFraction(camera_.viewMinY());
        hold.top = own.axisFixed ? 1.0 : commonFraction(camera_.viewMaxY());
    }
}

void Figure::panYAxis(int group, double pixels)
{
    if (!std::isfinite(pixels)) {
        return;
    }
    touched();
    refresh();
    camera_.area = layout().area;
    if (group == 0) {
        holdSideAxes();
        camera_.panBy(0.0, pixels);
        source().clearFocus();
        return;
    }
    const std::vector<int> members = linesOnAxis(group);
    if (members.empty()) {
        return;
    }
    const int key = axisKeyOf(members.front());
    AxisHold& hold = axisHolds_[key];
    if (!hold.held) {
        const LineSettings own = lineSettings(members.front());
        hold.held = true;
        hold.bottom = own.axisFixed ? 0.0 : commonFraction(camera_.viewMinY());
        hold.top = own.axisFixed ? 1.0 : commonFraction(camera_.viewMaxY());
    }
    const double extent = settings_.flipped ? camera_.area.width : camera_.area.height;
    if (!(extent > 0.0) || !(hold.top > hold.bottom)) {
        return;
    }
    const double delta = pixels / extent * (hold.top - hold.bottom);
    hold.bottom += delta;
    hold.top += delta;
    source().clearFocus();
}

void Figure::panXAxis(double pixels)
{
    if (!std::isfinite(pixels)) {
        return;
    }
    touched();
    refresh();
    camera_.area = layout().area;
    camera_.panBy(pixels, 0.0);
    source().clearFocus();
}

void Figure::scaleYAxis(int group, double py, double factor)
{
    if (!std::isfinite(py) || !(factor > 0.0) || !std::isfinite(factor)) {
        return;
    }
    touched();
    refresh();
    camera_.area = layout().area;
    const std::vector<int> members = linesOnAxis(group);
    if (members.empty()) {
        return;
    }
    const int position = positionOf(members.front());
    if (position < 0) {
        return;
    }
    const LineWindow window = windowOf(position, true);
    const double base = settings_.yLogBase;
    const double low = axisPosition(window.low, window.logarithmic, base);
    const double high = axisPosition(window.high, window.logarithmic, base);
    const PaneRect& a = camera_.area;
    const double up = settings_.flipped ? (py - a.x) / a.width : 1.0 - (py - a.y) / a.height;
    const double held = low + std::clamp(up, 0.0, 1.0) * (high - low);
    const double span = (high - low) / factor;
    const double nextLow = held - std::clamp(up, 0.0, 1.0) * span;
    const int key = axisKeyOf(members.front());
    double bottom = window.fixed ? 0.0 : commonFraction(camera_.viewMinY());
    double top = window.fixed ? 1.0 : commonFraction(camera_.viewMaxY());
    if (!window.fixed && key != 0) {
        if (const auto found = axisHolds_.find(key);
            found != axisHolds_.end() && found->second.held) {
            bottom = found->second.bottom;
            top = found->second.top;
        }
    }
    if (!(top > bottom)) {
        return;
    }
    const double homeSpan = span / (top - bottom);
    const double homeLow = nextLow - bottom * homeSpan;
    const double baseSpan = window.baseHigh - window.baseLow;
    const double centre = (window.baseLow + window.baseHigh) / 2.0;
    if (!(homeSpan > 0.0) || !(baseSpan > 0.0)) {
        return;
    }
    const double scale = std::clamp(baseSpan / homeSpan, 1e-12, 1e12);
    const double shift = within(homeLow + homeSpan / 2.0 - centre, -kFarthest, kFarthest, 0.0);
    for (const int line : members) {
        ensureLine(line);
        LineSettings& settings = lines_[static_cast<std::size_t>(line)];
        settings.scale = scale;
        settings.shift = shift;
    }
}

// A pointer that is nowhere -- a toolkit's before it has found one -- makes no
// gesture: a pan by it would leave the view nowhere for good. Only letting go
// is still that, or the drag would go on without a button.

void Figure::wheel(double px, double py, double angleDelta, Modifiers modifiers)
{
    if (!isPlace(px, py) || !std::isfinite(angleDelta)) {
        return;
    }
    touched();
    refresh();
    const Layout lay = layout();
    camera_.area = lay.area;
    if (!reason().empty()) {
        return; // a pane explaining why it cannot draw takes no gestures
    }
    if (!takesWheel(modifiers)) {
        return; // the page's, which the host leaves it to
    }
    const double factor = std::pow(1.25, angleDelta / 120.0);
    if (modifiers.alt && modifiers.control && settings_.lineGestures) {
        const int line = lineAt(px, py);
        if (line >= 0) {
            scaleLine(line, settings_.flipped ? px : py, factor);
        }
        return;
    }
    if (!settings_.viewGestures) {
        return;
    }
    // Where the zoom is heading goes to the lines before the window it makes
    // does (PlotSurface.pushZoomFocus), so that whatever is read for it is read
    // towards the pointer.
    // Under WheelZoom::Control, Control is what lets the wheel in, and it is
    // read no further: Control is both axes, and Shift with it is one axis --
    // across the pane in the viewer's reading, data y when zoomModifiers is
    // keycaps.
    const bool keycaps = settings_.zoomModifiers == ZoomModifiers::Keycaps;
    const ZoomAxes axes =
        settings_.wheelZoom == WheelZoom::Control
            ? (modifiers.shift ? (keycaps ? ZoomAxes::Y : ZoomAxes::X) : ZoomAxes::Both)
            : zoomAxesFor(modifiers.shift, modifiers.control, keycaps);
    if (const std::optional<GestureFocus> focus = camera_.zoomAt(px, py, factor, axes, !keycaps)) {
        source().focus(*focus);
    }
}

bool Figure::takesWheel(Modifiers modifiers) const
{
    // A page of figures that scrolls is a page the wheel cannot scroll while
    // every figure under the pointer takes it as a zoom (egui_plot's
    // allow_scroll). So a host asks first, and hands over only what is the
    // figure's.
    bool figures = true;
    switch (settings_.wheelZoom) {
    case WheelZoom::Never:
        figures = false;
        break;
    case WheelZoom::Control:
        figures = modifiers.control;
        break;
    case WheelZoom::Always:
        break;
    }
    // ...and only what it does something with: a line scaled, or the view
    // zoomed while the view is the figure's to move.
    const bool scalesLine = modifiers.alt && modifiers.control && settings_.lineGestures;
    return figures && (scalesLine || settings_.viewGestures);
}

void Figure::press(double px, double py, Button button, Modifiers modifiers)
{
    if (!isPlace(px, py)) {
        return;
    }
    touched();
    refresh();
    camera_.area = layout().area;
    pressed_ = last_ = pointerAt(px, py);
    pointer_ = pressed_;
    moved_ = false;
    banding_ = false;
    selecting_ = false;
    adding_ = false;
    controlClick_ = false;
    dragLine_ = -1;
    // What a double click puts back is what its own first click changed, and
    // nothing older.
    beforeClick_.reset();
    // With Shift, the band is a selection of what it holds rather than a
    // window to zoom to -- while there is a scatter to select from -- and is
    // drawn with the button bandButton names.
    const Button selectsWith =
        settings_.bandButton == BandButton::Left ? Button::Left : Button::Right;
    // keycaps: Shift and Control name the axes of a right-drag zoom, the same
    // keys the wheel uses, so that drag is a band and not a selection. A point
    // is chosen with the left button. The viewer's reading keeps Shift and the
    // band button as a selection while there is a scatter to select from.
    const bool axisZoom =
        settings_.zoomModifiers == ZoomModifiers::Keycaps && button == Button::Right;
    if (!axisZoom && button == selectsWith && modifiers.shift && settings_.pointGestures &&
        anySelectable()) {
        drag_ = Drag::Band;
        bandWith_ = button;
        selecting_ = true;
        adding_ = modifiers.control;
        return;
    }
    if (button == Button::Right) {
        drag_ = settings_.viewGestures ? Drag::Band : Drag::None;
        bandWith_ = button;
        return;
    }
    if (settings_.lineGestures &&
        (button == Button::Middle || (button == Button::Left && modifiers.alt))) {
        dragLine_ = lineAt(px, py);
        drag_ = dragLine_ >= 0 ? Drag::Line : Drag::None;
        return;
    }
    controlClick_ = modifiers.control && settings_.lineGestures;
    drag_ = Drag::Pan;
}

void Figure::move(double px, double py, Modifiers modifiers)
{
    if (!isPlace(px, py)) {
        return;
    }
    const Point at = pointerAt(px, py);
    px = at.x();
    py = at.y();
    if (drag_ != Drag::None) {
        touched();
    }
    else if (pointer_ != at) {
        ++pointerVersion_;
    }
    pointer_ = at;
    if (drag_ == Drag::None) {
        return;
    }
    const double dx = px - last_.x();
    const double dy = py - last_.y();
    moved_ = moved_ || std::abs(px - pressed_.x()) > 2.0 || std::abs(py - pressed_.y()) > 2.0;
    banding_ =
        banding_ || (drag_ == Drag::Band && (std::abs(px - pressed_.x()) > style_.dragDistance ||
                                             std::abs(py - pressed_.y()) > style_.dragDistance));
    if (drag_ == Drag::Band) {
        // A selection is the rectangle drawn. A zoom band is that rectangle
        // too, unless keycaps, where the keys name one data axis and the band
        // is the strip along it.
        const bool keycaps = settings_.zoomModifiers == ZoomModifiers::Keycaps;
        bandAxes_ = keycaps && !selecting_ ? zoomAxesFor(modifiers.shift, modifiers.control, true)
                                           : ZoomAxes::Both;
    }
    if (drag_ == Drag::Pan && settings_.viewGestures) {
        camera_.panBy(dx, dy);
        // A drag has nowhere it is heading (PlotSurface.panBy).
        source().clearFocus();
    }
    else if (drag_ == Drag::Line) {
        refresh();
        shiftLine(dragLine_, settings_.flipped ? dx : dy);
    }
    last_ = at;
}

void Figure::release(double px, double py, Button button, Modifiers modifiers)
{
    touched();
    last_ = isPlace(px, py) ? pointerAt(px, py) : last_;
    px = last_.x();
    py = last_.y();
    if (drag_ == Drag::Band && button == bandWith_ && selecting_) {
        drag_ = Drag::None;
        const bool drawn = banding_;
        banding_ = false;
        selecting_ = false;
        if (drawn) {
            refresh();
            camera_.area = layout().area;
            selectBand(pressed_, last_, adding_);
        }
        else if (bandWith_ == Button::Left && settings_.pointClicks) {
            // A left band begins as Shift and a click, which is what it was:
            // the point under it added or taken out.
            refresh();
            selectClick(px, py, true);
        }
        return;
    }
    if (drag_ == Drag::Band && button == Button::Right) {
        drag_ = Drag::None;
        banding_ = false;
        // A stated region is a reader who has already said where they are
        // going, so it is said to the lines too (PlotSurface.zoomToRegion).
        // The viewer's band takes both axes. keycaps uses the keys the wheel
        // uses, and they name data axes.
        const bool keycaps = settings_.zoomModifiers == ZoomModifiers::Keycaps;
        const ZoomAxes axes =
            keycaps ? zoomAxesFor(modifiers.shift, modifiers.control, true) : ZoomAxes::Both;
        std::optional<GestureFocus> focus;
        if (camera_.zoomToRegion(pressed_.x(), pressed_.y(), px, py, axes, &focus) &&
            focus.has_value()) {
            source().focus(*focus);
        }
        return;
    }
    if (drag_ == Drag::Pan && controlClick_ && !moved_) {
        drag_ = Drag::None;
        banding_ = false;
        const int line = lineAt(px, py);
        if (line >= 0) {
            // Put back: on the common axis, unmoved and unscaled.
            ensureLine(line);
            LineSettings& held = lines_[static_cast<std::size_t>(line)];
            held.scale = 1.0;
            held.shift = 0.0;
        }
        return;
    }
    if (drag_ == Drag::Pan && !moved_ && button == Button::Left && settings_.pointGestures &&
        settings_.pointClicks) {
        // A click: the point under it, or with Shift that point added or taken
        // out -- and a click on nothing clears what is selected.
        drag_ = Drag::None;
        banding_ = false;
        refresh();
        selectClick(px, py, modifiers.shift);
        return;
    }
    drag_ = Drag::None;
    banding_ = false;
}

void Figure::doubleClick(double px, double py, Button button)
{
    if (!isPlace(px, py)) {
        return;
    }
    touched();
    // On a point, under DoubleClick::Empty, it is the host's -- "open this" --
    // and both its clicks stand: the view stays, and so does what the first
    // selected.
    if (button == Button::Left && settings_.doubleClick == DoubleClick::Empty &&
        pointAt(px, py, 12.0, true).has_value()) {
        drag_ = Drag::None;
        banding_ = false;
        beforeClick_.reset();
        return;
    }
    // Without view gestures there is no fit to undo the first click for: the
    // double click is two clicks, and the host's.
    if (button == Button::Left && settings_.viewGestures) {
        drag_ = Drag::None;
        banding_ = false;
        // Its first click was a click and selected what it fell on; a double
        // click is a reset of the view, and leaves the selection as it was.
        if (beforeClick_.has_value()) {
            selections_ = std::move(*beforeClick_);
            beforeClick_.reset();
            ++selectionVersion_;
        }
        resetView();
    }
}

void Figure::hover(double px, double py)
{
    if (!isPlace(px, py)) {
        return;
    }
    const Point at = pointerAt(px, py);
    if (pointer_ != at) {
        ++pointerVersion_;
    }
    pointer_ = at;
}

void Figure::leave()
{
    if (pointer_.has_value()) {
        ++pointerVersion_;
    }
    pointer_.reset();
}

// --- state ------------------------------------------------------------------------

std::string Figure::state(bool withLines) const
{
    using json::Value;
    Value colours = Value::object();
    colours.set("mode", Value::of(settings_.colours.mode))
        .set("single", Value::of(hexOf(settings_.colours.single)))
        .set("rangeFrom", Value::of(hexOf(settings_.colours.rangeFrom)))
        .set("rangeTo", Value::of(hexOf(settings_.colours.rangeTo)))
        .set("reversed", Value::of(settings_.colours.reversed))
        .set("from", Value::of(settings_.colours.from))
        .set("to", Value::of(settings_.colours.to))
        .set("custom", Value::of(settings_.colours.custom));
    Value lines = Value::array();
    for (const LineSettings& line : lines_) {
        if (!withLines) {
            break;
        }
        Value one = Value::object();
        one.set("visible", Value::of(line.visible))
            .set("colour", line.colour.has_value() ? Value::of(hexOf(*line.colour)) : Value{})
            .set("ownAxis", Value::of(line.ownAxis))
            .set("axisFixed", Value::of(line.axisFixed))
            .set("axisLabel", Value::of(line.axisLabel))
            .set("scale", Value::of(line.scale))
            .set("shift", Value::of(line.shift))
            .set("pickable", Value::of(line.pickable))
            .set("emphasised", Value::of(line.emphasised))
            .set("marker", Value::of(std::string(markerShapeName(line.marker))))
            .set("markerFilled", Value::of(line.markerFilled))
            .set("markerSize", Value::of(line.markerSize))
            .set("colourByValue", Value::of(line.colourByValue))
            .set("colourValue", Value::of(line.colourValue))
            .set("width", Value::of(line.width))
            .set("dash", Value::of(std::string(dashName(line.dash))))
            .set("legend", Value::of(line.legend))
            .set("legendGroup", Value::of(line.legendGroup))
            .set("markers", line.markers.has_value() ? Value::of(*line.markers) : Value());
        if (line.steps) {
            one.set("steps", Value::of(true));
        }
        // Written once set, as the settings after it are: a view saved without
        // it is the view it was.
        if (line.front) {
            one.set("front", Value::of(true));
        }
        if (line.axisGroup != 0) {
            one.set("axisGroup", Value::of(static_cast<double>(line.axisGroup)));
        }
        if (line.axisOrder != 0) {
            one.set("axisOrder", Value::of(static_cast<double>(line.axisOrder)));
        }
        if (line.xFactor != 1.0) {
            one.set("xFactor", Value::of(line.xFactor));
        }
        if (line.xOffset != 0.0) {
            one.set("xOffset", Value::of(line.xOffset));
        }
        if (line.yFactor != 1.0) {
            one.set("yFactor", Value::of(line.yFactor));
        }
        if (line.yOffset != 0.0) {
            one.set("yOffset", Value::of(line.yOffset));
        }
        if (line.ownXAxis) {
            one.set("ownXAxis", Value::of(true));
        }
        if (!line.xAxisLabel.empty()) {
            one.set("xAxisLabel", Value::of(line.xAxisLabel));
        }
        if (line.xAxisClock) {
            one.set("xAxisClock", Value::of(true));
        }
        if (!line.valueColours.empty()) {
            Value colours = Value::array();
            for (const ValueColour& stop : line.valueColours) {
                Value at = Value::object();
                at.set("value", Value::of(stop.value)).set("colour", Value::of(hexOf(stop.colour)));
                colours.items.push_back(std::move(at));
            }
            one.set("valueColours", std::move(colours)).set("valueBar", Value::of(line.valueBar));
        }
        if (line.casingWidth > 0.0) {
            one.set("casing", Value::of(hexOf(line.casing)))
                .set("casingWidth", Value::of(line.casingWidth));
        }
        lines.items.push_back(std::move(one));
    }
    Value view = Value::object();
    view.set("zoomX", Value::of(camera_.x.view.zoom))
        .set("panX", Value::of(camera_.x.view.pan))
        .set("zoomY", Value::of(camera_.y.view.zoom))
        .set("panY", Value::of(camera_.y.view.pan));
    Value root = Value::object();
    root.set("plotcore", Value::of(1.0))
        .set("grid", Value::of(std::string(gridName(settings_.grid))))
        .set("gridStepX", Value::of(settings_.gridStepX))
        .set("gridStepY", Value::of(settings_.gridStepY))
        .set("xLog", Value::of(settings_.xLog))
        .set("yLog", Value::of(settings_.yLog))
        .set("xLogBase", Value::of(settings_.xLogBase))
        .set("yLogBase", Value::of(settings_.yLogBase))
        .set("flipped", Value::of(settings_.flipped))
        .set("minorNumbers", Value::of(settings_.minorNumbers))
        .set("markers", Value::of(settings_.markers))
        .set("cursor", Value::of(settings_.cursor))
        .set("readout", Value::of(settings_.readout))
        .set("bandReadout", Value::of(settings_.bandReadout))
        .set("paneMessage", Value::of(settings_.paneMessage))
        .set("lineGestures", Value::of(settings_.lineGestures))
        .set("drawing", Value::of(std::string(drawingName(settings_.drawing))))
        .set("wheelZoom", Value::of(std::string(wheelZoomName(settings_.wheelZoom))))
        .set("zoomModifiers", Value::of(std::string(zoomModifiersName(settings_.zoomModifiers))))
        .set("frame", Value::of(std::string(frameName(settings_.frame))))
        .set("xAxis", Value::of(settings_.xAxis))
        .set("yAxis", Value::of(settings_.yAxis))
        .set("viewGestures", Value::of(settings_.viewGestures))
        .set("pointClicks", Value::of(settings_.pointClicks))
        .set("bandButton", Value::of(std::string(bandButtonName(settings_.bandButton))))
        .set("doubleClick", Value::of(std::string(doubleClickName(settings_.doubleClick))))
        .set("selectionStyle", Value::of(std::string(selectionStyleName(settings_.selectionStyle))))
        .set("pointDrawing", Value::of(std::string(pointDrawingName(settings_.pointDrawing))))
        .set("pointGestures", Value::of(settings_.pointGestures))
        .set("pointLabels", Value::of(settings_.pointLabels))
        .set("colourMap", Value::of(settings_.colourMap))
        .set("colourReversed", Value::of(settings_.colourReversed))
        .set("colourLog", Value::of(settings_.colourLog))
        .set("colourLogBase", Value::of(settings_.colourLogBase))
        .set("colourLow", Value::of(settings_.colourLow))
        .set("colourHigh", Value::of(settings_.colourHigh))
        .set("fitXLow", Value::of(settings_.fitXLow))
        .set("fitXHigh", Value::of(settings_.fitXHigh))
        .set("fitYLow", Value::of(settings_.fitYLow))
        .set("fitYHigh", Value::of(settings_.fitYHigh))
        .set("colourLabel", Value::of(settings_.colourLabel))
        .set("colourBar", Value::of(settings_.colourBar))
        .set("colourMissing", settings_.colourMissing.has_value()
                                  ? Value::of(hexOf(*settings_.colourMissing))
                                  : Value{})
        .set("title", Value::of(settings_.title))
        .set("xLabel", Value::of(settings_.xLabel))
        .set("yLabel", Value::of(settings_.yLabel))
        .set("legend", Value::of(settings_.legend))
        .set("legendCorner", Value::of(std::string(cornerName(settings_.legendCorner))))
        .set("colours", std::move(colours))
        .set("highlighted", Value::of(static_cast<double>(settings_.highlighted)))
        .set("bundle", Value::of(settings_.bundle))
        .set("dark", Value::of(settings_.dark))
        .set("paper", Value::of(settings_.paper))
        .set("stacked", Value::of(settings_.stacked));
    // Written only once set, so that a view saved by a host that has no use for
    // them is the view it always was.
    for (const auto& [key, member] : kHostColours) {
        if ((settings_.*member).has_value()) {
            root.set(key, Value::of(hexOf(*(settings_.*member))));
        }
    }
    if (settings_.viewAsStated) {
        root.set("viewAsStated", Value::of(true));
    }
    if (!settings_.colourStops.empty()) {
        Value stops = Value::array();
        for (const Rgba& stop : settings_.colourStops) {
            stops.items.push_back(Value::of(hexOf(stop)));
        }
        root.set("colourStops", std::move(stops));
    }
    if (settings_.xClock) {
        root.set("xClock", Value::of(true));
    }
    if (settings_.decimalComma) {
        root.set("decimalComma", Value::of(true));
    }
    if (withLines) {
        root.set("lines", std::move(lines));
    }
    root.set("view", std::move(view));
    return json::write(root);
}

bool Figure::restore(const std::string& text)
{
    touched();
    const std::optional<json::Value> parsed = json::parse(text);
    if (!parsed.has_value() || parsed->kind != json::Value::Kind::Object ||
        parsed->find("plotcore") == nullptr) {
        return false;
    }
    const json::Value& root = *parsed;
    FigureSettings next = settings_;
    next.grid = gridOf(root.textOr("grid", gridName(next.grid)));
    next.gridStepX = root.numberOr("gridStepX", next.gridStepX);
    next.gridStepY = root.numberOr("gridStepY", next.gridStepY);
    next.xLog = root.boolOr("xLog", next.xLog);
    next.yLog = root.boolOr("yLog", next.yLog);
    next.xLogBase = root.numberOr("xLogBase", next.xLogBase);
    next.yLogBase = root.numberOr("yLogBase", next.yLogBase);
    next.flipped = root.boolOr("flipped", next.flipped);
    next.minorNumbers = root.boolOr("minorNumbers", next.minorNumbers);
    next.markers = root.boolOr("markers", next.markers);
    next.cursor = root.boolOr("cursor", next.cursor);
    next.readout = root.boolOr("readout", next.readout);
    next.bandReadout = root.boolOr("bandReadout", next.bandReadout);
    next.paneMessage = root.boolOr("paneMessage", next.paneMessage);
    next.lineGestures = root.boolOr("lineGestures", next.lineGestures);
    (void)drawingOf(root.textOr("drawing", drawingName(next.drawing)), next.drawing);
    (void)wheelZoomOf(root.textOr("wheelZoom", wheelZoomName(next.wheelZoom)), next.wheelZoom);
    (void)zoomModifiersOf(root.textOr("zoomModifiers", zoomModifiersName(next.zoomModifiers)),
                          next.zoomModifiers);
    (void)frameOf(root.textOr("frame", frameName(next.frame)), next.frame);
    next.xAxis = root.boolOr("xAxis", next.xAxis);
    next.yAxis = root.boolOr("yAxis", next.yAxis);
    next.viewGestures = root.boolOr("viewGestures", next.viewGestures);
    next.pointClicks = root.boolOr("pointClicks", next.pointClicks);
    (void)bandButtonOf(root.textOr("bandButton", bandButtonName(next.bandButton)), next.bandButton);
    (void)doubleClickOf(root.textOr("doubleClick", doubleClickName(next.doubleClick)),
                        next.doubleClick);
    (void)selectionStyleOf(root.textOr("selectionStyle", selectionStyleName(next.selectionStyle)),
                           next.selectionStyle);
    (void)pointDrawingOf(root.textOr("pointDrawing", pointDrawingName(next.pointDrawing)),
                         next.pointDrawing);
    next.pointGestures = root.boolOr("pointGestures", next.pointGestures);
    next.pointLabels = root.boolOr("pointLabels", next.pointLabels);
    next.colourMap = root.textOr("colourMap", next.colourMap);
    next.colourStops.clear();
    if (const json::Value* stops = root.find("colourStops");
        stops != nullptr && stops->kind == json::Value::Kind::Array) {
        for (const json::Value& stop : stops->items) {
            if (stop.kind == json::Value::Kind::String) {
                next.colourStops.push_back(colourOf(stop.text));
            }
        }
    }
    next.colourReversed = root.boolOr("colourReversed", next.colourReversed);
    next.colourLog = root.boolOr("colourLog", next.colourLog);
    next.colourLogBase = root.numberOr("colourLogBase", next.colourLogBase);
    next.colourLow = root.numberOr("colourLow", next.colourLow);
    next.colourHigh = root.numberOr("colourHigh", next.colourHigh);
    // A null is none, which a saved view writes for it; a key not there is
    // what it was.
    for (const auto& [key, member] : {std::pair{"fitXLow", &FigureSettings::fitXLow},
                                      std::pair{"fitXHigh", &FigureSettings::fitXHigh},
                                      std::pair{"fitYLow", &FigureSettings::fitYLow},
                                      std::pair{"fitYHigh", &FigureSettings::fitYHigh}}) {
        if (const json::Value* found = root.find(key)) {
            next.*member = found->kind == json::Value::Kind::Number
                               ? found->number
                               : std::numeric_limits<double>::quiet_NaN();
        }
    }
    next.colourLabel = root.textOr("colourLabel", next.colourLabel);
    next.colourBar = root.boolOr("colourBar", next.colourBar);
    if (const json::Value* missing = root.find("colourMissing"); missing != nullptr) {
        next.colourMissing = missing->kind == json::Value::Kind::String
                                 ? std::optional<Rgba>(colourOf(missing->text))
                                 : std::nullopt;
    }
    next.title = root.textOr("title", next.title);
    next.xLabel = root.textOr("xLabel", next.xLabel);
    next.yLabel = root.textOr("yLabel", next.yLabel);
    next.legend = root.boolOr("legend", next.legend);
    next.legendCorner = cornerOf(root.textOr("legendCorner", cornerName(next.legendCorner)));
    if (const json::Value* colours = root.find("colours"); colours != nullptr) {
        next.colours.mode = colours->textOr("mode", next.colours.mode);
        const auto colourOr = [&](const char* key, const Rgba& fallback) {
            const json::Value* found = colours->find(key);
            return found != nullptr && found->kind == json::Value::Kind::String
                       ? colourOf(found->text)
                       : fallback;
        };
        next.colours.single = colourOr("single", next.colours.single);
        next.colours.rangeFrom = colourOr("rangeFrom", next.colours.rangeFrom);
        next.colours.rangeTo = colourOr("rangeTo", next.colours.rangeTo);
        next.colours.reversed = colours->boolOr("reversed", next.colours.reversed);
        next.colours.from = colours->numberOr("from", next.colours.from);
        next.colours.to = colours->numberOr("to", next.colours.to);
        if (colours->find("custom") != nullptr) {
            next.colours.custom = colours->boolOr("custom", next.colours.custom);
        }
        else {
            // A view written before a colour could be left to the ground: its
            // colours are a choice wherever one of them is a colour neither
            // ground would have put there -- the viewer's migration.
            const LineColours dark = LineColours::defaults(true);
            const LineColours light = LineColours::defaults(false);
            const auto chosen = [](const Rgba& c, const Rgba& a, const Rgba& b) {
                const auto same = [](const Rgba& x, const Rgba& y) { return hexOf(x) == hexOf(y); };
                return !same(c, a) && !same(c, b);
            };
            next.colours.custom = chosen(next.colours.single, dark.single, light.single) ||
                                  chosen(next.colours.rangeFrom, dark.rangeFrom, light.rangeFrom) ||
                                  chosen(next.colours.rangeTo, dark.rangeTo, light.rangeTo);
        }
    }
    next.highlighted = indexOf(root.numberOr("highlighted", next.highlighted));
    next.bundle = root.boolOr("bundle", next.bundle);
    next.dark = root.boolOr("dark", next.dark);
    next.paper = root.boolOr("paper", next.paper);
    next.stacked = root.boolOr("stacked", next.stacked);
    // A view without them was written with them unset.
    for (const auto& [key, member] : kHostColours) {
        const json::Value* found = root.find(key);
        next.*member = found != nullptr && found->kind == json::Value::Kind::String
                           ? std::optional<Rgba>(colourOf(found->text))
                           : std::nullopt;
    }
    next.viewAsStated = root.boolOr("viewAsStated", false);
    next.xClock = root.boolOr("xClock", false);
    next.decimalComma = root.boolOr("decimalComma", false);
    setSettings(next);

    if (const json::Value* lines = root.find("lines");
        lines != nullptr && lines->kind == json::Value::Kind::Array) {
        for (std::size_t i = 0; i < lines->items.size(); ++i) {
            const json::Value& one = lines->items[i];
            LineSettings line = lineSettings(static_cast<int>(i));
            line.visible = one.boolOr("visible", line.visible);
            if (const json::Value* colour = one.find("colour"); colour != nullptr) {
                line.colour = colour->kind == json::Value::Kind::String
                                  ? std::optional<Rgba>(colourOf(colour->text))
                                  : std::nullopt;
            }
            line.ownAxis = one.boolOr("ownAxis", line.ownAxis);
            line.axisFixed = one.boolOr("axisFixed", line.axisFixed);
            line.axisLabel = one.textOr("axisLabel", line.axisLabel);
            line.axisGroup = static_cast<int>(one.numberOr("axisGroup", line.axisGroup));
            line.axisOrder = static_cast<int>(one.numberOr("axisOrder", line.axisOrder));
            line.ownXAxis = one.boolOr("ownXAxis", false);
            line.xAxisLabel = one.textOr("xAxisLabel", {});
            line.xAxisClock = one.boolOr("xAxisClock", false);
            line.scale = one.numberOr("scale", line.scale);
            line.shift = one.numberOr("shift", line.shift);
            line.xFactor = one.numberOr("xFactor", line.xFactor);
            line.xOffset = one.numberOr("xOffset", line.xOffset);
            line.yFactor = one.numberOr("yFactor", line.yFactor);
            line.yOffset = one.numberOr("yOffset", one.numberOr("offset", line.yOffset));
            line.pickable = one.boolOr("pickable", line.pickable);
            line.emphasised = one.boolOr("emphasised", line.emphasised);
            line.front = one.boolOr("front", line.front);
            (void)markerShapeOf(one.textOr("marker", markerShapeName(line.marker)), line.marker);
            line.markerFilled = one.boolOr("markerFilled", line.markerFilled);
            line.markerSize = std::max(0.0, one.numberOr("markerSize", line.markerSize));
            line.colourByValue = one.boolOr("colourByValue", line.colourByValue);
            if (const json::Value* value = one.find("colourValue"); value != nullptr) {
                line.colourValue = value->kind == json::Value::Kind::Number
                                       ? value->number
                                       : std::numeric_limits<double>::quiet_NaN();
            }
            line.width = std::max(0.0, one.numberOr("width", line.width));
            (void)dashOf(one.textOr("dash", dashName(line.dash)), line.dash);
            line.legend = one.boolOr("legend", line.legend);
            line.steps = one.boolOr("steps", false);
            line.valueColours.clear();
            if (const json::Value* colours = one.find("valueColours");
                colours != nullptr && colours->kind == json::Value::Kind::Array) {
                for (const json::Value& at : colours->items) {
                    line.valueColours.push_back(
                        ValueColour{at.numberOr("value", std::numeric_limits<double>::quiet_NaN()),
                                    colourOf(at.textOr("colour", "#000000"))});
                }
            }
            line.valueBar = one.boolOr("valueBar", false);
            line.casing = colourOf(one.textOr("casing", "#00000000"));
            line.casingWidth = one.numberOr("casingWidth", 0.0);
            line.legendGroup = one.textOr("legendGroup", line.legendGroup);
            if (const json::Value* marks = one.find("markers"); marks != nullptr) {
                line.markers = marks->kind == json::Value::Kind::Bool
                                   ? std::optional<bool>(marks->boolean)
                                   : std::nullopt;
            }
            setLineSettings(static_cast<int>(i), line);
        }
    }
    if (const json::Value* view = root.find("view"); view != nullptr) {
        const double least = settings_.viewAsStated ? 0.0 : 1.0;
        const auto zoomOf = [least](double zoom) {
            return zoom >= least && zoom > 0.0 && std::isfinite(zoom) ? zoom : 1.0;
        };
        const auto panOf = [](double pan) { return std::isfinite(pan) ? pan : 0.0; };
        camera_.x.view = {zoomOf(view->numberOr("zoomX", 1.0)), panOf(view->numberOr("panX", 0.0))};
        commonX_.reset();
        camera_.y.view = {zoomOf(view->numberOr("zoomY", 1.0)), panOf(view->numberOr("panY", 0.0))};
    }
    return true;
}

double Figure::mapX(int line, double x) const
{
    const LineSettings own = lineSettings(line);
    return x * own.xFactor + own.xOffset;
}

double Figure::mapY(int line, double y) const
{
    const LineSettings own = lineSettings(line);
    return y * own.yFactor + own.yOffset;
}

double Figure::unmapX(int line, double x) const
{
    const LineSettings own = lineSettings(line);
    return (x - own.xOffset) / own.xFactor;
}

double Figure::unmapY(int line, double y) const
{
    const LineSettings own = lineSettings(line);
    if (own.yFactor == 0.0) {
        return y;
    }
    return (y - own.yOffset) / own.yFactor;
}

bool Figure::identityX(int line) const
{
    const LineSettings own = lineSettings(line);
    return own.xFactor == 1.0 && own.xOffset == 0.0;
}

bool Figure::identityY(int line) const
{
    const LineSettings own = lineSettings(line);
    return own.yFactor == 1.0 && own.yOffset == 0.0;
}

Span Figure::unmapXSpan(int line, double low, double high) const
{
    const double a = unmapX(line, low);
    const double b = unmapX(line, high);
    return Span{std::min(a, b), std::max(a, b)};
}

std::optional<ColumnGrid> Figure::dataGridOf(int line, const ColumnGrid& display) const
{
    if (identityX(line)) {
        return display;
    }
    const LineSettings own = lineSettings(line);
    // A logarithmic display column is not a column of the data once x is
    // scaled or moved, and a negative factor runs the columns the other way.
    if (display.logarithmic || !(own.xFactor > 0.0)) {
        return std::nullopt;
    }
    ColumnGrid data = display;
    data.origin = (display.origin - own.xOffset) / own.xFactor;
    data.perColumn = display.perColumn / own.xFactor;
    return data;
}

void Figure::applyLineTransform(int position, int line, PlotLine& drawn, PlotAxis& axis) const
{
    if (position < 0) {
        return;
    }
    if (static_cast<std::size_t>(position) >= transformCopies_.size()) {
        transformCopies_.resize(static_cast<std::size_t>(position) + 1);
    }
    applyLineTransform(line, drawn, axis, transformCopies_[static_cast<std::size_t>(position)]);
}

void Figure::applyLineTransform(int line, PlotLine& drawn, PlotAxis& axis,
                                TransformCopy& copy) const
{
    if (!identityY(line) && drawn.values != nullptr && drawn.count > 0) {
        copy.values.assign(drawn.values, drawn.values + drawn.count);
        for (double& value : copy.values) {
            value = mapY(line, value);
        }
        drawn.values = copy.values.data();
    }
    if (identityX(line)) {
        return;
    }
    if (drawn.xs != nullptr && drawn.count > 0) {
        copy.xs.assign(drawn.xs, drawn.xs + drawn.count);
        for (double& value : copy.xs) {
            value = mapX(line, value);
        }
        drawn.xs = copy.xs.data();
        return;
    }
    if (axis.explicitX()) {
        const auto n = static_cast<std::size_t>(std::max(axis.count, 0LL));
        copy.axis.resize(n);
        if (axis.values != nullptr) {
            for (std::size_t i = 0; i < n; ++i) {
                copy.axis[i] = mapX(line, axis.values[i]);
            }
        }
        else if (axis.time != nullptr) {
            for (std::size_t i = 0; i < n; ++i) {
                copy.axis[i] = mapX(line, axis.time->at(static_cast<long long>(i)));
            }
        }
        axis.values = copy.axis.data();
        axis.time = nullptr;
        if (axis.hasCloser()) {
            copy.closer.assign(axis.closerValues, axis.closerValues + axis.closerCount);
            for (double& value : copy.closer) {
                value = mapX(line, value);
            }
            axis.closerValues = copy.closer.data();
        }
        return;
    }
    axis.start = mapX(line, axis.start);
    axis.step *= lineSettings(line).xFactor;
}

Rgba shadeAt(std::span<const Shade> shades, double at)
{
    if (shades.empty()) {
        return Rgba{};
    }
    const auto after = std::upper_bound(shades.begin(), shades.end(), at,
                                        [](double y, const Shade& shade) { return y < shade.at; });
    if (after == shades.begin()) {
        return shades.front().colour;
    }
    if (after == shades.end()) {
        return shades.back().colour;
    }
    const Shade& a = *std::prev(after);
    const Shade& b = *after;
    const double part = within((at - a.at) / (b.at - a.at), 0.0, 1.0, 0.0);
    const auto mixed = [part](double x, double y) { return x + (y - x) * part; };
    return Rgba::of(mixed(a.colour.red, b.colour.red), mixed(a.colour.green, b.colour.green),
                    mixed(a.colour.blue, b.colour.blue), mixed(a.colour.alpha, b.colour.alpha));
}

} // namespace plotcore
