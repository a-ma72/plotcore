// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "References.hpp"

#include "plotcore/Markers.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Ticks.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace plotcore {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// How far past the pane's edges a rule is drawn, as a share of the pane: far
// enough that a wide stroke's end lies outside the border it is clipped to,
// and no further, so a rule is a few segments and not a line to infinity a
// host has to clip in coordinates it cannot hold.
constexpr double kOver = 0.02;
constexpr double kLow = -kOver;
constexpr double kHigh = 1.0 + kOver;

// A point in the pane's upright square: u along x, v up y.
struct Upright
{
    double u = 0.0;
    double v = 0.0;
};

// Where a value lies along an axis: 0 at its low end, 1 at its high end. An
// infinity lies beyond either end, and so does what a logarithmic axis has no
// place for: below everything it shows.
double along(double value, const ReferenceAxis& axis)
{
    if (std::isnan(value)) {
        return kNaN;
    }
    if (std::isinf(value)) {
        return value;
    }
    if (axis.logarithmic && !(value > 0.0)) {
        return -kInfinity;
    }
    return fractionOn(value, axis.low, axis.high, axis.logarithmic, axis.base);
}

// The value at a place along an axis; the inverse of along().
double valueAt(double fraction, const ReferenceAxis& axis)
{
    if (axis.logarithmic) {
        const double low = std::log(axis.low);
        const double high = std::log(axis.high);
        return std::exp(low + fraction * (high - low));
    }
    return axis.low + fraction * (axis.high - axis.low);
}

Point placed(const ReferenceFrame& frame, Upright at)
{
    const PaneRect& a = frame.area;
    if (frame.flipped) {
        return {a.x + at.v * a.width, a.y + (1.0 - at.u) * a.height};
    }
    return {a.x + at.u * a.width, a.y + (1.0 - at.v) * a.height};
}

// The part of the segment from `from` to `to` inside the square from `low` to
// `high` (Liang and Barsky), and whether each end had to be cut to it.
struct Clipped
{
    Upright from;
    Upright to;
    bool cutFrom = false;
    bool cutTo = false;
};

std::optional<Clipped> clip(Upright from, Upright to, double low = kLow, double high = kHigh)
{
    double t0 = 0.0;
    double t1 = 1.0;
    const double du = to.u - from.u;
    const double dv = to.v - from.v;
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
    if (!edge(-du, from.u - low) || !edge(du, high - from.u) || !edge(-dv, from.v - low) ||
        !edge(dv, high - from.v)) {
        return std::nullopt;
    }
    // Held to the square again: cut out of a segment many times as long, an end
    // is only as exact as that segment's own ends are.
    const auto at = [&](double t) {
        return Upright{std::clamp(from.u + t * du, low, high),
                       std::clamp(from.v + t * dv, low, high)};
    };
    Clipped out;
    out.from = at(t0);
    out.to = at(t1);
    out.cutFrom = t0 > 0.0;
    out.cutTo = t1 < 1.0;
    return out;
}

// A polyline in the upright square, broken where a point is not finite and
// cut to the square: what is left, run by run.
std::vector<std::vector<Upright>> clipped(std::span<const Upright> points)
{
    std::vector<std::vector<Upright>> runs;
    bool open = false;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const Upright a = points[i];
        const Upright b = points[i + 1];
        if (!std::isfinite(a.u) || !std::isfinite(a.v) || !std::isfinite(b.u) ||
            !std::isfinite(b.v)) {
            open = false;
            continue;
        }
        const std::optional<Clipped> part = clip(a, b);
        if (!part) {
            open = false;
            continue;
        }
        if (open && !part->cutFrom) {
            runs.back().push_back(part->to);
        }
        else {
            runs.push_back({part->from, part->to});
        }
        open = !part->cutTo;
    }
    return runs;
}

Rgba inkOf(const Reference& reference, const ReferenceFrame& frame)
{
    return reference.colour.value_or(frame.ink);
}

double widthOf(const Reference& reference, const ReferenceFrame& frame)
{
    return reference.width > 0.0 ? reference.width : frame.ruleWidth;
}

// Stroke runs in the upright square as segments on the pane, cut into dashes
// as a line's are.
void stroke(const std::vector<std::vector<Upright>>& runs, const Reference& reference,
            const ReferenceFrame& frame, std::vector<Mark>& out)
{
    std::vector<Point> points;
    std::vector<PlotRun> pieces;
    for (const auto& run : runs) {
        if (run.size() < 2) {
            continue;
        }
        const int first = static_cast<int>(points.size());
        for (const Upright& at : run) {
            points.push_back(placed(frame, at));
        }
        pieces.push_back({first, static_cast<int>(run.size())});
    }
    if (points.empty()) {
        return;
    }
    const double width = widthOf(reference, frame);
    if (reference.dash != Dash::Solid) {
        // Every segment of a reference is dashed; the ones that join two runs
        // are not segments and are never read.
        const std::vector<unsigned char> dashed(points.size() - 1, 1);
        const bool dotted = reference.dash == Dash::Dotted;
        dashRuns(points, pieces, dashed, dotted ? std::max(width, 1.0) : frame.dashLength,
                 dotted ? frame.dotGap : frame.dashGap);
    }
    const Rgba ink = inkOf(reference, frame);
    for (const PlotRun& piece : pieces) {
        for (int i = piece.first; i + 1 < piece.first + piece.count; ++i) {
            Mark mark;
            mark.kind = Mark::Kind::Segment;
            mark.layer = Mark::Layer::Data;
            mark.clipped = true;
            mark.from = points[static_cast<std::size_t>(i)];
            mark.to = points[static_cast<std::size_t>(i) + 1];
            mark.stroke = ink;
            mark.width = width;
            out.push_back(mark);
        }
    }
}

void write(const std::string& text, Point at, TextItem::Align across, TextItem::Align down,
           Rgba colour, std::vector<Mark>& out)
{
    if (text.empty()) {
        return;
    }
    Mark mark;
    mark.kind = Mark::Kind::Text;
    mark.layer = Mark::Layer::Data;
    mark.clipped = true;
    mark.from = at;
    mark.text.text = mark.text.base = text;
    mark.text.at = at;
    mark.text.across = across;
    mark.text.down = down;
    mark.text.role = TextRole::Note;
    mark.text.colour = colour;
    out.push_back(std::move(mark));
}

// The box between two places of the upright square, on the pane.
PaneRect between(const ReferenceFrame& frame, Upright p, Upright q)
{
    const Point a = placed(frame, p);
    const Point b = placed(frame, q);
    return {std::min(a.x(), b.x()), std::min(a.y(), b.y()), std::abs(b.x() - a.x()),
            std::abs(b.y() - a.y())};
}

// The label of `reference` as a tag of what stands at `of`, or none where it
// is not one: a note without a label is what the tag says.
void tagged(int id, const Reference& reference, const ReferenceFrame& frame, Tag::Place place,
            const PaneRect& of, std::vector<Tag>& tags)
{
    if (!reference.tag || (reference.label.empty() && reference.note.empty())) {
        return;
    }
    Tag tag;
    tag.id = id;
    tag.label = reference.label.empty() ? reference.note : reference.label;
    tag.note = reference.label.empty() ? std::string() : reference.note;
    tag.place = place;
    tag.of = of;
    tag.ground = reference.ground.value_or(inkOf(reference, frame));
    tag.ink = reference.ink.value_or(inkOn(tag.ground));
    tag.leader = inkOf(reference, frame);
    tag.leaderWidth = frame.ruleWidth;
    tag.widest = reference.labelWidth > 0.0 ? reference.labelWidth : frame.tagWidth;
    tags.push_back(std::move(tag));
}

bool inside(double fraction)
{
    return fraction >= 0.0 && fraction <= 1.0;
}

// A rule across the pane, at `at` along one axis. Its label stands at the
// end of it -- the top of a rule that runs up the pane, the right of one that
// runs across -- beside it and inside the pane.
void rule(int id, const Reference& reference, const ReferenceFrame& frame, bool alongX, double at,
          std::vector<Mark>& out, std::vector<Tag>& tags)
{
    if (!inside(at)) {
        return;
    }
    const Upright from = alongX ? Upright{at, kLow} : Upright{kLow, at};
    const Upright to = alongX ? Upright{at, kHigh} : Upright{kHigh, at};
    stroke({{from, to}}, reference, frame, out);
    const Point end = placed(frame, alongX ? Upright{at, 1.0} : Upright{1.0, at});
    const PaneRect& a = frame.area;
    // Up the pane: an x rule upright, a y rule flipped.
    const bool upward = alongX != frame.flipped;
    if (reference.tag) {
        tagged(id, reference, frame, upward ? Tag::Place::Top : Tag::Place::Right,
               alongX ? between(frame, {at, 0.0}, {at, 1.0}) : between(frame, {0.0, at}, {1.0, at}),
               tags);
    }
    else if (upward) {
        write(reference.label, {end.x() + frame.gap, a.y + frame.gap}, TextItem::Align::Start,
              TextItem::Align::Start, inkOf(reference, frame), out);
    }
    else {
        write(reference.label, {a.x + a.width - frame.gap, end.y() - frame.gap},
              TextItem::Align::End, TextItem::Align::End, inkOf(reference, frame), out);
    }
}

void slope(int id, const Reference& reference, const ReferenceFrame& frame, std::vector<Mark>& out,
           std::vector<Tag>& tags)
{
    if (!std::isfinite(reference.x0) || !std::isfinite(reference.y0) ||
        !std::isfinite(reference.slope)) {
        return;
    }
    const double intercept = reference.y0 - reference.slope * reference.x0;
    // Straight on the pane when both axes are linear, and when both are
    // logarithmic and the rule runs through the origin: log y = log s + log x,
    // whatever the two bases. Anything else is a curve, sampled every other
    // pixel across the pane.
    const bool straight = (!frame.x.logarithmic && !frame.y.logarithmic) ||
                          (frame.x.logarithmic && frame.y.logarithmic && reference.slope > 0.0 &&
                           std::abs(intercept) <= 1e-12 * std::max(std::abs(reference.y0), 1e-300));
    const double across = frame.flipped ? frame.area.height : frame.area.width;
    const int count = straight ? 2 : static_cast<int>(std::clamp(across / 2.0, 16.0, 4096.0));
    std::vector<Upright> samples;
    samples.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const double u = kLow + (kHigh - kLow) * i / (count - 1);
        const double x = valueAt(u, frame.x);
        const double y = reference.y0 + reference.slope * (x - reference.x0);
        const double v = along(y, frame.y);
        samples.push_back({u, std::isfinite(v) ? v : kNaN});
    }
    const std::vector<std::vector<Upright>> runs = clipped(samples);
    stroke(runs, reference, frame, out);
    // The label where the rule leaves the pane furthest along x, standing
    // back from that end into the pane: above it in the pane's lower half,
    // below it in the upper.
    std::optional<Upright> last;
    for (const auto& run : runs) {
        for (std::size_t i = 0; i + 1 < run.size(); ++i) {
            if (const std::optional<Clipped> seen = clip(run[i], run[i + 1], 0.0, 1.0)) {
                for (const Upright& at : {seen->from, seen->to}) {
                    if (!last || at.u > last->u) {
                        last = at;
                    }
                }
            }
        }
    }
    if (last && reference.tag) {
        tagged(id, reference, frame, Tag::Place::Around, between(frame, *last, *last), tags);
    }
    else if (last) {
        const Point end = placed(frame, *last);
        const bool low = end.y() > frame.area.y + frame.area.height / 2.0;
        write(reference.label,
              {end.x() - frame.gap, low ? end.y() - frame.gap : end.y() + frame.gap},
              TextItem::Align::End, low ? TextItem::Align::End : TextItem::Align::Start,
              inkOf(reference, frame), out);
    }
}

void box(int id, const Reference& reference, const ReferenceFrame& frame, std::vector<Mark>& out,
         std::vector<Tag>& tags)
{
    double u0 = along(reference.x0, frame.x);
    double u1 = along(reference.x1, frame.x);
    double v0 = along(reference.y0, frame.y);
    double v1 = along(reference.y1, frame.y);
    if (std::isnan(u0) || std::isnan(u1) || std::isnan(v0) || std::isnan(v1)) {
        return;
    }
    if (u1 < u0) {
        std::swap(u0, u1);
    }
    if (v1 < v0) {
        std::swap(v0, v1);
    }
    const double left = std::max(u0, kLow);
    const double right = std::min(u1, kHigh);
    const double bottom = std::max(v0, kLow);
    const double top = std::min(v1, kHigh);
    // One with no extent across is a line, which has its edge alone; one with
    // none either way is nothing.
    const bool wide = left < right;
    const bool tall = bottom < top;
    if (!(left <= right) || !(bottom <= top) || (!wide && !tall)) {
        return;
    }
    if (reference.fill.alpha > 0.0 && wide && tall) {
        const Point p = placed(frame, {left, bottom});
        const Point q = placed(frame, {right, top});
        Mark mark;
        mark.kind = Mark::Kind::Box;
        mark.layer = Mark::Layer::Data;
        mark.clipped = true;
        mark.from = {std::min(p.x(), q.x()), std::min(p.y(), q.y())};
        mark.to = {std::max(p.x(), q.x()), std::max(p.y(), q.y())};
        mark.fill = reference.fill;
        out.push_back(mark);
    }
    // Each edge the box has, and only where it lies across the pane: a bound
    // at an infinity is no edge.
    std::vector<std::vector<Upright>> edges;
    if (tall && std::isfinite(u0)) {
        edges.push_back({{u0, bottom}, {u0, top}});
    }
    if (tall && wide && std::isfinite(u1)) {
        edges.push_back({{u1, bottom}, {u1, top}});
    }
    if (wide && std::isfinite(v0)) {
        edges.push_back({{left, v0}, {right, v0}});
    }
    if (wide && tall && std::isfinite(v1)) {
        edges.push_back({{left, v1}, {right, v1}});
    }
    std::vector<std::vector<Upright>> runs;
    for (const auto& edge : edges) {
        for (auto& run : clipped(edge)) {
            runs.push_back(std::move(run));
        }
    }
    stroke(runs, reference, frame, out);
    // The label inside the corner of what shows of the box that is top left
    // on the pane.
    const Point p = placed(frame, {std::max(u0, 0.0), std::max(v0, 0.0)});
    const Point q = placed(frame, {std::min(u1, 1.0), std::min(v1, 1.0)});
    if (std::max(u0, 0.0) < std::min(u1, 1.0) && std::max(v0, 0.0) < std::min(v1, 1.0)) {
        if (reference.tag) {
            // A stretch of an axis is a box open the other way.
            const bool alongX = std::isinf(v0) && std::isinf(v1);
            const bool alongY = std::isinf(u0) && std::isinf(u1);
            tagged(id, reference, frame,
                   alongX == alongY          ? Tag::Place::Within
                   : alongX != frame.flipped ? Tag::Place::Top
                                             : Tag::Place::Right,
                   between(frame, {std::max(u0, 0.0), std::max(v0, 0.0)},
                           {std::min(u1, 1.0), std::min(v1, 1.0)}),
                   tags);
            return;
        }
        write(reference.label,
              {std::min(p.x(), q.x()) + frame.gap, std::min(p.y(), q.y()) + frame.gap},
              TextItem::Align::Start, TextItem::Align::Start, inkOf(reference, frame), out);
    }
}

void text(int id, const Reference& reference, const ReferenceFrame& frame, std::vector<Mark>& out,
          std::vector<Tag>& tags)
{
    const double u = along(reference.x0, frame.x);
    const double v = along(reference.y0, frame.y);
    if (!inside(u) || !inside(v)) {
        return;
    }
    if (reference.tag) {
        tagged(id, reference, frame, Tag::Place::Around, between(frame, {u, v}, {u, v}), tags);
        return;
    }
    write(reference.label, placed(frame, {u, v}), reference.across, reference.down,
          inkOf(reference, frame), out);
}

double radiusOf(const Reference& reference, const ReferenceFrame& frame)
{
    return (reference.markerSize > 0.0 ? reference.markerSize : frame.markerSize) / 2.0;
}

void point(int id, const Reference& reference, const ReferenceFrame& frame, std::vector<Mark>& out,
           std::vector<Tag>& tags)
{
    const double u = along(reference.x0, frame.x);
    const double v = along(reference.y0, frame.y);
    if (!inside(u) || !inside(v)) {
        return;
    }
    const Point at = placed(frame, {u, v});
    const Rgba clear = Rgba::of(0.0, 0.0, 0.0, 0.0);
    Marker marker;
    marker.shape = reference.marker;
    marker.filled = reference.markerFilled;
    marker.radius = radiusOf(reference, frame);
    marker.edge = reference.width > 0.0 ? reference.width : 2.0 * frame.ruleWidth;
    const auto drawn = [&](const Marker& of, Rgba ink) {
        Mark mark;
        mark.kind = Mark::Kind::Marker;
        mark.layer = Mark::Layer::Data;
        mark.clipped = true;
        mark.from = at;
        mark.shape = of.shape;
        mark.radius = of.radius;
        mark.width = of.edge;
        mark.fill = of.stroked() ? clear : ink;
        mark.stroke = of.stroked() ? ink : clear;
        out.push_back(mark);
    };
    const bool open =
        marker.stroked() && marker.shape != MarkerShape::Cross && marker.shape != MarkerShape::Plus;
    if (open && reference.fill.alpha > 0.0) {
        Marker inner = marker;
        inner.filled = true;
        drawn(inner, reference.fill);
    }
    drawn(marker, inkOf(reference, frame));
    const double reach = marker.reach();
    if (reference.tag) {
        tagged(id, reference, frame, Tag::Place::Around,
               {at.x() - reach, at.y() - reach, 2.0 * reach, 2.0 * reach}, tags);
        return;
    }
    write(reference.label, {at.x() + reach + frame.gap, at.y()}, TextItem::Align::Start,
          TextItem::Align::Middle, inkOf(reference, frame), out);
}

} // namespace

void composeReference(int id, const Reference& reference, const ReferenceFrame& frame,
                      std::vector<Mark>& under, std::vector<Mark>& over, std::vector<Tag>& tags)
{
    if (!(frame.area.width > 0.0) || !(frame.area.height > 0.0)) {
        return;
    }
    std::vector<Mark>& out = reference.over ? over : under;
    switch (reference.kind) {
    case Reference::Kind::XRule:
        rule(id, reference, frame, true, along(reference.x0, frame.x), out, tags);
        break;
    case Reference::Kind::YRule:
        rule(id, reference, frame, false, along(reference.y0, frame.y), out, tags);
        break;
    case Reference::Kind::Slope:
        slope(id, reference, frame, out, tags);
        break;
    case Reference::Kind::Box:
        box(id, reference, frame, out, tags);
        break;
    case Reference::Kind::Text:
        text(id, reference, frame, out, tags);
        break;
    case Reference::Kind::Point:
        point(id, reference, frame, out, tags);
        break;
    }
}

std::optional<ReferenceNear> referenceNear(const Reference& reference, const ReferenceFrame& frame,
                                           Point at, double reach)
{
    using Part = ReferenceHit::Part;
    const PaneRect& a = frame.area;
    if (!(a.width > 0.0) || !(a.height > 0.0) || at.x() < a.x || at.y() < a.y ||
        at.x() > a.x + a.width || at.y() > a.y + a.height) {
        return std::nullopt;
    }
    // In the upright square, where the pointer is and how many pixels each of
    // its two sides is.
    const double wide = frame.flipped ? a.height : a.width;
    const double tall = frame.flipped ? a.width : a.height;
    const double u = frame.flipped ? 1.0 - (at.y() - a.y) / a.height : (at.x() - a.x) / a.width;
    const double v = frame.flipped ? (at.x() - a.x) / a.width : 1.0 - (at.y() - a.y) / a.height;
    const auto near = [&](double distance, Part part = Part::Mark) -> std::optional<ReferenceNear> {
        if (!(distance <= reach)) {
            return std::nullopt;
        }
        return ReferenceNear{part, distance};
    };
    const double u0 = along(reference.x0, frame.x);
    const double v0 = along(reference.y0, frame.y);
    switch (reference.kind) {
    case Reference::Kind::XRule:
        return near(std::abs(u - u0) * wide);
    case Reference::Kind::YRule:
        return near(std::abs(v - v0) * tall);
    case Reference::Kind::Point:
        return near(std::max(0.0, std::hypot((u - u0) * wide, (v - v0) * tall) -
                                      radiusOf(reference, frame)));
    case Reference::Kind::Slope: {
        // As far as the pointer is off it straight up, less what a steep rule
        // is nearer than that.
        const auto over = [&](double where) {
            const double x = valueAt(where, frame.x);
            return along(reference.y0 + reference.slope * (x - reference.x0), frame.y) * tall;
        };
        const double rise = over(u + 0.5 / wide) - over(u - 0.5 / wide);
        return near(std::abs(v * tall - over(u)) / std::hypot(1.0, rise));
    }
    case Reference::Kind::Box: {
        const double u1 = along(reference.x1, frame.x);
        const double v1 = along(reference.y1, frame.y);
        // How far inside each edge, in pixels: negative outside it.
        const double sides[] = {(u - std::min(u0, u1)) * wide, (std::max(u0, u1) - u) * wide,
                                (v - std::min(v0, v1)) * tall, (std::max(v0, v1) - v) * tall};
        const double least = *std::min_element(std::begin(sides), std::end(sides));
        if (const std::optional<ReferenceNear> edge = near(std::abs(least))) {
            return edge;
        }
        return least > 0.0 ? std::optional<ReferenceNear>({Part::Inside, 0.0}) : std::nullopt;
    }
    case Reference::Kind::Text:
        break;
    }
    return std::nullopt;
}

void referenceExtent(const Reference& reference, std::vector<double>& xs, std::vector<double>& ys)
{
    switch (reference.kind) {
    case Reference::Kind::XRule:
        xs.push_back(reference.x0);
        break;
    case Reference::Kind::YRule:
        ys.push_back(reference.y0);
        break;
    case Reference::Kind::Box:
        xs.push_back(reference.x1);
        ys.push_back(reference.y1);
        [[fallthrough]];
    case Reference::Kind::Slope:
    case Reference::Kind::Text:
    case Reference::Kind::Point:
        xs.push_back(reference.x0);
        ys.push_back(reference.y0);
        break;
    }
}

} // namespace plotcore
