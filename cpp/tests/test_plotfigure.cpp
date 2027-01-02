// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

// The whole plot, driven as a host drives it: lines in, gestures in, a Scene
// out -- with no window. What the store holds is checked against the elements
// it was handed, and what a gesture does is checked in the pixels it moved,
// because a host sees nothing else.

#include "plotcore/Figure.hpp"
#include "plotcore/Format.hpp"
#include "plotcore/Palettes.hpp"
#include "plotcore/Plot.hpp"
#include "plotcore/Ticks.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <vector>

using namespace plotcore;
using Catch::Approx;

namespace {

/// A random walk with a one-sample spike every `every` elements, so an
/// envelope that loses a sample or moves one has something to lose.
std::vector<double> walk(long long count, long long every = 997)
{
    std::vector<double> out(static_cast<std::size_t>(count));
    unsigned state = 12345;
    double at = 0.0;
    for (long long i = 0; i < count; ++i) {
        state = state * 1103515245u + 12345u;
        at += (static_cast<double>((state >> 16) & 0x7fff) / 32767.0 - 0.5);
        out[static_cast<std::size_t>(i)] = (i % every == every - 1) ? at + 500.0 : at;
    }
    return out;
}

std::vector<double> ramp(long long count, double from, double step)
{
    std::vector<double> out(static_cast<std::size_t>(count));
    for (long long i = 0; i < count; ++i) {
        out[static_cast<std::size_t>(i)] = from + static_cast<double>(i) * step;
    }
    return out;
}

/// Every value drawn is the element it names, at that element.
void requireElements(const PlotLine& line, const std::vector<double>& values)
{
    REQUIRE(line.count > 0);
    for (long long i = 0; i < line.count; ++i) {
        const double value = line.values[i];
        if (std::isnan(value)) {
            continue;
        }
        const double at = line.positions != nullptr
                              ? line.positions[i]
                              : line.positionStart + static_cast<double>(i) * line.positionStep;
        REQUIRE(at == std::floor(at));
        REQUIRE(at >= 0.0);
        REQUIRE(at < static_cast<double>(values.size()));
        REQUIRE(value == values[static_cast<std::size_t>(at)]);
    }
}

Figure figureOf(std::vector<std::vector<double>> lines, double width = 800.0, double height = 500.0)
{
    Figure figure;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        figure.plot().addLine(lines[i].data(), static_cast<long long>(lines[i].size()),
                              "line " + std::to_string(i));
    }
    figure.setSize(width, height);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    figure.setSettings(settings);
    return figure;
}

const DrawnLine& drawnOf(const Scene& scene, int line)
{
    for (const DrawnLine& drawn : scene.lines) {
        if (drawn.line == line) {
            return drawn;
        }
    }
    FAIL("line " << line << " was not drawn");
    return scene.lines.front();
}

/// The pixel sample `i` of a line short enough to be drawn as its samples.
Point sampleAt(const Scene& scene, int line, std::size_t i)
{
    const DrawnLine& drawn = drawnOf(scene, line);
    REQUIRE(drawn.runs.size() == 1);
    REQUIRE(i < drawn.runs.front().size());
    return drawn.runs.front()[i];
}

} // namespace

// --- the store ------------------------------------------------------------------

TEST_CASE("a line copied in is drawn as its own elements, at every zoom", "[plot]")
{
    const std::vector<double> values = walk(200000);
    Plot plot;
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()), "walk");
    REQUIRE(plot.baseBucket(line) == 1);
    plot.setPaneColumns(1024);

    SECTION("the whole line is its summary")
    {
        plot.setView(0.0, static_cast<double>(values.size() - 1), false);
        const PlotLine drawn = plot.drawLine(line);
        REQUIRE(drawn.summarised);
        REQUIRE(drawn.count <= 4 * 1024);
        requireElements(drawn, values);
    }
    SECTION("a window is folded finer, and still holds only elements")
    {
        for (const double span : {100000.0, 10000.0, 1000.0, 100.0}) {
            plot.setView(50000.0, 50000.0 + span, false);
            const PlotLine drawn = plot.drawLine(line);
            requireElements(drawn, values);
            const double first =
                drawn.positions != nullptr ? drawn.positions[0] : drawn.positionStart;
            REQUIRE(first <= 50000.0);
        }
    }
    SECTION("a window under a pane's width is the elements themselves")
    {
        plot.setView(1234.0, 1734.0, false);
        const PlotLine drawn = plot.drawLine(line);
        REQUIRE_FALSE(drawn.summarised);
        requireElements(drawn, values);
    }
    SECTION("its extent is the extent of its elements")
    {
        const LineExtent extent = plot.extent(line);
        REQUIRE(extent.finite);
        REQUIRE(extent.minimum == *std::min_element(values.begin(), values.end()));
        REQUIRE(extent.maximum == *std::max_element(values.begin(), values.end()));
    }
}

TEST_CASE("panning a figure walks no line's extent again", "[plot]")
{
    // Around zero throughout, because a line that stays above it answers
    // smallestPositive() from its top bucket and this would pass over the walk.
    const std::size_t count = 200000;
    std::vector<double> values(count);
    std::vector<double> time(count);
    for (std::size_t i = 0; i < count; ++i) {
        values[i] = i % 2 == 0 ? 1.0 : -1.0;
        time[i] = 1000.0 + static_cast<double>(i);
    }

    const auto walksOfAPan = [&](bool timed) {
        Figure figure;
        figure.setSize(800.0, 400.0);
        (void)figure.plot().addLine(values.data(), static_cast<long long>(count));
        if (timed) {
            figure.plot().setTime(time.data(), static_cast<long long>(count));
        }
        (void)figure.scene();
        const long long before = figure.plot().wholeLineWalks();
        REQUIRE(before > 0);
        const double x0 = figure.camera().viewMinX();
        const double span = (figure.camera().viewMaxX() - x0) / 4.0;
        const double y0 = figure.camera().viewMinY();
        const double y1 = figure.camera().viewMaxY();
        for (int frame = 0; frame < 20; ++frame) {
            const double at = x0 + span + frame * 10.0;
            figure.setViewRange(at, at + span, y0, y1);
            (void)figure.scene();
        }
        return figure.plot().wholeLineWalks() - before;
    };
    REQUIRE(walksOfAPan(false) == 0);
    REQUIRE(walksOfAPan(true) == 0);
}

TEST_CASE("what a line spans is worked out again when what it was worked out from changes",
          "[plot]")
{
    const std::vector<double> values = {-3.0, 0.25, 4.0, -1.0, 2.0, 0.5};
    const auto count = static_cast<long long>(values.size());
    const std::vector<double> time = {10.0, 11.0, 12.0, 13.0, 14.0, 15.0};
    const std::vector<double> own = {-20.0, -10.0, 5.0, 6.0, 7.0, 8.0};
    Plot plot;
    const int line = plot.addLine(values.data(), count);

    SECTION("the values are kept, and are the same answer")
    {
        const LineExtent first = plot.extent(line);
        const long long walks = plot.wholeLineWalks();
        const LineExtent second = plot.extent(line);
        REQUIRE(plot.wholeLineWalks() == walks);
        REQUIRE(second.minimum == first.minimum);
        REQUIRE(second.maximum == first.maximum);
        REQUIRE(second.positiveMinimum == first.positiveMinimum);
    }
    SECTION("a stated index axis moves the span")
    {
        REQUIRE(plot.xExtent(line).high == 5.0);
        plot.setIndexAxis(100.0, 2.0);
        REQUIRE(plot.xExtent(line).low == 100.0);
        REQUIRE(plot.xExtent(line).high == 110.0);
    }
    SECTION("a shared time base replaces the span, and clearing it puts the index back")
    {
        REQUIRE(plot.xExtent(line).high == 5.0);
        plot.setTime(time.data(), count);
        REQUIRE(plot.xExtent(line).low == 10.0);
        REQUIRE(plot.xExtent(line).high == 15.0);
        REQUIRE(plot.xPositiveMinimum(line) == 10.0);
        plot.setTime(nullptr, 0);
        REQUIRE(plot.xExtent(line).high == 5.0);
    }
    SECTION("a line's own time base beats the shared one it was kept from")
    {
        plot.setTime(time.data(), count);
        REQUIRE(plot.xPositiveMinimum(line) == 10.0);
        plot.setLineTime(line, own.data(), count);
        REQUIRE(plot.xExtent(line).low == -20.0);
        REQUIRE(plot.xExtent(line).high == 8.0);
        REQUIRE(plot.xPositiveMinimum(line) == 5.0);
    }
    SECTION("a line held coarser answers from what it now holds")
    {
        // A bucket that straddles zero cannot be opened, so a base coarser
        // than one answers the smallest above zero with that bucket's largest.
        const std::vector<double> long_ = [] {
            std::vector<double> v(1 << 18);
            for (std::size_t i = 0; i < v.size(); ++i) {
                v[i] = i % 2 == 0 ? 1.0 + static_cast<double>(i) * 1e-3 : -1.0;
            }
            v[1000] = 0.001; // the true smallest, beside a -1 in every bucket
            return v;
        }();
        Plot budgeted;
        const int held = budgeted.addLine(long_.data(), static_cast<long long>(long_.size()));
        REQUIRE(budgeted.baseBucket(held) == 1);
        REQUIRE(budgeted.extent(held).positiveMinimum == 0.001);
        budgeted.setBudgetBytes(1 << 16);
        REQUIRE(budgeted.baseBucket(held) > 1);
        REQUIRE(budgeted.extent(held).positiveMinimum > 0.001);
    }
}

TEST_CASE("a line streamed in pieces is the line copied in whole", "[plot]")
{
    const std::vector<double> values = walk(300001);
    Plot plot;
    const int whole = plot.addLine(values.data(), static_cast<long long>(values.size()));
    const int streamed = plot.beginLine(static_cast<long long>(values.size()));
    REQUIRE_FALSE(plot.ready(streamed));
    for (std::size_t at = 0; at < values.size(); at += 7777) {
        const std::size_t count = std::min<std::size_t>(7777, values.size() - at);
        plot.appendToLine(streamed, values.data() + at, static_cast<long long>(count));
    }
    plot.finishLine(streamed);
    REQUIRE(plot.ready(streamed));
    plot.setPaneColumns(512);
    for (const auto& [low, high] :
         std::vector<std::pair<double, double>>{{0.0, 300000.0}, {1000.0, 9000.0}, {5.0, 70.0}}) {
        plot.setView(low, high, false);
        const PlotLine a = plot.drawLine(whole);
        const PlotLine b = plot.drawLine(streamed);
        REQUIRE(a.count == b.count);
        for (long long i = 0; i < a.count; ++i) {
            REQUIRE(a.values[i] == b.values[i]);
        }
        requireElements(b, values);
    }
}

TEST_CASE("a line reserved holds its number, settings and colour before its length is known",
          "[plot]")
{
    // A host that reads lines in their order learns each one's length from
    // its first block, and wants them numbered -- and coloured, and named in
    // the legend -- in that order whichever block lands first.
    const std::vector<double> values = walk(5000);
    Figure figure;
    figure.setSize(800.0, 400.0);
    Plot& plot = figure.plot();
    const int first = plot.reserveLine("first");
    const int second = plot.addLine(values.data(), 5000, "second");
    REQUIRE(first == 0);
    REQUIRE(second == 1);
    REQUIRE_FALSE(plot.ready(first));
    REQUIRE(plot.length(first) == 0);
    LineSettings own = figure.lineSettings(first);
    own.ownAxis = true;
    figure.setLineSettings(first, own);

    // Not drawn, not in the legend, no extent: the second is all there is.
    const Scene before = figure.scene();
    REQUIRE(before.lines.size() == 1);
    REQUIRE(before.lines[0].line == second);
    const Rgba secondColour = before.lines[0].colour;

    plot.beginReservedLine(first, 3000);
    REQUIRE_THROWS_AS(plot.beginReservedLine(first, 3000), std::logic_error);
    REQUIRE_THROWS_AS(plot.beginReservedLine(second, 3000), std::logic_error);
    plot.appendToLine(first, values.data(), 3000);
    plot.finishLine(first);
    const Scene after = figure.scene();
    REQUIRE(after.lines.size() == 2);
    REQUIRE(after.lines[0].line == first);
    CHECK(after.lines[1].colour == secondColour);
    CHECK(after.lines[0].colour != secondColour);
    CHECK(figure.lineSettings(first).ownAxis);
    CHECK(plot.name(first) == "first");
    CHECK(plot.length(first) == 3000);
}

TEST_CASE("a line drawn as it arrives fills in along the axis of its whole length", "[plot]")
{
    const std::vector<double> values = walk(400000);
    const auto length = static_cast<long long>(values.size());
    Figure figure;
    figure.setSize(800.0, 400.0);
    Plot& plot = figure.plot();
    const int line = plot.beginLine(length, "arriving");
    plot.appendToLine(line, values.data(), length / 4);
    // Off, as it was: a line is drawn once it is all there.
    REQUIRE_FALSE(plot.ready(line));
    REQUIRE(figure.scene().lines.empty());
    // It is held all the same, and counted.
    CHECK(plot.heldDoubles() >= length / 4);

    plot.setDrawArriving(true);
    REQUIRE(plot.ready(line));
    const auto drawnTo = [&]() {
        const Scene scene = figure.scene();
        REQUIRE(scene.lines.size() == 1);
        double furthest = -1.0;
        for (const std::vector<Point>& run : scene.lines[0].values) {
            for (const Point& point : run) {
                furthest = std::max(furthest, point.x());
            }
        }
        return furthest;
    };
    // A quarter drawn, on an axis of the whole line: the axis stays still as
    // the rest fills it.
    const double quarter = drawnTo();
    CHECK(quarter <= static_cast<double>(length / 4));
    CHECK(quarter > static_cast<double>(length / 4) * 0.9);
    CHECK(figure.camera().viewMaxX() >= static_cast<double>(length - 1));
    const double xMax = figure.camera().viewMaxX();
    plot.appendToLine(line, values.data() + length / 4, length / 4);
    const double half = drawnTo();
    CHECK(half > quarter * 1.8);
    CHECK(figure.camera().viewMaxX() == xMax);
    // A closer look at what has not arrived draws what has, and asks for no
    // sample past it.
    figure.setViewRange(static_cast<double>(length) * 0.45, static_cast<double>(length) * 0.55,
                        -1e6, 1e6);
    CHECK(drawnTo() <= static_cast<double>(length / 2));
    CHECK_FALSE(plot.sampleAt(line, length / 2 + 10).has_value());
    REQUIRE(plot.sampleAt(line, 10).has_value());

    // Finished, it is the line copied in whole.
    plot.appendToLine(line, values.data() + length / 2, length - length / 2);
    plot.finishLine(line);
    const int whole = plot.addLine(values.data(), length);
    plot.setPaneColumns(512);
    for (const auto& [low, high] :
         std::vector<std::pair<double, double>>{{0.0, 400000.0}, {1000.0, 9000.0}, {5.0, 70.0}}) {
        plot.setView(low, high, false);
        const PlotLine a = plot.drawLine(whole);
        const PlotLine b = plot.drawLine(line);
        REQUIRE(a.count == b.count);
        for (long long i = 0; i < a.count; ++i) {
            REQUIRE(a.values[i] == b.values[i]);
        }
    }
}

TEST_CASE("a line over its budget is held coarser, and only a reader reaches below", "[plot]")
{
    const std::vector<double> values = walk(1 << 20);
    Plot plot;
    plot.setBudgetBytes(1 << 20); // a megabyte for a line of eight
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    REQUIRE(plot.baseBucket(line) > 1);
    REQUIRE(plot.heldDoubles() <= plot.budgetDoubles());

    long long reads = 0;
    plot.setLineReader(line, [&](long long first, long long count, double* out) {
        ++reads;
        std::copy_n(values.data() + first, count, out);
        return true;
    });
    plot.setPaneColumns(256);

    // Above the base: a fold of what is held, no read.
    plot.setView(0.0, static_cast<double>(values.size()), false);
    requireElements(plot.drawLine(line), values);
    REQUIRE(reads == 0);

    // Under it: the elements, read.
    plot.setView(4000.0, 4100.0, false);
    const PlotLine closer = plot.drawLine(line);
    REQUIRE(reads > 0);
    requireElements(closer, values);
}

TEST_CASE("a closer read below the base takes the element after it, for its last bucket's seam",
          "[plot][seam]")
{
    // A run folded out of the pyramid has the seam of its last bucket, the
    // element after the run; a run read below the base has it only if the read
    // reaches it. So the read asks for one element more, and the run drawn is
    // the fold of the elements with that element as its seam.
    const std::vector<double> values = walk(1 << 20);
    Plot plot;
    plot.setBudgetBytes(1 << 20);
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    REQUIRE(plot.baseBucket(line) > 4);

    long long askedFirst = -1;
    long long askedCount = 0;
    plot.setLineReader(line, [&](long long first, long long count, double* out) {
        askedFirst = first;
        askedCount = count;
        std::copy_n(values.data() + first, count, out);
        return true;
    });
    plot.setPaneColumns(256);
    // A thousand elements across a run of 1024 buckets, four to a column: a
    // bucket of two, finer than the base and coarser than the elements.
    plot.setView(4000.0, 5000.0, false);
    const PlotLine closer = plot.drawLine(line);
    REQUIRE(closer.summarised);
    REQUIRE(closer.positions != nullptr);

    const auto first = static_cast<long long>(closer.positionStart);
    REQUIRE(askedFirst == first);
    const long long span = askedCount - 1; // the run, and its seam after it
    REQUIRE(span == 2 * 1024);
    std::vector<double> want;
    std::vector<double> wantAt;
    plotcore::reduceBucketsLocated(values.data() + first, span, 2, first, want, wantAt,
                                   values[static_cast<std::size_t>(first + span)]);
    REQUIRE(closer.count == static_cast<long long>(want.size()));
    for (std::size_t i = 0; i < want.size(); ++i) {
        INFO("value " << i);
        REQUIRE(closer.values[i] == want[i]);
        REQUIRE(closer.positions[i] == wantAt[i]);
    }
    requireElements(closer, values);
}

TEST_CASE("a time base that only goes one way narrows a closer look", "[plot]")
{
    const std::vector<double> values = walk(100000);
    std::vector<double> time(values.size());
    for (std::size_t i = 0; i < time.size(); ++i) {
        time[i] = 0.001 * static_cast<double>(i) + 1e-9 * static_cast<double>(i * i);
    }
    Plot plot;
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    plot.setTime(time.data(), static_cast<long long>(time.size()));
    REQUIRE(plot.hasTime(line));
    REQUIRE(plot.xExtent(line).low == time.front());
    REQUIRE(plot.xExtent(line).high == time.back());
    plot.setPaneColumns(512);
    plot.setView(time[40000], time[40300], false);
    const PlotLine drawn = plot.drawLine(line);
    REQUIRE_FALSE(drawn.summarised);
    requireElements(drawn, values);
    // A closer look is a paneful of buckets around the window, not the line.
    REQUIRE(drawn.count <= 4 * 512);
    const PlotAxis axis = plot.drawAxis(line);
    REQUIRE(axis.values == plot.drawAxis(line).values);
    REQUIRE(axis.count == static_cast<long long>(time.size()));
}

TEST_CASE("a line's own time beats the time every line shares", "[plot]")
{
    const std::vector<double> a = ramp(1000, 0.0, 1.0);
    const std::vector<double> b = ramp(500, 0.0, 1.0);
    const std::vector<double> shared = ramp(1000, 0.0, 0.5);
    const std::vector<double> own = ramp(500, 100.0, 2.0);
    Plot plot;
    const int first = plot.addLine(a.data(), 1000);
    const int second = plot.addLine(b.data(), 500);
    plot.setTime(shared.data(), 1000);
    plot.setLineTime(second, own.data(), 500);
    REQUIRE(plot.xExtent(first).high == 499.5);
    REQUIRE(plot.xExtent(second).low == 100.0);
    REQUIRE(plot.xExtent(second).high == 1098.0);
}

TEST_CASE("a logarithmic x is folded per column and places each point", "[plot]")
{
    const std::vector<double> values = walk(1000000);
    Plot plot;
    plot.setIndexAxis(1.0, 1.0);
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    REQUIRE(plot.xPositiveMinimum(line) == 1.0);
    plot.setPaneColumns(1024);
    plot.setView(1.0, 1e6, true);
    const PlotLine drawn = plot.drawLine(line);
    REQUIRE(drawn.xs != nullptr);
    // The first columns hold a sample or two each, at their own x.
    REQUIRE(drawn.xs[0] == 1.0);
    REQUIRE(drawn.values[0] == values[0]);
    for (long long i = 1; i < drawn.count; ++i) {
        REQUIRE(drawn.xs[i] >= drawn.xs[i - 1]);
    }
}

// --- the figure ------------------------------------------------------------------

TEST_CASE("a figure draws its lines inside the pane, numbered on both axes", "[figure]")
{
    std::vector<double> sine(2000);
    for (std::size_t i = 0; i < sine.size(); ++i) {
        sine[i] = std::sin(static_cast<double>(i) / 100.0);
    }
    Figure figure = figureOf({sine});
    const Scene scene = figure.scene();
    REQUIRE(scene.message.empty());
    REQUIRE(scene.lines.size() == 1);
    const PaneRect& a = scene.area;
    REQUIRE(a.x > 0.0);
    REQUIRE(a.x + a.width < 800.0);
    REQUIRE(a.y + a.height < 500.0);
    for (const auto& run : scene.lines.front().runs) {
        for (const Point& p : run) {
            REQUIRE(p.x() >= a.x - 1e-9);
            REQUIRE(p.x() <= a.x + a.width + 1e-9);
            REQUIRE(p.y() >= a.y - 1e-9);
            REQUIRE(p.y() <= a.y + a.height + 1e-9);
        }
    }
    REQUIRE_FALSE(scene.lines.front().triangles.empty());
    REQUIRE(scene.lines.front().triangles.size() % 3 == 0);

    int left = 0;
    int foot = 0;
    for (const TextItem& text : scene.texts()) {
        if (text.at.x() < a.x) {
            ++left;
        }
        if (text.at.y() > a.y + a.height) {
            ++foot;
        }
    }
    REQUIRE(left >= 3);
    REQUIRE(foot >= 3);
    REQUIRE_FALSE(scene.under.empty());
}

TEST_CASE("the wheel holds the value under the pointer and a double click puts it back", "[figure]")
{
    Figure figure = figureOf({walk(100000)});
    const Scene before = figure.scene();
    const PaneRect a = before.area;
    const double px = a.x + 0.3 * a.width;
    const double py = a.y + 0.6 * a.height;
    const double x = figure.camera().dataXAt(px, py);
    const double y = figure.camera().dataYAt(py, px);

    figure.wheel(px, py, 3 * 120.0, {});
    const Scene zoomed = figure.scene();
    REQUIRE(zoomed.x.high - zoomed.x.low < before.x.high - before.x.low);
    REQUIRE(zoomed.y.high - zoomed.y.low < before.y.high - before.y.low);
    REQUIRE(figure.camera().dataXAt(px, py) == Approx(x));
    REQUIRE(figure.camera().dataYAt(py, px) == Approx(y));

    SECTION("Shift zooms across alone, Control up alone")
    {
        figure.resetView();
        (void)figure.scene();
        figure.wheel(px, py, 120.0, Modifiers{true, false, false});
        Scene shifted = figure.scene();
        REQUIRE(shifted.y.low == before.y.low);
        REQUIRE(shifted.y.high == before.y.high);
        REQUIRE(shifted.x.high - shifted.x.low < before.x.high - before.x.low);
        figure.resetView();
        figure.wheel(px, py, 120.0, Modifiers{false, true, false});
        shifted = figure.scene();
        REQUIRE(shifted.x.low == before.x.low);
        REQUIRE(shifted.x.high == before.x.high);
        REQUIRE(shifted.y.high - shifted.y.low < before.y.high - before.y.low);
    }
    SECTION("keycaps read the axes off the keycaps")
    {
        FigureSettings settings = figure.settings();
        settings.zoomModifiers = ZoomModifiers::Keycaps;
        figure.setSettings(settings);
        figure.resetView();
        (void)figure.scene();
        figure.wheel(px, py, 120.0, Modifiers{true, false, false});
        Scene shifted = figure.scene();
        REQUIRE(shifted.x.low == before.x.low);
        REQUIRE(shifted.x.high == before.x.high);
        REQUIRE(shifted.y.high - shifted.y.low < before.y.high - before.y.low);
        figure.resetView();
        figure.wheel(px, py, 120.0, Modifiers{false, true, false});
        shifted = figure.scene();
        REQUIRE(shifted.y.low == before.y.low);
        REQUIRE(shifted.y.high == before.y.high);
        REQUIRE(shifted.x.high - shifted.x.low < before.x.high - before.x.low);
        const std::string saved = figure.state();
        REQUIRE(saved.find("\"zoomModifiers\":\"keycaps\"") != std::string::npos);
        settings.zoomModifiers = ZoomModifiers::Viewer;
        figure.setSettings(settings);
        REQUIRE(figure.restore(saved));
        REQUIRE(figure.settings().zoomModifiers == ZoomModifiers::Keycaps);
    }
    SECTION("a double click is the whole of it again")
    {
        figure.doubleClick(px, py, Button::Left);
        const Scene again = figure.scene();
        REQUIRE(again.x.low == before.x.low);
        REQUIRE(again.x.high == before.x.high);
        REQUIRE(again.y.low == before.y.low);
        REQUIRE(again.y.high == before.y.high);
    }
}

TEST_CASE("a drag pans, and may leave the data but not lose it", "[figure]")
{
    Figure figure = figureOf({ramp(1000, 0.0, 1.0)});
    const Scene before = figure.scene();
    const PaneRect a = before.area;
    const double cx = a.x + a.width / 2.0;
    const double cy = a.y + a.height / 2.0;
    figure.press(cx, cy, Button::Left, {});
    figure.move(cx + 50.0, cy, {});
    figure.release(cx + 50.0, cy, Button::Left, {});
    const Scene moved = figure.scene();
    const double span = before.x.high - before.x.low;
    REQUIRE(moved.x.low == Approx(before.x.low - 50.0 / a.width * span));

    // Dragged far right: a quarter of the window stays over the data.
    figure.press(cx, cy, Button::Left, {});
    figure.move(cx + 10.0 * a.width, cy, {});
    figure.release(cx + 10.0 * a.width, cy, Button::Left, {});
    const Scene far = figure.scene();
    REQUIRE(far.x.high == Approx(before.x.low + 0.25 * span));
}

TEST_CASE("a right drag zooms to the band it drew, and a slip is not a band", "[figure]")
{
    Figure figure = figureOf({walk(50000)});
    const Scene before = figure.scene();
    const PaneRect a = before.area;
    const double x0 = a.x + 0.2 * a.width;
    const double x1 = a.x + 0.5 * a.width;
    const double y0 = a.y + 0.25 * a.height;
    const double y1 = a.y + 0.75 * a.height;
    const double lowX = figure.camera().dataXAt(x0, y0);
    const double highX = figure.camera().dataXAt(x1, y0);
    figure.press(x0, y0, Button::Right, {});
    figure.move(x1, y1, {});
    const Scene drawing = figure.scene();
    REQUIRE(drawing.band.has_value());
    REQUIRE(drawing.band->width == Approx(x1 - x0));
    figure.release(x1, y1, Button::Right, {});
    const Scene after = figure.scene();
    REQUIRE_FALSE(after.band.has_value());
    REQUIRE(after.x.low == Approx(lowX));
    REQUIRE(after.x.high == Approx(highX));

    figure.press(x0, y0, Button::Right, {});
    figure.release(x0 + 3.0, y0 + 3.0, Button::Right, {});
    REQUIRE(figure.scene().x.low == after.x.low);
}

TEST_CASE("Shift and a right drag zoom y alone, and Control zooms x alone", "[figure]")
{
    Figure figure = figureOf({walk(50000)});
    FigureSettings modifiers = figure.settings();
    modifiers.zoomModifiers = ZoomModifiers::Keycaps;
    figure.setSettings(modifiers);
    const Scene before = figure.scene();
    const PaneRect a = before.area;
    const double x0 = a.x + 0.2 * a.width;
    const double x1 = a.x + 0.55 * a.width;
    const double y0 = a.y + 0.2 * a.height;
    const double y1 = a.y + 0.6 * a.height;

    Modifiers shift;
    shift.shift = true;
    figure.press(x0, y0, Button::Right, shift);
    figure.move(x1, y1, shift);
    const Scene yDrawing = figure.scene();
    REQUIRE(yDrawing.band.has_value());
    REQUIRE(yDrawing.band->x == Approx(a.x));
    REQUIRE(yDrawing.band->width == Approx(a.width));
    figure.release(x1, y1, Button::Right, shift);
    const Scene yZoomed = figure.scene();
    REQUIRE(yZoomed.x.low == before.x.low);
    REQUIRE(yZoomed.x.high == before.x.high);
    REQUIRE(yZoomed.y.high - yZoomed.y.low < before.y.high - before.y.low);

    figure.resetView();
    Modifiers control;
    control.control = true;
    figure.press(x0, y0, Button::Right, control);
    figure.move(x1, y1, control);
    const Scene xDrawing = figure.scene();
    REQUIRE(xDrawing.band.has_value());
    REQUIRE(xDrawing.band->y == Approx(a.y));
    REQUIRE(xDrawing.band->height == Approx(a.height));
    figure.release(x1, y1, Button::Right, control);
    const Scene xZoomed = figure.scene();
    REQUIRE(xZoomed.y.low == before.y.low);
    REQUIRE(xZoomed.y.high == before.y.high);
    REQUIRE(xZoomed.x.high - xZoomed.x.low < before.x.high - before.x.low);

    // Both keys take both axes.
    figure.resetView();
    Modifiers both = shift;
    both.control = true;
    figure.press(x0, y0, Button::Right, both);
    figure.release(x1, y1, Button::Right, both);
    const Scene bothZoomed = figure.scene();
    REQUIRE(bothZoomed.x.high - bothZoomed.x.low < before.x.high - before.x.low);
    REQUIRE(bothZoomed.y.high - bothZoomed.y.low < before.y.high - before.y.low);

    // A left drag still pans, and does not zoom.
    figure.resetView();
    const Scene home = figure.scene();
    figure.press(a.x + 100.0, a.y + 100.0, Button::Left, {});
    figure.move(a.x + 160.0, a.y + 100.0, {});
    figure.release(a.x + 160.0, a.y + 100.0, Button::Left, {});
    const Scene panned = figure.scene();
    REQUIRE(panned.x.low < home.x.low);
    REQUIRE(panned.y.low == Approx(home.y.low));
    REQUIRE(panned.y.high == Approx(home.y.high));

    // Flipped, Shift is still data y, and the band lies along y, which now
    // runs across the pane.
    figure.resetView();
    FigureSettings settings = figure.settings();
    settings.flipped = true;
    figure.setSettings(settings);
    const Scene flipped = figure.scene();
    const PaneRect& f = flipped.area;
    figure.press(f.x + 0.2 * f.width, f.y + 0.25 * f.height, Button::Right, shift);
    figure.move(f.x + 0.7 * f.width, f.y + 0.6 * f.height, shift);
    const Scene flippedBand = figure.scene();
    REQUIRE(flippedBand.band.has_value());
    REQUIRE(flippedBand.band->y == Approx(f.y));
    REQUIRE(flippedBand.band->height == Approx(f.height));
    figure.release(f.x + 0.7 * f.width, f.y + 0.6 * f.height, Button::Right, shift);
    const Scene flippedZoom = figure.scene();
    REQUIRE(flippedZoom.x.low == flipped.x.low);
    REQUIRE(flippedZoom.x.high == flipped.x.high);
    REQUIRE(flippedZoom.y.high - flippedZoom.y.low < flipped.y.high - flipped.y.low);
}

TEST_CASE("a scaled line keeps the sample under the pointer through a wheel, a pan and a band",
          "[figure]")
{
    std::vector<double> sine(400);
    for (std::size_t i = 0; i < sine.size(); ++i) {
        sine[i] = 1000.0 * std::sin(static_cast<double>(i) / 30.0) + 5000.0;
    }
    Figure figure = figureOf({ramp(400, 0.0, 1.0), sine});
    const Scene first = figure.scene();
    const Point held = sampleAt(first, 1, 200);

    // Alt and Control scale the line under the pointer, and only it.
    figure.wheel(held.x(), held.y(), 2 * 120.0, Modifiers{false, true, true});
    const Scene scaled = figure.scene();
    REQUIRE(figure.lineSettings(1).scale > 1.0);
    REQUIRE(figure.lineSettings(0).scale == 1.0);
    REQUIRE(sampleAt(scaled, 1, 200).y() == Approx(held.y()).margin(1e-6));
    REQUIRE(std::abs(sampleAt(scaled, 1, 150).y() - held.y()) >
            std::abs(sampleAt(first, 1, 150).y() - held.y()));
    REQUIRE(sampleAt(scaled, 0, 100).y() == Approx(sampleAt(first, 0, 100).y()));
    REQUIRE(scaled.x.low == first.x.low);

    // A pan moves every line by the pixels it moved.
    const PaneRect a = scaled.area;
    figure.press(a.x + 100.0, a.y + 100.0, Button::Left, {});
    figure.move(a.x + 100.0, a.y + 130.0, {});
    figure.release(a.x + 100.0, a.y + 130.0, Button::Left, {});
    const Scene panned = figure.scene();
    REQUIRE(sampleAt(panned, 1, 200).y() == Approx(held.y() + 30.0));
    REQUIRE(sampleAt(panned, 0, 100).y() == Approx(sampleAt(scaled, 0, 100).y() + 30.0));

    // A band maps itself onto the pane for every line.
    const double top = a.y + 0.2 * a.height;
    const double bottom = a.y + 0.8 * a.height;
    const Point one = sampleAt(panned, 1, 200);
    const Point zero = sampleAt(panned, 0, 200);
    figure.press(a.x + 0.1 * a.width, top, Button::Right, {});
    figure.release(a.x + 0.9 * a.width, bottom, Button::Right, {});
    const Scene banded = figure.scene();
    const auto mapped = [&](double y) { return a.y + (y - top) / (bottom - top) * a.height; };
    REQUIRE(sampleAt(banded, 1, 0).x() < a.x); // drawn off the left, clipped by the host
    REQUIRE(drawnOf(banded, 1).runs.front().size() > 0);
    // Find sample 200 again: the run now starts where the window does.
    const auto findSample = [&](const Scene& scene, int line, double x) {
        const auto& run = drawnOf(scene, line).runs.front();
        return *std::min_element(run.begin(), run.end(), [&](const Point& p, const Point& q) {
            return std::abs(p.x() - x) < std::abs(q.x() - x);
        });
    };
    const double x200 = a.x + (one.x() - (a.x + 0.1 * a.width)) / (0.8 * a.width) * a.width;
    REQUIRE(findSample(banded, 1, x200).y() == Approx(mapped(one.y())).margin(0.5));
    REQUIRE(findSample(banded, 0, x200).y() == Approx(mapped(zero.y())).margin(0.5));
}

TEST_CASE("Alt and a drag move one line, and Control and a click put it back", "[figure]")
{
    Figure figure = figureOf({ramp(300, 0.0, 1.0), ramp(300, 300.0, -1.0)});
    const Scene first = figure.scene();
    const Point at = sampleAt(first, 1, 50);
    figure.press(at.x(), at.y(), Button::Left, Modifiers{false, false, true});
    figure.move(at.x(), at.y() + 40.0, {});
    figure.release(at.x(), at.y() + 40.0, Button::Left, {});
    const Scene moved = figure.scene();
    REQUIRE(sampleAt(moved, 1, 50).y() == Approx(at.y() + 40.0));
    REQUIRE(sampleAt(moved, 0, 50).y() == Approx(sampleAt(first, 0, 50).y()));
    REQUIRE(figure.lineSettings(1).shift != 0.0);
    // ...and the pane did not move under the drag: a moved line is numbered on
    // the common axis, not beside it.
    REQUIRE(moved.area.x == first.area.x);

    const Point now = sampleAt(moved, 1, 50);
    figure.press(now.x(), now.y(), Button::Left, Modifiers{false, true, false});
    figure.release(now.x(), now.y(), Button::Left, {});
    REQUIRE(figure.lineSettings(1).shift == 0.0);
    REQUIRE(figure.lineSettings(1).scale == 1.0);
    const Scene back = figure.scene();
    REQUIRE(sampleAt(back, 1, 50).y() == Approx(at.y()));
    REQUIRE(back.area.x == first.area.x);

    SECTION("the middle button moves a line without Alt")
    {
        figure.press(at.x(), at.y(), Button::Middle, {});
        figure.move(at.x(), at.y() - 25.0, {});
        figure.release(at.x(), at.y() - 25.0, Button::Middle, {});
        REQUIRE(sampleAt(figure.scene(), 1, 50).y() == Approx(at.y() - 25.0));
    }
}

TEST_CASE("an axis of its own waits for a second line", "[figure]")
{
    const std::vector<double> a = ramp(100, 0.0, 1.0);
    const std::vector<double> b = ramp(100, 1e6, 1e3);
    Figure figure = figureOf({a});
    LineSettings own;
    own.ownAxis = true;
    own.axisLabel = "volts";
    figure.setLineSettings(0, own);
    const Scene alone = figure.scene();
    figure.plot().addLine(b.data(), 100);
    figure.setLineSettings(1, own);
    figure.setLineSettings(0, LineSettings{});
    const Scene beside = figure.scene();
    REQUIRE(beside.area.x > alone.area.x);
    // The common axis is the first line's alone, and the second spans the pane
    // on its own.
    REQUIRE(beside.y.high < 1000.0);
    const auto& run = drawnOf(beside, 1).runs.front();
    REQUIRE(run.front().y() > beside.area.y + 0.5 * beside.area.height);
    REQUIRE(run.back().y() < beside.area.y + 0.5 * beside.area.height);
    bool named = false;
    for (const TextItem& text : beside.texts()) {
        named = named || (text.text == "volts" && text.turn == -90.0);
    }
    REQUIRE(named);
}

TEST_CASE("stacked lines each fill a band of the pane, the first at the top", "[figure]")
{
    Figure figure = figureOf({walk(500), ramp(500, -3.0, 0.01), ramp(500, 1e4, 1.0)});
    FigureSettings settings = figure.settings();
    settings.stacked = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const PaneRect& a = scene.area;
    for (int line = 0; line < 3; ++line) {
        const double top = a.y + line * a.height / 3.0;
        const double bottom = a.y + (line + 1) * a.height / 3.0;
        double highest = 1e300;
        double lowest = -1e300;
        for (const Point& p : drawnOf(scene, line).runs.front()) {
            REQUIRE(p.y() >= top - 1e-6);
            REQUIRE(p.y() <= bottom + 1e-6);
            highest = std::min(highest, p.y());
            lowest = std::max(lowest, p.y());
        }
        // ...and fills most of it.
        REQUIRE(lowest - highest > 0.8 * a.height / 3.0);
    }
}

TEST_CASE("a flipped figure draws x up the pane and y across it", "[figure]")
{
    Figure figure = figureOf({ramp(200, 0.0, 2.0)});
    FigureSettings settings = figure.settings();
    settings.flipped = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const auto& run = drawnOf(scene, 0).runs.front();
    REQUIRE(run.front().y() > run.back().y());
    REQUIRE(run.front().x() < run.back().x());
    // The modifiers name the pane's directions: Shift is across it, which is
    // now y, and Control is up it, which is now x.
    const PaneRect& a = scene.area;
    figure.wheel(a.x + a.width / 2.0, a.y + a.height / 2.0, 120.0, Modifiers{true, false, false});
    Scene zoomed = figure.scene();
    REQUIRE(zoomed.y.high - zoomed.y.low < scene.y.high - scene.y.low);
    REQUIRE(zoomed.x.low == scene.x.low);
    figure.resetView();
    figure.wheel(a.x + a.width / 2.0, a.y + a.height / 2.0, 120.0, Modifiers{false, true, false});
    zoomed = figure.scene();
    REQUIRE(zoomed.x.high - zoomed.x.low < scene.x.high - scene.x.low);
    REQUIRE(zoomed.y.low == scene.y.low);
}

TEST_CASE("the crosshair reads the sample under the pointer, written as the axis writes",
          "[figure]")
{
    const std::vector<double> values = ramp(300, 10.0, 0.5);
    Figure figure = figureOf({values});
    const Scene first = figure.scene();
    const Point at = sampleAt(first, 0, 120);
    figure.hover(at.x() + 1.0, at.y() - 1.0);
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    REQUIRE(read.reading.line == 0);
    REQUIRE(read.reading.x == 120.0);
    REQUIRE(read.reading.y == values[120]);
    REQUIRE(read.reading.at.x() == Approx(at.x()));
    REQUIRE_FALSE(read.reading.xText.empty());
    REQUIRE_FALSE(read.reading.yText.empty());
    figure.leave();
    REQUIRE_FALSE(figure.scene().reading.valid);

    FigureSettings settings = figure.settings();
    settings.cursor = false;
    figure.setSettings(settings);
    figure.hover(at.x(), at.y());
    REQUIRE_FALSE(figure.scene().reading.valid);
}

TEST_CASE("markers are drawn only where a line is its samples", "[figure]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0), walk(100000)});
    FigureSettings settings = figure.settings();
    settings.markers = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(drawnOf(scene, 0).markers.size() == 100);
    REQUIRE(drawnOf(scene, 1).markers.empty());
}

TEST_CASE("a logarithmic axis with nothing above zero says so and takes no gestures", "[figure]")
{
    Figure figure = figureOf({ramp(100, -100.0, 0.5)});
    FigureSettings settings = figure.settings();
    settings.yLog = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE_FALSE(scene.message.empty());
    const PaneRect& a = scene.area;
    figure.wheel(a.x + 10.0, a.y + 10.0, 600.0, {});
    REQUIRE(figure.scene().x.low == scene.x.low);
    REQUIRE(figure.scene().x.high == scene.x.high);
}

TEST_CASE("the legend sits in the corner asked for, inside the pane", "[figure]")
{
    Figure figure = figureOf({ramp(10, 0.0, 1.0), ramp(10, 1.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.legend = true;
    for (const Corner corner :
         {Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight}) {
        settings.legendCorner = corner;
        figure.setSettings(settings);
        const Scene scene = figure.scene();
        REQUIRE(scene.legend.size() == 2);
        REQUIRE(scene.legend[1].name == "line 1");
        const PaneRect& a = scene.area;
        const PaneRect& r = scene.legendRect;
        REQUIRE(r.x >= a.x);
        REQUIRE(r.y >= a.y);
        REQUIRE(r.x + r.width <= a.x + a.width);
        REQUIRE(r.y + r.height <= a.y + a.height);
        const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
        const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
        REQUIRE((r.x + r.width / 2.0 < a.x + a.width / 2.0) == left);
        REQUIRE((r.y + r.height / 2.0 < a.y + a.height / 2.0) == top);
    }
}

TEST_CASE("a view written down reads back as the same picture", "[figure]")
{
    const std::vector<double> a = walk(20000);
    const std::vector<double> b = ramp(20000, 1.0, 0.25);
    Figure figure = figureOf({a, b});
    FigureSettings settings = figure.settings();
    settings.grid = GridMode::Dense;
    settings.title = "a \"quoted\" title";
    settings.xLabel = "time";
    settings.minorNumbers = true;
    settings.colours.mode = "tol bright";
    settings.legendCorner = Corner::BottomLeft;
    figure.setSettings(settings);
    LineSettings line;
    line.colour = Rgba::of(0.25, 0.5, 0.75);
    line.ownAxis = true;
    line.axisLabel = "volts";
    figure.setLineSettings(1, line);
    const Scene before = figure.scene();
    const PaneRect& area = before.area;
    figure.wheel(area.x + 0.4 * area.width, area.y + 0.5 * area.height, 360.0, {});
    const Scene zoomed = figure.scene();
    const std::string state = figure.state();

    Figure again = figureOf({a, b});
    REQUIRE(again.restore(state));
    const Scene restored = again.scene();
    REQUIRE(restored.x.low == zoomed.x.low);
    REQUIRE(restored.x.high == zoomed.x.high);
    REQUIRE(restored.y.low == zoomed.y.low);
    REQUIRE(restored.y.high == zoomed.y.high);
    REQUIRE(again.settings().title == settings.title);
    REQUIRE(again.settings().grid == GridMode::Dense);
    REQUIRE(again.settings().colours.mode == "tol bright");
    REQUIRE(again.settings().legendCorner == Corner::BottomLeft);
    REQUIRE(again.lineSettings(1).axisLabel == "volts");
    REQUIRE(again.lineSettings(1).colour.has_value());
    const std::vector<TextItem> restoredTexts = restored.texts();
    const std::vector<TextItem> zoomedTexts = zoomed.texts();
    REQUIRE(restoredTexts.size() == zoomedTexts.size());
    for (std::size_t i = 0; i < restoredTexts.size(); ++i) {
        REQUIRE(restoredTexts[i].text == zoomedTexts[i].text);
    }
    REQUIRE(restored.lines.size() == zoomed.lines.size());
    for (std::size_t i = 0; i < restored.lines.size(); ++i) {
        REQUIRE(restored.lines[i].runs == zoomed.lines[i].runs);
    }
    REQUIRE(again.state() == state);

    SECTION("what is not a view is refused, and a setting it cannot read costs only that")
    {
        Figure other = figureOf({a});
        REQUIRE_FALSE(other.restore("not json"));
        REQUIRE_FALSE(other.restore("{\"grid\":\"dense\"}"));
        REQUIRE(other.settings().grid == GridMode::Loose);
        REQUIRE(other.restore("{\"plotcore\":1,\"grid\":7,\"title\":\"kept\"}"));
        REQUIRE(other.settings().grid == GridMode::Loose);
        REQUIRE(other.settings().title == "kept");
    }
}

TEST_CASE("changing a scale puts the view back, and changing a title does not", "[figure]")
{
    Figure figure = figureOf({ramp(1000, 1.0, 1.0)});
    const Scene scene = figure.scene();
    const PaneRect& a = scene.area;
    figure.wheel(a.x + a.width / 2.0, a.y + a.height / 2.0, 240.0, {});
    REQUIRE(figure.camera().zoomed());
    FigureSettings settings = figure.settings();
    settings.title = "kept";
    figure.setSettings(settings);
    REQUIRE(figure.camera().zoomed());
    settings.xLog = true;
    figure.setSettings(settings);
    REQUIRE_FALSE(figure.camera().zoomed());
}

TEST_CASE("a colour nobody chose follows the ground, and one somebody chose stays", "[figure]")
{
    Figure figure = figureOf({ramp(10, 0.0, 1.0)});
    FigureSettings settings = figure.settings();
    REQUIRE(settings.dark);
    REQUIRE_FALSE(settings.colours.custom);
    settings.colours.mode = "same";
    // Held as values, as a saved view or a host's copy holds them, and not
    // chosen: the ground's are drawn.
    settings.colours.single = LineColours::defaults(true).single;
    figure.setSettings(settings);
    REQUIRE(figure.scene().lines.front().colour == LineColours::defaults(true).single);
    settings.dark = false;
    figure.setSettings(settings);
    REQUIRE(figure.scene().lines.front().colour == LineColours::defaults(false).single);

    settings.colours.single = Rgba::of(0.2, 0.4, 0.6);
    settings.colours.custom = true;
    figure.setSettings(settings);
    REQUIRE(figure.scene().lines.front().colour == Rgba::of(0.2, 0.4, 0.6));
    settings.dark = true;
    figure.setSettings(settings);
    REQUIRE(figure.scene().lines.front().colour == Rgba::of(0.2, 0.4, 0.6));

    SECTION("a view written before the flag says by its colours whether they were chosen")
    {
        Figure old = figureOf({ramp(10, 0.0, 1.0)});
        REQUIRE(old.restore(R"({"plotcore":1,"colours":{"mode":"same","single":"#ffffff"}})"));
        REQUIRE_FALSE(old.settings().colours.custom);
        REQUIRE(old.restore(R"({"plotcore":1,"colours":{"mode":"same","single":"#336699"}})"));
        REQUIRE(old.settings().colours.custom);
    }
}

TEST_CASE("a window finer than what is held is drawn at what is held", "[plot]")
{
    // With nothing to read below the base, the closer look is the base itself
    // -- not the whole-line summary, which drew two points across this window.
    const std::vector<double> values = walk(1000000, 997);
    Plot plot;
    plot.setBudgetBytes(1 << 20);
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    const long long base = plot.baseBucket(line);
    REQUIRE(base > 1);
    plot.setPaneColumns(704);
    plot.setView(4000.0, 4100.0, false);
    const PlotLine drawn = plot.drawLine(line);
    REQUIRE(drawn.summarised);
    REQUIRE(drawn.positions != nullptr);
    // Around the window the points are a base bucket's extremes apart, where
    // the summary's are hundreds of elements apart.
    std::vector<double> near;
    for (long long i = 0; i < drawn.count; ++i) {
        if (drawn.positions[i] >= 3000.0 && drawn.positions[i] < 5000.0) {
            near.push_back(drawn.positions[i]);
        }
    }
    REQUIRE(static_cast<long long>(near.size()) >= 2000 / base);
    for (std::size_t i = 1; i < near.size(); ++i) {
        REQUIRE(near[i] - near[i - 1] < 2.0 * static_cast<double>(base));
    }
    requireElements(drawn, values);
}

TEST_CASE("the crosshair reads nothing that is drawn off the pane", "[figure]")
{
    Figure figure = figureOf({ramp(10, 0.0, 1.0)});
    (void)figure.scene();
    figure.setViewRange(3.2, 3.4, 0.0, 10.0);
    const Scene scene = figure.scene();
    REQUIRE(scene.x.low == Approx(3.2));
    const PaneRect& a = scene.area;
    figure.hover(a.x + a.width / 2.0, a.y + a.height / 2.0);
    REQUIRE_FALSE(figure.scene().reading.valid);
}

TEST_CASE("a drawn line carries its points in the data's own units too", "[figure]")
{
    const std::vector<double> values = ramp(200, 10.0, 0.5);
    Figure figure = figureOf({values, ramp(200, 0.0, 1.0)});
    for (const bool flipped : {false, true}) {
        for (const bool yLog : {false, true}) {
            FigureSettings settings = figure.settings();
            settings.flipped = flipped;
            settings.yLog = yLog;
            figure.setSettings(settings);
            LineSettings own;
            own.ownAxis = true;
            figure.setLineSettings(0, own);
            const Scene scene = figure.scene();
            const DrawnLine& line = drawnOf(scene, 0);
            REQUIRE(line.own);
            REQUIRE(line.numbered);
            REQUIRE_FALSE(line.yLogarithmic); // an axis of its own is linear
            REQUIRE(line.values.size() == line.runs.size());
            const auto& run = line.values.front();
            REQUIRE(run.size() == 200);
            for (std::size_t i = 0; i < run.size(); ++i) {
                REQUIRE(run[i].x() == Approx(static_cast<double>(i)));
                REQUIRE(run[i].y() == Approx(values[i]));
            }
            const DrawnLine& other = drawnOf(scene, 1);
            REQUIRE_FALSE(other.own);
            REQUIRE(other.yLogarithmic == yLog);
            REQUIRE(other.y.low == Approx(scene.y.low));
            REQUIRE(other.y.high == Approx(scene.y.high));
            for (std::size_t i = 1; i < other.values.back().size(); ++i) {
                REQUIRE(other.values.back()[i].y() > other.values.back()[i - 1].y());
            }
        }
    }
}

// --- x axes of their own --------------------------------------------------------

namespace {

/// Two lines over different things: 101 samples a second apart, from 0, and 51
/// from 100 to 200 -- the second on an x axis of its own, or both.
Figure overTwo(bool both, bool flipped = false, bool xLog = false)
{
    Figure figure = figureOf({ramp(101, 1.0, 1.0), ramp(51, 0.0, 2.0)});
    figure.plot().setLineIndexAxis(1, 100.0, 2.0);
    FigureSettings settings = figure.settings();
    settings.flipped = flipped;
    settings.xLog = xLog;
    figure.setSettings(settings);
    LineSettings own;
    own.ownXAxis = true;
    own.xAxisLabel = "Frequency [Hz]";
    figure.setLineSettings(1, own);
    if (both) {
        own.xAxisLabel = "Time [s]";
        figure.setLineSettings(0, own);
    }
    return figure;
}

} // namespace

TEST_CASE("a line can be drawn against an x axis of its own", "[figure][ownx]")
{
    for (const bool flipped : {false, true}) {
        Figure figure = overTwo(false, flipped);
        const Scene scene = figure.scene();
        // The common axis is that of the other line alone.
        REQUIRE(scene.x.low == Approx(0.0));
        REQUIRE(scene.x.high == Approx(100.0));
        REQUIRE(scene.sideAxes.size() == 1);
        const SceneAxis& axis = scene.sideAxes.front();
        REQUIRE(axis.ofX);
        REQUIRE(axis.line == 1);
        REQUIRE(axis.window.low == Approx(100.0));
        REQUIRE(axis.window.high == Approx(200.0));
        REQUIRE(axis.label == "Frequency [Hz]");
        REQUIRE_FALSE(axis.ticks.values.empty());
        // Under the pane, or left of a flipped one, and as long as that side.
        if (flipped) {
            REQUIRE(axis.box.x + axis.box.width <= scene.area.x);
            REQUIRE(axis.box.height == Approx(scene.area.height));
        }
        else {
            REQUIRE(axis.box.y >= scene.area.y + scene.area.height);
            REQUIRE(axis.box.y + axis.box.height <= scene.height);
            REQUIRE(axis.box.width == Approx(scene.area.width));
        }
        // Both lines go from edge to edge, and carry their own x.
        for (const int line : {0, 1}) {
            const auto& run = drawnOf(scene, line).values.front();
            const double from = line == 0 ? 0.0 : 100.0;
            REQUIRE(run.front().x() == Approx(from).margin(1e-9));
            REQUIRE(run.back().x() == Approx(from + 100.0));
            const std::optional<Point> first = figure.pixelAt(from, line == 0 ? 1.0 : 0.0, line);
            const std::optional<Point> last = figure.pixelAt(from + 100.0, 0.0, line);
            REQUIRE(first.has_value());
            REQUIRE(last.has_value());
            const double start = flipped ? first->y() : first->x();
            const double end = flipped ? last->y() : last->x();
            REQUIRE(start == Approx(flipped ? scene.area.y + scene.area.height : scene.area.x));
            REQUIRE(end == Approx(flipped ? scene.area.y : scene.area.x + scene.area.width));
        }
    }
}

TEST_CASE("an x axis of a line's own is zoomed by the share of the common one", "[figure][ownx]")
{
    for (const bool both : {false, true}) {
        Figure figure = overTwo(both);
        const Scene whole = figure.scene();
        // With no line on it the common axis is a nominal one, which is not
        // numbered, named or ruled.
        REQUIRE(whole.sideAxes.size() == (both ? 2u : 1u));
        REQUIRE(whole.xAxis.ticks.values.empty() == both);
        REQUIRE(whole.xAxis.grid.empty() == both);
        const double low = both ? 0.25 : 25.0;
        figure.setViewRange(low, 2.0 * low, 0.0, 50.0);
        const Scene scene = figure.scene();
        for (const SceneAxis& axis : scene.sideAxes) {
            const double from = axis.line == 0 ? 0.0 : 100.0;
            const auto seen = figure.lineView(axis.line);
            REQUIRE(seen.has_value());
            REQUIRE((*seen)[0].low == Approx(from + 25.0));
            REQUIRE((*seen)[1].high == Approx(50.0));
            REQUIRE(axis.window.low == Approx(from + 25.0));
            REQUIRE(axis.window.high == Approx(from + 50.0));
        }
        // What is under a place is each line's own there, and back again.
        const double px = scene.area.x + scene.area.width / 2.0;
        const double py = scene.area.y + scene.area.height / 2.0;
        const std::optional<Point> second = figure.dataAt(px, py, 1);
        REQUIRE(second.has_value());
        REQUIRE(second->x() == Approx(137.5));
        const std::optional<Point> back = figure.pixelAt(second->x(), second->y(), 1);
        REQUIRE(back.has_value());
        REQUIRE(back->x() == Approx(px));
        REQUIRE(back->y() == Approx(py));
    }
}

TEST_CASE("the share in the window is kept as the last line leaves the common x", "[figure][ownx]")
{
    Figure figure = overTwo(false);
    (void)figure.scene();
    figure.setViewRange(25.0, 50.0, 0.0, 50.0);
    const auto seconds = [&] { return drawnOf(figure.scene(), 0).x; };
    REQUIRE(seconds().low == Approx(25.0));
    LineSettings own = figure.lineSettings(0);
    for (const bool alone : {true, false, true}) {
        own.ownXAxis = alone;
        figure.setLineSettings(0, own);
        REQUIRE(seconds().low == Approx(25.0));
        REQUIRE(seconds().high == Approx(50.0));
        REQUIRE(drawnOf(figure.scene(), 1).x.low == Approx(125.0));
    }
    // And a view that was saved so is put back as it was.
    Figure other = overTwo(false);
    (void)other.scene();
    REQUIRE(other.restore(figure.state()));
    REQUIRE(drawnOf(other.scene(), 0).x.low == Approx(25.0));
    REQUIRE(drawnOf(other.scene(), 1).x.high == Approx(150.0));
}

TEST_CASE("the reading of a line on an x axis of its own is its own x", "[figure][ownx]")
{
    Figure figure = overTwo(true);
    LineSettings clock = figure.lineSettings(0);
    clock.xAxisClock = true;
    figure.setLineSettings(0, clock);
    (void)figure.scene();
    for (const int line : {0, 1}) {
        const double x = line == 0 ? 90.0 : 120.0;
        const double y = line == 0 ? 91.0 : 20.0;
        const std::optional<Point> at = figure.pixelAt(x, y, line);
        REQUIRE(at.has_value());
        const std::optional<Picked> picked = figure.pointAt(at->x(), at->y(), 6.0);
        REQUIRE(picked.has_value());
        REQUIRE(picked->line == line);
        REQUIRE(picked->x == Approx(x));
        figure.hover(at->x(), at->y());
        const Scene scene = figure.scene();
        REQUIRE(scene.reading.valid);
        REQUIRE(scene.reading.line == line);
        REQUIRE(scene.reading.x == Approx(x));
        REQUIRE(scene.reading.at.x() == Approx(at->x()));
        REQUIRE(scene.reading.xText == (line == 0 ? "1:30" : "120"));
        // The axis of seconds is written as a clock too, and the other is not.
        const SceneAxis& seconds = scene.sideAxes.front();
        REQUIRE(seconds.line == 0);
        REQUIRE(std::any_of(seconds.ticks.texts.begin(), seconds.ticks.texts.end(),
                            [](const TickLabel& t) { return t.text.find(':') != t.text.npos; }));
    }
}

TEST_CASE("what is marked on a line on an x axis of its own is at its x", "[figure][ownx]")
{
    Figure figure = overTwo(false);
    Reference reference;
    reference.kind = Reference::Kind::XRule;
    reference.x0 = 150.0;
    reference.line = 1;
    reference.inFit = true;
    const int id = figure.addReference(reference);
    const Scene scene = figure.scene();
    // It is no x of the common axis, which goes on being the first line's.
    REQUIRE(scene.x.high == Approx(100.0));
    const double middle = scene.area.x + scene.area.width / 2.0;
    const auto hit = figure.referenceAt(middle, scene.area.y + scene.area.height / 2.0, 3.0);
    REQUIRE(hit.has_value());
    REQUIRE(hit->id == id);
}

TEST_CASE("x axes of their own are on the figure's scale", "[figure][ownx]")
{
    Figure figure = overTwo(true, false, true);
    const Scene scene = figure.scene();
    REQUIRE(scene.message.empty());
    for (const SceneAxis& axis : scene.sideAxes) {
        REQUIRE(axis.logarithmic);
        REQUIRE(axis.window.low == Approx(axis.line == 0 ? 1.0 : 100.0));
    }
    // Halfway is halfway in decades.
    const double px = scene.area.x + scene.area.width / 2.0;
    const std::optional<Point> at = figure.dataAt(px, scene.area.y + 1.0, 1);
    REQUIRE(at.has_value());
    REQUIRE(at->x() == Approx(std::sqrt(100.0 * 200.0)));
}

TEST_CASE("a long line on an x axis of its own is folded for its own window", "[figure][ownx]")
{
    // The spike is a single sample of a million, and is only as wide as it is
    // where the fold is of the part of the line on screen.
    std::vector<double> values(1'000'000, 0.0);
    values[600'000] = 1.0;
    values[600'001] = -1.0;
    Figure figure = figureOf({ramp(11, 0.0, 0.1), values});
    figure.plot().setLineIndexAxis(1, 5000.0, 1.0);
    LineSettings own;
    own.ownXAxis = true;
    figure.setLineSettings(1, own);
    figure.setViewRange(5.9999, 6.0001, -1.0, 1.0);
    const Scene scene = figure.scene();
    const auto& runs = drawnOf(scene, 1).values;
    std::vector<Point> seen;
    for (const auto& run : runs) {
        for (const Point& p : run) {
            if (p.y() != 0.0) {
                seen.push_back(p);
            }
        }
    }
    REQUIRE(seen.size() == 2);
    REQUIRE(seen[0].x() == Approx(605'000.0).epsilon(1e-9));
    REQUIRE(seen[1].x() == Approx(605'001.0).epsilon(1e-9));
}

TEST_CASE("every kind of line is drawn on axes of its own as it is alone", "[figure][ownx]")
{
    std::vector<double> xs;
    std::vector<double> ys;
    for (int i = 0; i < 300; ++i) {
        xs.push_back(500.0 + 40.0 * std::cos(0.05 * i));
        ys.push_back(7.0 + 3.0 * std::sin(0.13 * i));
    }
    const std::vector<double> edges{500.0, 510.0, 525.0, 530.0, 560.0};
    const std::vector<double> counts{3.0, 8.0, 0.0, 5.0};
    const std::vector<double> lows = ramp(200, 3.0, 0.5);
    const std::vector<double> highs = ramp(200, 5.0, 0.7);
    const std::vector<double> cells = ramp(12, 0.0, 1.0);
    const std::vector<double> across{500.0, 510.0, 520.0, 530.0};
    const std::vector<double> up{1.0, 2.0, 3.0};
    const auto add = [&](Figure& figure, int kind) {
        Plot& plot = figure.plot();
        switch (kind) {
        case 0:
            return plot.addLine(ys.data(), 300, "line");
        case 1:
            return plot.addPoints(xs.data(), ys.data(), 300, "points");
        case 2:
            return plot.addPath(xs.data(), ys.data(), 300, "path");
        case 3:
            return plot.addBins(edges.data(), counts.data(), 4, "bins");
        case 4:
            return plot.addBand(lows.data(), highs.data(), 200, "band");
        default:
            return plot.addGrid(across.data(), 4, up.data(), 3, cells.data(), "map");
        }
    };
    for (int kind = 0; kind < 6; ++kind) {
        for (const bool flipped : {false, true}) {
            CAPTURE(kind, flipped);
            Figure alone = figureOf({});
            Figure beside = figureOf({ramp(50, 0.0, 1.0)});
            const int first = add(alone, kind);
            const int second = add(beside, kind);
            LineSettings own;
            own.ownAxis = true;
            own.ownXAxis = true;
            beside.setLineSettings(second, own);
            for (Figure* figure : {&alone, &beside}) {
                FigureSettings settings = figure->settings();
                settings.frame = FrameKind::Bare;
                settings.flipped = flipped;
                settings.legend = false;
                settings.colourBar = false;
                figure->setSettings(settings);
                // The same share of each one's whole.
                const Scene all = figure->scene();
                const double wide = all.x.high - all.x.low;
                figure->setViewRange(all.x.low + 0.2 * wide, all.x.low + 0.7 * wide, all.y.low,
                                     all.y.high);
            }
            const Scene one = alone.scene();
            const Scene two = beside.scene();
            const DrawnLine& a = drawnOf(one, first);
            const DrawnLine& b = drawnOf(two, second);
            REQUIRE(b.ownX);
            REQUIRE_FALSE(a.ownX);
            REQUIRE(b.x.low == Approx(a.x.low));
            REQUIRE(b.x.high == Approx(a.x.high));
            const auto same = [](const std::vector<Point>& p, const std::vector<Point>& q) {
                REQUIRE(p.size() == q.size());
                for (std::size_t i = 0; i < p.size(); ++i) {
                    REQUIRE(q[i].x() == Approx(p[i].x()).margin(1e-6));
                    REQUIRE(q[i].y() == Approx(p[i].y()).margin(1e-6));
                }
            };
            REQUIRE(a.runs.size() == b.runs.size());
            for (std::size_t r = 0; r < a.runs.size(); ++r) {
                same(a.runs[r], b.runs[r]);
            }
            same(a.area, b.area);
            same(a.markers, b.markers);
            REQUIRE(a.image.has_value() == b.image.has_value());
            if (a.image.has_value()) {
                REQUIRE(a.image->rgba == b.image->rgba);
            }
            REQUIRE(
                (a.image.has_value() || !a.markers.empty() || !a.runs.empty() || !a.area.empty()));
        }
    }
}

TEST_CASE("alone, a line has the common x axis whatever it asked for", "[figure][ownx]")
{
    Figure figure = overTwo(true);
    LineSettings hidden = figure.lineSettings(0);
    hidden.visible = false;
    figure.setLineSettings(0, hidden);
    const Scene scene = figure.scene();
    REQUIRE(scene.sideAxes.empty());
    REQUIRE(scene.x.low == Approx(100.0));
    REQUIRE(scene.x.high == Approx(200.0));
    // And what it asked for is kept, in a view that is saved too.
    REQUIRE(figure.lineSettings(1).ownXAxis);
    Figure other = figureOf({ramp(101, 1.0, 1.0), ramp(51, 0.0, 2.0)});
    REQUIRE(other.state().find("ownXAxis") == std::string::npos);
    other.restore(figure.state());
    REQUIRE(other.lineSettings(1).ownXAxis);
    REQUIRE(other.lineSettings(1).xAxisLabel == "Frequency [Hz]");
}

// --- a host's own lines ---------------------------------------------------------

namespace {

/// A host's lines, as the viewer's models are to a figure: answered through
/// LineSource out of a Plot the host holds, every question counted. `copies`
/// hands the host's first line over that many times, which is how ten
/// thousand lines are drawn here without holding ten thousand.
class CountingSource : public LineSource
{
public:
    explicit CountingSource(Plot& plot, int copies = 0) : plot_(plot), copies_(copies) {}

    int lineCount() const override { return copies_ > 0 ? copies_ : plot_.lineCount(); }
    int series(int line) const override { return line + seriesOffset; }
    std::string name(int line) const override { return plot_.name(of(line)); }
    long long length(int line) const override { return plot_.length(of(line)); }
    bool ready(int line) const override { return plot_.ready(of(line)); }
    LineExtent extent(int line) const override
    {
        ++extents;
        return plot_.extent(of(line));
    }
    Span xExtent(int line) const override
    {
        ++xExtents;
        return plot_.xExtent(of(line));
    }
    double xPositiveMinimum(int line) const override { return plot_.xPositiveMinimum(of(line)); }
    void setPaneColumns(int columns) override
    {
        ++news;
        plot_.setPaneColumns(columns);
    }
    void setView(double xLow, double xHigh, bool xLog) override
    {
        ++news;
        plot_.setView(xLow, xHigh, xLog);
    }
    void focus(const GestureFocus& focus) override { focused.push_back(focus); }
    void clearFocus() override { ++cleared; }
    PlotLine drawLine(int line) const override
    {
        ++draws;
        drawn.push_back(line);
        return plot_.drawLine(of(line));
    }
    PlotAxis drawAxis(int line) const override { return plot_.drawAxis(of(line)); }
    std::uint64_t generation() const override { return tell ? plot_.generation() : 0; }
    std::uint64_t lineGeneration(int line) const override
    {
        return tell ? plot_.lineGeneration(of(line)) : 0;
    }
    std::uint64_t lineId(int line) const override
    {
        return tell ? plot_.lineId(of(line)) : static_cast<std::uint64_t>(line) + 1;
    }

    int seriesOffset = 0;
    mutable int extents = 0;
    mutable int xExtents = 0;
    mutable int draws = 0;
    mutable std::vector<int> drawn;
    int news = 0;
    bool tell = false;
    std::vector<GestureFocus> focused;
    int cleared = 0;

private:
    [[nodiscard]] int of(int line) const { return copies_ > 0 ? 0 : line; }

    Plot& plot_;
    int copies_;
};

Figure figureOver(LineSource& source, double width = 800.0, double height = 500.0)
{
    Figure figure;
    figure.setSource(&source);
    figure.setSize(width, height);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    figure.setSettings(settings);
    return figure;
}

std::size_t pointsOf(const DrawnLine& line)
{
    std::size_t points = 0;
    for (const std::vector<Point>& run : line.runs) {
        points += run.size();
    }
    return points;
}

} // namespace

TEST_CASE("a figure draws a host's lines as it draws its own", "[figure][source]")
{
    const std::vector<double> first = walk(40000);
    const std::vector<double> second = ramp(3000, -5.0, 0.01);
    Figure own = figureOf({first, second});
    Plot held;
    held.addLine(first.data(), static_cast<long long>(first.size()), "line 0");
    held.addLine(second.data(), static_cast<long long>(second.size()), "line 1");
    CountingSource source(held);
    Figure hosted = figureOver(source);

    own.wheel(300.0, 200.0, 480.0, {});
    hosted.wheel(300.0, 200.0, 480.0, {});
    const Scene a = own.scene();
    const Scene b = hosted.scene();
    REQUIRE(a.area.x == b.area.x);
    REQUIRE(a.x == b.x);
    REQUIRE(a.y == b.y);
    REQUIRE(a.lines.size() == b.lines.size());
    for (std::size_t i = 0; i < a.lines.size(); ++i) {
        REQUIRE(a.lines[i].runs == b.lines[i].runs);
        REQUIRE(a.lines[i].colour == b.lines[i].colour);
    }
    REQUIRE(a.texts().size() == b.texts().size());

    // A line is coloured by the series it is, not by where it is drawn: the
    // host that left a line out before it hands over its series too.
    source.seriesOffset = 1;
    const Scene shifted = hosted.scene();
    REQUIRE(shifted.lines[0].colour == a.lines[1].colour);
    hosted.setSource(nullptr);
    REQUIRE(hosted.scene().lines.empty());
}

TEST_CASE("a zoom tells the lines where it is heading, and a pan takes it back", "[figure][source]")
{
    Plot held;
    const std::vector<double> values = walk(200000);
    held.addLine(values.data(), static_cast<long long>(values.size()), "walk");
    CountingSource source(held);
    Figure figure = figureOver(source);
    const PaneRect a = figure.scene().area;
    const double px = a.x + 0.25 * a.width;
    const double py = a.y + 0.5 * a.height;
    const double under = figure.camera().dataXAt(px, py);

    figure.wheel(px, py, 240.0, {});
    REQUIRE(source.focused.size() == 1);
    REQUIRE(source.focused.back().x == Approx(under));
    REQUIRE(source.focused.back().factor > 1.0);

    // y alone moves no x and is heading nowhere along it. Control is up
    // the pane, which is y.
    figure.wheel(px, py, 240.0, Modifiers{false, true, false});
    REQUIRE(source.focused.size() == 1);

    const int cleared = source.cleared;
    figure.press(px, py, Button::Left, {});
    figure.move(px + 30.0, py, {});
    figure.release(px + 30.0, py, Button::Left, {});
    REQUIRE(source.cleared > cleared);

    figure.press(a.x + 0.4 * a.width, a.y + 0.2 * a.height, Button::Right, {});
    figure.move(a.x + 0.6 * a.width, a.y + 0.8 * a.height, {});
    figure.release(a.x + 0.6 * a.width, a.y + 0.8 * a.height, Button::Right, {});
    REQUIRE(source.focused.size() == 2);

    const int beforeReset = source.cleared;
    figure.doubleClick(px, py, Button::Left);
    REQUIRE(source.cleared == beforeReset + 1);
}

TEST_CASE("a frame asks each line what it spans once, however many lines there are",
          "[figure][source]")
{
    Plot held;
    const std::vector<double> values = walk(5000);
    held.addLine(values.data(), static_cast<long long>(values.size()), "walk");
    CountingSource source(held, 3000);
    Figure figure = figureOver(source);
    source.extents = 0;
    source.xExtents = 0;
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 3000);
    REQUIRE(source.extents == 3000);
    REQUIRE(source.xExtents == 3000);
}

TEST_CASE("ten thousand lines share one budget of vertices", "[figure][source]")
{
    Plot held;
    const std::vector<double> values = walk(100000);
    held.addLine(values.data(), static_cast<long long>(values.size()), "walk");

    CountingSource one(held);
    Figure alone = figureOver(one, 1600.0, 500.0);
    const std::size_t full = pointsOf(alone.scene().lines.front());

    CountingSource many(held, 10000);
    Figure bundle = figureOver(many, 1600.0, 500.0);
    SceneRequest runsOnly;
    runsOnly.geometry.triangles = false;
    runsOnly.geometry.values = false;
    const Scene scene = bundle.scene(runsOnly);
    std::size_t total = 0;
    for (const DrawnLine& line : scene.lines) {
        total += pointsOf(line);
    }
    // Two stroke vertices a point: the whole frame within the budget, and
    // each line thinner than it is alone -- an envelope still, not a sample.
    REQUIRE(2 * total <= static_cast<std::size_t>(kMaxVertices) + 8 * scene.lines.size());
    REQUIRE(pointsOf(scene.lines.front()) < full);
    REQUIRE(pointsOf(scene.lines.front()) > static_cast<std::size_t>(maxColumnsFor(10000)));
}

TEST_CASE("a scene carries the forms of a line a host asks for and no others", "[figure]")
{
    Figure figure = figureOf({ramp(500, 0.0, 1.0), walk(20000)});
    SceneRequest strips;
    strips.geometry.runs = false;
    strips.geometry.triangles = false;
    strips.geometry.values = false;
    strips.geometry.strips = true;
    const Scene lean = figure.scene(strips);
    const Scene full = figure.scene();
    REQUIRE(lean.lines.size() == full.lines.size());
    for (std::size_t i = 0; i < lean.lines.size(); ++i) {
        REQUIRE(lean.lines[i].runs.empty());
        REQUIRE(lean.lines[i].triangles.empty());
        REQUIRE(lean.lines[i].values.empty());
        REQUIRE(lean.lines[i].strips.size() == full.lines[i].runs.size());
        std::size_t triangles = 0;
        for (std::size_t r = 0; r < lean.lines[i].strips.size(); ++r) {
            const std::size_t points = full.lines[i].runs[r].size();
            if (points > 1) {
                REQUIRE(lean.lines[i].strips[r].size() == 2 * points);
                triangles += 3 * (2 * points - 2);
            }
        }
        // The same triangles, a third of the points.
        REQUIRE(full.lines[i].triangles.size() == triangles);
    }
}

TEST_CASE("a picture is the pane laid out again, and asks the lines for nothing",
          "[figure][source]")
{
    Plot held;
    const std::vector<double> values = ramp(400, 10.0, 0.5);
    held.addLine(values.data(), static_cast<long long>(values.size()), "ramp");
    CountingSource source(held);
    Figure figure = figureOver(source);
    const Scene pane = figure.scene();
    const Point at = sampleAt(pane, 0, 150);
    figure.hover(at.x(), at.y());
    figure.press(pane.area.x + 10.0, pane.area.y + 10.0, Button::Right, {});
    figure.move(pane.area.x + 200.0, pane.area.y + 150.0, {});
    const Scene live = figure.scene();
    REQUIRE(live.band.has_value());

    SceneRequest request;
    request.picture = true;
    request.width = 1600.0;
    request.height = 1000.0;
    request.paper = true;
    request.transparent = true;
    const int news = source.news;
    const Scene picture = figure.scene(request);
    REQUIRE(source.news == news);
    REQUIRE(picture.width == 1600.0);
    REQUIRE(picture.height == 1000.0);
    REQUIRE(picture.area.width > 2.0 * pane.area.width - 200.0);
    REQUIRE_FALSE(picture.band.has_value());
    REQUIRE_FALSE(picture.reading.valid);
    REQUIRE(picture.ground.alpha == 0.0);
    REQUIRE(picture.chrome.ink == chromeFor(true, true).ink);
    REQUIRE(picture.x == live.x);

    // ...and the pane is the pane again afterwards, gestures and all.
    const Scene again = figure.scene();
    REQUIRE(again.area.x == live.area.x);
    REQUIRE(again.area.width == live.area.width);
    REQUIRE(again.band.has_value());
    REQUIRE(again.chrome.ink == live.chrome.ink);
    figure.release(pane.area.x + 200.0, pane.area.y + 150.0, Button::Right, {});

    // A crosshair named rather than pointed at lands where the picture drew
    // its sample, which is the same share of the pane the pane drew it at.
    figure.hover(at.x(), at.y());
    const Scene hovered = figure.scene();
    REQUIRE(hovered.reading.valid);
    request.reading = PinnedSample{hovered.reading.line, hovered.reading.x, hovered.reading.y};
    const Scene pinned = figure.scene(request);
    REQUIRE(pinned.reading.valid);
    REQUIRE(pinned.reading.x == hovered.reading.x);
    REQUIRE((pinned.reading.at.x() - pinned.area.x) / pinned.area.width ==
            Approx((hovered.reading.at.x() - hovered.area.x) / hovered.area.width));
    REQUIRE((pinned.reading.at.y() - pinned.area.y) / pinned.area.height ==
            Approx((hovered.reading.at.y() - hovered.area.y) / hovered.area.height));
}

TEST_CASE("the crosshair, the legend, the band and the message are marks a host only paints",
          "[figure]")
{
    const std::vector<double> values = ramp(300, 10.0, 0.5);
    Figure figure = figureOf({values});
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const FigureStyle style;
    const Chrome chrome = chromeFor(true, false);
    const Scene first = figure.scene();

    // The legend's veil, rounded and edged, exactly where legendRect says.
    bool veiled = false;
    for (const Mark& box : first.marks(Mark::Kind::Box)) {
        veiled = veiled || (box.from.x() == first.legendRect.x &&
                            box.from.y() == first.legendRect.y && box.radius == style.radius &&
                            box.fill == chrome.veil && box.stroke == chrome.legendEdge);
    }
    REQUIRE(veiled);

    // Pointing reads a sample: rules through it and a ring round it, clipped
    // to the pane, and the reading written in a box in the corner.
    const Point at = sampleAt(first, 0, 121);
    figure.hover(at.x(), at.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    REQUIRE(read.reading.xText == "121");
    REQUIRE(read.reading.yText == "70.5000");
    const auto rings = read.marks(Mark::Kind::Circle);
    REQUIRE(rings.size() == 1);
    REQUIRE(rings.front().clipped);
    REQUIRE(rings.front().layer == Mark::Layer::Overlay);
    REQUIRE(rings.front().stroke == chrome.cursorInk);
    // As wide as a marker and its ring, with the ring inside that width.
    REQUIRE(rings.front().radius + rings.front().width / 2.0 ==
            Approx((style.markerSize + style.accentWidth) / 2.0));
    bool written = false;
    for (const TextItem& text : read.texts()) {
        written = written || text.text == "x 121   y 70.5000";
    }
    REQUIRE(written);

    // ...unless the host writes it somewhere of its own.
    settings = figure.settings();
    settings.readout = false;
    figure.setSettings(settings);
    const Scene quiet = figure.scene();
    REQUIRE(quiet.reading.valid);
    REQUIRE(quiet.texts().size() == read.texts().size() - 1);

    // A band is a box edged in the accent, and the crosshair goes while it
    // is drawn -- and only then: a pan reads as it goes.
    figure.press(at.x(), at.y(), Button::Right, {});
    figure.move(at.x() + 100.0, at.y() + 60.0, {});
    const Scene banding = figure.scene();
    REQUIRE_FALSE(banding.reading.valid);
    bool band = false;
    for (const Mark& box : banding.marks(Mark::Kind::Box)) {
        band = band || (box.stroke == chrome.bandEdge && box.fill == chrome.bandFill &&
                        box.width == style.accentWidth &&
                        box.to.x() - box.from.x() == Approx(banding.band->width));
    }
    REQUIRE(band);
    figure.release(at.x() + 100.0, at.y() + 60.0, Button::Right, {});
    figure.press(at.x(), at.y(), Button::Left, {});
    figure.move(at.x() + 3.0, at.y(), {});
    REQUIRE(figure.scene().reading.valid);
    figure.release(at.x() + 3.0, at.y(), Button::Left, {});

    // A pane that cannot draw says why, broken into lines that fit it...
    std::vector<double> negative(100, -1.0);
    Figure empty = figureOf({negative}, 300.0, 400.0);
    FigureSettings logarithmic = empty.settings();
    logarithmic.yLog = true;
    empty.setSettings(logarithmic);
    const Scene said = empty.scene();
    REQUIRE_FALSE(said.message.empty());
    REQUIRE(said.messageTitle == "nothing on this scale");
    std::string joined;
    int lines = 0;
    for (const TextItem& text : said.texts()) {
        if (text.role != TextRole::AxisName) {
            continue;
        }
        joined += (joined.empty() ? "" : " ") + text.text;
        ++lines;
        REQUIRE(style.approximateMeasure().width(text.text, TextRole::AxisName) <= said.area.width);
    }
    REQUIRE(lines > 1);
    REQUIRE(joined == said.message);

    // ...unless the host says it its own way.
    logarithmic.paneMessage = false;
    empty.setSettings(logarithmic);
    const Scene unsaid = empty.scene();
    REQUIRE(unsaid.message == said.message);
    for (const TextItem& text : unsaid.texts()) {
        REQUIRE(text.role != TextRole::AxisName);
    }
}

namespace {

/// The band's numbers by key.
std::map<std::string, BandLabel> labelsOf(const Scene& scene)
{
    std::map<std::string, BandLabel> out;
    for (const BandLabel& label : scene.bandLabels) {
        out[label.key] = label;
    }
    return out;
}

bool clears(const PaneRect& p, const PaneRect& q, double gap)
{
    return p.x + p.width + gap <= q.x + 1e-9 || q.x + q.width + gap <= p.x + 1e-9 ||
           p.y + p.height + gap <= q.y + 1e-9 || q.y + q.height + gap <= p.y + 1e-9;
}

/// tst_views' verifyBandNumbersAreClear and verifyBandNumbersClearThePointer:
/// every number inside the pane, clear of the band and of every other number
/// -- and of the pointer at the end of the drag, when it is over the pane.
void requireClear(const Scene& scene, std::optional<Point> pointer, bool ofBand)
{
    const FigureStyle style;
    const PaneRect& a = scene.area;

    for (std::size_t i = 0; i < scene.bandLabels.size(); ++i) {
        const BandLabel& one = scene.bandLabels[i];
        INFO(one.key);
        REQUIRE(one.box.x >= a.x - 1e-9);
        REQUIRE(one.box.y >= a.y - 1e-9);
        REQUIRE(one.box.x + one.box.width <= a.x + a.width + 1e-9);
        REQUIRE(one.box.y + one.box.height <= a.y + a.height + 1e-9);
        if (ofBand || (one.key != "start" && one.key != "end")) {
            REQUIRE(clears(one.box, *scene.band, style.gapS));
        }
        if (pointer.has_value()) {
            const PaneRect cursor{pointer->x(), pointer->y(), style.pointerSize, style.pointerSize};
            REQUIRE(clears(one.box, cursor, style.gapS));
        }
        for (std::size_t j = i + 1; j < scene.bandLabels.size(); ++j) {
            INFO(scene.bandLabels[j].key);
            REQUIRE(clears(one.box, scene.bandLabels[j].box, style.gapS));
        }
    }
}

} // namespace

TEST_CASE("a band being drawn writes its corners and its lengths, clear of everything",
          "[figure][band]")
{
    Figure figure = figureOf({walk(100000)}, 900.0, 600.0);
    const PaneRect a = figure.scene().area;
    const Point from(std::round(a.x + a.width * 0.3), std::round(a.y + a.height * 0.3));
    const Point to(std::round(a.x + a.width * 0.7), std::round(a.y + a.height * 0.7));
    figure.press(from.x(), from.y(), Button::Right, {});
    figure.move(to.x(), to.y(), {});
    const Scene scene = figure.scene();
    const Camera& camera = figure.camera();
    // Written as the axes write their ticks, which is what the figure says
    // when it is asked how it writes a position.
    const auto xNumber = [&](double v) { return figure.xNumber(v); };
    const auto yNumber = [&](double v) { return figure.yNumber(v); };
    REQUIRE(figure.xNumber(1234.5) == axisLabel(1234.5, scene.x.low, scene.x.high, false));
    const auto labels = labelsOf(scene);
    REQUIRE(labels.size() == 4);
    // Both corners, as the axes read them, through the mapping the zoom
    // resolves the band with.
    REQUIRE(labels.at("start").text == xNumber(camera.dataXAt(from.x(), from.y())) + ", " +
                                           yNumber(camera.dataYAt(from.y(), from.x())));
    REQUIRE(labels.at("end").text == xNumber(camera.dataXAt(to.x(), to.y())) + ", " +
                                         yNumber(camera.dataYAt(to.y(), to.x())));
    // Each delta is shown once: the first side that fits (above for width,
    // left for height). Two labels for the same span would read as one shown twice.
    REQUIRE(labels.count("widthBelow") == 0);
    REQUIRE(labels.count("heightRight") == 0);
    REQUIRE(labels.at("widthAbove").text ==
            "\xE2\x88\x86" + xNumber(std::abs(camera.dataXAt(to.x(), to.y()) -
                                              camera.dataXAt(from.x(), from.y()))));
    REQUIRE(labels.at("heightLeft").turn == -90.0);
    REQUIRE(labels.at("widthAbove").turn == 0.0);
    REQUIRE(labels.at("heightLeft").box.height > labels.at("heightLeft").box.width);
    requireClear(scene, to, true);

    // The band goes with the button, and its numbers with it.
    figure.release(to.x(), to.y(), Button::Right, {});
    REQUIRE(figure.scene().bandLabels.empty());

    // A band too narrow for its width does not get one, and still has its
    // height on the first fitting side.
    figure.resetView();
    const double middle = std::round(a.x + a.width * 0.5);
    figure.press(middle, std::round(a.y + a.height * 0.2), Button::Right, {});
    figure.move(middle + 4.0, std::round(a.y + a.height * 0.8), {});
    const auto narrow = labelsOf(figure.scene());
    REQUIRE(narrow.count("start") == 1);
    REQUIRE(narrow.count("end") == 1);
    REQUIRE(narrow.count("widthAbove") == 0);
    REQUIRE(narrow.count("widthBelow") == 0);
    REQUIRE(narrow.count("heightLeft") + narrow.count("heightRight") == 1);
    requireClear(figure.scene(), Point(middle + 4.0, std::round(a.y + a.height * 0.8)), true);
    figure.release(middle + 4.0, std::round(a.y + a.height * 0.8), Button::Right, {});

    // ...and a drag off the pane reads the edge it stopped at, its numbers
    // inside the pane and off the band.
    figure.resetView();
    const Scene whole = figure.scene();
    const double offY = std::round(a.y + a.height * 0.9);
    figure.press(std::round(a.x + a.width * 0.4), std::round(a.y + a.height * 0.4), Button::Right,
                 {});
    figure.move(0.0, offY, {});
    const Scene off = figure.scene();
    REQUIRE(labelsOf(off).at("end").text ==
            axisLabel(whole.x.low, whole.x.low, whole.x.high, false) + ", " +
                axisLabel(figure.camera().dataYAt(offY, 0.0), whole.y.low, whole.y.high, false));
    // A drag off the pane leaves the corner nowhere clear of the pointer,
    // which is past the edge: tst_views holds this one to the rest alone.
    requireClear(off, std::nullopt, true);
    figure.release(0.0, offY, Button::Right, {});

    // A host that does not want them gets the band alone.
    FigureSettings settings = figure.settings();
    settings.bandReadout = false;
    figure.setSettings(settings);
    figure.press(from.x(), from.y(), Button::Right, {});
    figure.move(to.x(), to.y(), {});
    const Scene bare = figure.scene();
    REQUIRE(bare.band.has_value());
    REQUIRE(bare.bandLabels.empty());
}

TEST_CASE("a band of one axis writes that axis alone at its corners", "[figure][band]")
{
    Figure figure = figureOf({walk(50000), ramp(50000, 3.0, 0.5)});
    FigureSettings settings = figure.settings();
    settings.zoomModifiers = ZoomModifiers::Keycaps;
    figure.setSettings(settings);
    Modifiers shift;
    shift.shift = true;
    Modifiers control;
    control.control = true;
    const auto drawn = [&](const Modifiers& keys) {
        const PaneRect a = figure.scene().area;
        const Point from(std::round(a.x + a.width * 0.3), std::round(a.y + a.height * 0.3));
        const Point to(std::round(a.x + a.width * 0.7), std::round(a.y + a.height * 0.7));
        figure.press(from.x(), from.y(), Button::Right, keys);
        figure.move(to.x(), to.y(), keys);
        const Scene scene = figure.scene();
        const Camera& camera = figure.camera();
        auto labels = labelsOf(scene);
        // What each corner would say of either axis.
        const auto x = [&](const Point& p) { return figure.xNumber(camera.dataXAt(p.x(), p.y())); };
        const auto y = [&](const Point& p) { return figure.yNumber(camera.dataYAt(p.y(), p.x())); };
        const std::vector<std::string> says{x(from), x(to), y(from), y(to)};
        // Put away unzoomed.
        figure.move(from.x(), from.y(), keys);
        figure.release(from.x(), from.y(), Button::Right, keys);
        figure.resetView();
        return std::pair(labels, says);
    };
    for (const bool flipped : {false, true}) {
        settings.flipped = flipped;
        figure.setSettings(settings);
        const auto [ofX, inX] = drawn(control);
        CHECK(ofX.at("start").text == inX[0]);
        CHECK(ofX.at("end").text == inX[1]);
        const auto [ofY, inY] = drawn(shift);
        CHECK(ofY.at("start").text == inY[2]);
        CHECK(ofY.at("end").text == inY[3]);
        // One length each, of the axis it is of.
        CHECK(ofX.size() == 3);
        CHECK(ofY.size() == 3);
        const auto [both, of] = drawn({});
        CHECK(both.at("start").text == of[0] + ", " + of[2]);
        CHECK(both.at("end").text == of[1] + ", " + of[3]);
    }
    // With an axis for each line a height has no number that is all of
    // theirs, and a time is still one.
    settings.flipped = false;
    figure.setSettings(settings);
    for (int line = 0; line < 2; ++line) {
        LineSettings own = figure.lineSettings(line);
        own.ownAxis = true;
        figure.setLineSettings(line, own);
    }
    const auto [ofX, inX] = drawn(control);
    CHECK(ofX.at("start").text == inX[0]);
    CHECK(drawn(shift).first.empty());
}

TEST_CASE("the legend on the plot names twelve lines and counts the rest", "[figure]")
{
    std::vector<std::vector<double>> many;
    for (int i = 0; i < 15; ++i) {
        many.push_back(ramp(200, static_cast<double>(i), 1.0));
    }
    Figure figure = figureOf(many);
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.legend.size() == 12);
    bool counted = false;
    for (const TextItem& text : scene.texts()) {
        counted = counted || (text.text == "+3 more" && text.role == TextRole::Note);
    }
    REQUIRE(counted);
    // No wider than half the pane, with a long name cut in the middle.
    Figure named = figureOf({ramp(10, 0.0, 1.0)}, 400.0, 300.0);
    named.plot().setName(0, "/a/very/long/path/to/a/dataset/that/goes/on/and/on[0, :]");
    named.setSettings(settings);
    const Scene cut = named.scene();
    REQUIRE(cut.legendRect.width <= cut.area.width * 0.5 + 1e-9);
    bool middle = false;
    for (const TextItem& text : cut.texts()) {
        if (text.role == TextRole::Legend) {
            middle = text.text.rfind("/a/", 0) == 0 &&
                     text.text.find("\xE2\x80\xA6") != std::string::npos && text.text.size() > 4 &&
                     text.text.substr(text.text.size() - 2) == ":]";
        }
    }
    REQUIRE(middle);
}

TEST_CASE("a host may keep a line from being moved on its own", "[figure]")
{
    Figure figure = figureOf({ramp(300, 0.0, 1.0), ramp(300, 100.0, -1.0)});
    FigureSettings settings = figure.settings();
    settings.lineGestures = false;
    figure.setSettings(settings);
    const Scene before = figure.scene();
    const Point at = sampleAt(before, 0, 150);
    figure.press(at.x(), at.y(), Button::Left, Modifiers{false, false, true});
    figure.move(at.x(), at.y() + 40.0, {});
    figure.release(at.x(), at.y() + 40.0, Button::Left, {});
    REQUIRE(figure.lineSettings(0).shift == 0.0);
    figure.wheel(at.x(), at.y(), 240.0, Modifiers{false, true, true});
    REQUIRE(figure.lineSettings(0).scale == 1.0);
}

TEST_CASE("a band begins where the platform says a drag does", "[figure][band]")
{
    const std::vector<double> values = ramp(300, 10.0, 0.5);
    Figure figure = figureOf({values});
    const Scene first = figure.scene();
    const Point at = sampleAt(first, 0, 150);
    figure.hover(at.x(), at.y());
    figure.press(at.x(), at.y(), Button::Right, {});
    // Inside the drag distance a right press is not a band yet: nothing is
    // drawn for it, and the crosshair goes on reading.
    figure.move(at.x() + 6.0, at.y() + 6.0, {});
    const Scene pressed = figure.scene();
    REQUIRE_FALSE(pressed.band.has_value());
    REQUIRE(pressed.reading.valid);
    figure.move(at.x() + 40.0, at.y() + 3.0, {});
    const Scene banding = figure.scene();
    REQUIRE(banding.band.has_value());
    REQUIRE_FALSE(banding.reading.valid);
    // ...and it stays one if the pointer comes back.
    figure.move(at.x() + 2.0, at.y() + 2.0, {});
    REQUIRE(figure.scene().band.has_value());
    figure.release(at.x() + 2.0, at.y() + 2.0, Button::Right, {});
    REQUIRE_FALSE(figure.scene().band.has_value());
}

TEST_CASE("the scene says what each axis was numbered and ruled at, as well as where",
          "[figure][axes]")
{
    // Six decades, 10^(i/8 - 3), with a zero and a negative the scale has no
    // place for: the viewer's /series/decades.
    std::vector<double> decades(49);
    for (std::size_t i = 0; i < decades.size(); ++i) {
        decades[i] = std::pow(10.0, static_cast<double>(i) / 8.0 - 3.0);
    }
    decades[10] = 0.0;
    decades[20] = -std::pow(10.0, -0.5);
    Figure figure = figureOf({decades});
    FigureSettings settings = figure.settings();
    settings.yLog = true;
    settings.grid = GridMode::Dense;
    settings.minorNumbers = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();

    // The numbers as the axis wrote them, at the values it wrote them at.
    const SceneAxis& y = scene.yAxis;
    REQUIRE(y.line == -1);
    REQUIRE(y.logarithmic);
    REQUIRE(y.window.low == scene.y.low);
    REQUIRE(y.window.high == scene.y.high);
    REQUIRE(y.ticks.logarithmic);
    REQUIRE(y.ticks.values.size() == 7);
    REQUIRE(y.ticks.texts.front().text == "10\xE2\x81\xBB\xC2\xB3");
    // ...and each is the text painted beside the pane, at the place its value
    // falls, to the pixel the frame rounds it to.
    std::vector<TextItem> left;
    for (const TextItem& text : scene.texts()) {
        if (text.role == TextRole::Tick && text.across == TextItem::Align::End) {
            left.push_back(text);
        }
    }
    REQUIRE(left.size() == y.ticks.values.size());
    for (std::size_t i = 0; i < left.size(); ++i) {
        REQUIRE(left[i].text == y.ticks.texts[i].text);
        const double f = fractionOn(y.ticks.values[i], y.window.low, y.window.high, true, y.base);
        REQUIRE(std::abs(left[i].at.y() - (scene.area.y + (1.0 - f) * scene.area.height)) <= 0.5);
    }

    // The rules: every one in the pane is a hairline under the lines, and the
    // majors are where the numbers are.
    std::size_t inside = 0;
    for (const SceneAxis* axis : {&scene.xAxis, &scene.yAxis}) {
        for (const Rule& rule : axis->grid) {
            inside += rule.at >= 0.0 && rule.at <= 1.0 ? 1 : 0;
        }
    }
    std::size_t ruled = 0;
    for (const Mark& mark : scene.under) {
        ruled += mark.layer == Mark::Layer::Grid ? 1 : 0;
    }
    REQUIRE(ruled == inside);
    std::size_t majors = 0;
    for (const Rule& rule : y.grid) {
        majors += rule.major ? 1 : 0;
    }
    REQUIRE(majors == y.ticks.values.size());

    // The digits between them sit on minor rules, and are the ones painted.
    REQUIRE_FALSE(y.minor.empty());
    std::size_t digits = 0;
    for (const TextItem& text : scene.texts()) {
        digits += text.role == TextRole::TickMinor && text.text.size() == 1 ? 1 : 0;
    }
    REQUIRE(digits == y.minor.size() + scene.xAxis.minor.size());
    for (const MinorNumber& digit : y.minor) {
        bool onMinor = false;
        for (const Rule& rule : y.grid) {
            onMinor = onMinor || (!rule.major && std::abs(rule.at - digit.at) < 1e-9);
        }
        REQUIRE(onMinor);
    }
    REQUIRE(scene.sideAxes.empty());

    // A line on an axis of its own has its axis listed, with its numbers in
    // its own units; with every line on one, the common y rules nothing.
    Figure two = figureOf({ramp(100, 0.0, 1.0), ramp(100, 1e6, 1e3)});
    LineSettings own;
    own.ownAxis = true;
    two.setLineSettings(1, own);
    const Scene apart = two.scene();
    REQUIRE(apart.sideAxes.size() == 1);
    const SceneAxis& side = apart.sideAxes.front();
    REQUIRE(side.line == 1);
    REQUIRE(side.window.low > 1e5);
    REQUIRE_FALSE(side.ticks.values.empty());
    // ...in its line's colour, in a column left of the pane.
    REQUIRE(side.colour == drawnOf(apart, 1).colour);
    REQUIRE(side.box.width > 0.0);
    REQUIRE(side.box.x + side.box.width <= apart.area.x);
    REQUIRE(side.box.height == apart.area.height);
    REQUIRE_FALSE(apart.yAxis.grid.empty());
    two.setLineSettings(0, own);
    const Scene none = two.scene();
    REQUIRE(none.sideAxes.size() == 2);
    REQUIRE(none.yAxis.grid.empty());
}

TEST_CASE("a line on paper is drawn solid, however many there are and whichever is highlighted",
          "[figure][picture]")
{
    // On screen a bundle separates by piling up, and a highlight dims the
    // rest; on a page a line drawn at part strength is a line somebody will
    // complain about. The viewer's picture drew every line solid on paper,
    // and this is that rule asked of a figure set for paper and of a picture.
    Figure figure = figureOf({ramp(50, 0.0, 1.0), ramp(50, 5.0, 1.0), ramp(50, 10.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.bundle = true;
    settings.highlighted = 1;
    figure.setSettings(settings);
    const Scene screen = figure.scene();
    REQUIRE(drawnOf(screen, 0).colour.alpha < 1.0);
    REQUIRE(drawnOf(screen, 1).colour.alpha == 1.0);

    SceneRequest request;
    request.picture = true;
    request.width = 400.0;
    request.height = 300.0;
    request.paper = true;
    const Scene page = figure.scene(request);
    for (int line = 0; line < 3; ++line) {
        REQUIRE(drawnOf(page, line).colour.alpha == 1.0);
    }
    // ...and the pane on screen is left as it was.
    REQUIRE(drawnOf(figure.scene(), 0).colour.alpha == drawnOf(screen, 0).colour.alpha);
}

// --- bars ---------------------------------------------------------------------------------

namespace {

/// A sawtooth with a period of `period` elements. Its stroke out of every period
/// is a jump of the whole height, so a column that folded its elements alone
/// would not touch the column after it wherever a period ends on an edge.
std::vector<double> sawtooth(std::size_t count, std::size_t period)
{
    std::vector<double> values(count);
    for (std::size_t i = 0; i < count; ++i) {
        values[i] = static_cast<double>(i % period) / static_cast<double>(period);
    }
    return values;
}

/// A figure of one line, zoomed to a window that is not a power of two samples
/// a pixel, with bars on and the first scene taken.
struct Barred
{
    Figure figure;
    int line = 0;

    explicit Barred(const std::vector<double>& values, double ratio = 1.0)
    {
        figure.setSize(800.0, 400.0, ratio);
        line = figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
        FigureSettings settings = figure.settings();
        settings.drawing = LineDrawing::Bars;
        figure.setSettings(settings);
        (void)figure.scene();
    }

    [[nodiscard]] std::vector<Point> bars()
    {
        Scene scene = figure.scene();
        REQUIRE(scene.lines.size() == 1);
        return scene.lines[0].bars;
    }
};

} // namespace

TEST_CASE("bars are off until they are asked for", "[bars]")
{
    const std::vector<double> values = walk(100000);
    Figure figure;
    figure.setSize(800.0, 400.0);
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    const Scene scene = figure.scene();
    REQUIRE(scene.lines[0].bars.empty());
    REQUIRE(scene.lines[0].barValues.empty());
    REQUIRE_FALSE(scene.lines[0].runs.empty());
    REQUIRE(figure.plot().columnsFolded() == 0);
}

TEST_CASE("a dense line is one bar a device column and no stroke", "[bars]")
{
    const std::vector<double> values = walk(200000);
    Barred barred(values);
    const Scene scene = barred.figure.scene();
    const DrawnLine& line = scene.lines[0];
    REQUIRE(line.runs.empty());
    REQUIRE(line.values.empty());
    REQUIRE(line.triangles.empty());
    REQUIRE(line.strips.empty());
    REQUIRE(line.bars.size() == line.barValues.size());

    const auto columns = static_cast<std::size_t>(std::ceil(scene.area.width));
    REQUIRE(line.bars.size() == 2 * columns);
    for (std::size_t c = 0; c < columns; ++c) {
        const Point& topLeft = line.bars[2 * c];
        const Point& bottomRight = line.bars[2 * c + 1];
        // On whole pixels across, one wide and against the next, so nothing is
        // blended twice and nothing is left between them.
        REQUIRE(topLeft.x() == scene.area.x + static_cast<double>(c));
        REQUIRE(bottomRight.x() == topLeft.x() + 1.0);
        REQUIRE(bottomRight.y() > topLeft.y());
    }
}

TEST_CASE("a column's bar is its elements and the stroke out of it", "[bars]")
{
    // Samples a column that is no power of two, over a line whose every period
    // has a jump in it, so a run cut from the wrong place shows.
    const std::vector<double> values = sawtooth(100000, 37);
    Plot plot;
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    const std::optional<ColumnGrid> grid = columnGridFor(1000.0, 8123.0, false, 10.0, 613.0);
    REQUIRE(grid.has_value());
    const DrawnColumns drawn = plot.drawColumns(line, *grid);
    REQUIRE(drawn.count == 613);
    for (int c = 0; c < drawn.count; ++c) {
        const auto first = static_cast<std::size_t>(std::ceil(grid->edge(grid->first + c)));
        const auto last = static_cast<std::size_t>(std::ceil(grid->edge(grid->first + c + 1)));
        REQUIRE(last > first);
        const auto begin = values.begin() + static_cast<std::ptrdiff_t>(first);
        const auto end = values.begin() + static_cast<std::ptrdiff_t>(last) + 1; // the seam
        REQUIRE(drawn.lows[c] == *std::min_element(begin, end));
        REQUIRE(drawn.highs[c] == *std::max_element(begin, end));
    }
}

TEST_CASE("two neighbouring bars always touch", "[bars]")
{
    // A square wave whose every jump is exactly on a column's edge, so a jump
    // lies in no column's own elements and only the stroke out of a column
    // reaches across it. Most data leaves that to chance: a line that fills its
    // columns anyway touches with or without the rule.
    const std::optional<ColumnGrid> grid = columnGridFor(0.0, 100000.0, false, 10.0, 700.0);
    REQUIRE(grid.has_value());
    std::vector<double> values(100000);
    std::vector<std::size_t> edges;
    for (long long k = grid->first; k <= grid->first + grid->count; ++k) {
        edges.push_back(static_cast<std::size_t>(std::ceil(grid->edge(k))));
    }
    for (std::size_t c = 0; c + 1 < edges.size(); ++c) {
        for (std::size_t i = edges[c]; i < std::min(edges[c + 1], values.size()); ++i) {
            values[i] = c % 2 == 0 ? 0.0 : 1.0;
        }
    }

    Plot plot;
    const int line = plot.addLine(values.data(), static_cast<long long>(values.size()));
    const DrawnColumns drawn = plot.drawColumns(line, *grid);
    REQUIRE(drawn.count == 700);

    int apartByElements = 0;
    for (int c = 0; c + 1 < drawn.count; ++c) {
        REQUIRE(drawn.lows[c] <= drawn.highs[c + 1]);
        REQUIRE(drawn.lows[c + 1] <= drawn.highs[c]);
        // Folded out of its elements alone, every column is flat, at one level
        // or the other, and no column touches the next.
        const auto first = static_cast<std::ptrdiff_t>(edges[static_cast<std::size_t>(c)]);
        const auto last = static_cast<std::ptrdiff_t>(edges[static_cast<std::size_t>(c) + 1]);
        REQUIRE(*std::min_element(values.begin() + first, values.begin() + last) ==
                *std::max_element(values.begin() + first, values.begin() + last));
        if (values[static_cast<std::size_t>(first)] != values[static_cast<std::size_t>(last)]) {
            ++apartByElements;
        }
    }
    REQUIRE(apartByElements == 699);
}

TEST_CASE("a spike one sample wide is the top of its column's bar", "[bars]")
{
    std::vector<double> values(300000, 0.0);
    values[123456] = 100.0;
    values[123457] = 0.0;
    Barred barred(values);
    const Scene scene = barred.figure.scene();
    double highest = std::numeric_limits<double>::infinity();
    for (std::size_t c = 0; c < scene.lines[0].bars.size(); c += 2) {
        highest = std::min(highest, scene.lines[0].bars[c].y());
    }
    REQUIRE(highest < scene.area.y + scene.area.height / 2.0);
}

TEST_CASE("a pan folds only what it uncovers, and moves the rest rigidly", "[bars]")
{
    const std::vector<double> values = walk(400000);
    Barred barred(values);
    Figure& figure = barred.figure;
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();

    figure.setViewRange(100000.0, 200000.0, y0, y1);
    const std::vector<Point> before = barred.bars();
    const auto columns = before.size() / 2;
    const double width = figure.camera().viewMaxX() - figure.camera().viewMinX();
    const double pixel = width / static_cast<double>(columns);

    const long long folded = figure.plot().columnsFolded();
    for (const int by : {1, 2, 5}) {
        const double at = 100000.0 + by * pixel;
        figure.setViewRange(at, at + width, y0, y1);
        const std::vector<Point> after = barred.bars();
        REQUIRE(after.size() == before.size());
        const auto along = 2 * static_cast<std::size_t>(by);
        for (std::size_t c = 0; c + along < before.size(); ++c) {
            REQUIRE(after[c].y() == before[c + along].y());
        }
        figure.setViewRange(100000.0, 100000.0 + width, y0, y1);
        (void)barred.bars();
    }
    // Over and back, each by that many columns, and nothing else.
    REQUIRE(figure.plot().columnsFolded() - folded == 2 * (1 + 2 + 5));
}

TEST_CASE("a bar moves a whole device pixel or not at all", "[bars]")
{
    const std::vector<double> values = walk(400000);
    Barred barred(values);
    Figure& figure = barred.figure;
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();
    figure.setViewRange(100000.0, 200000.0, y0, y1);
    const std::vector<Point> before = barred.bars();
    const double width = figure.camera().viewMaxX() - figure.camera().viewMinX();
    const double pixel = width / static_cast<double>(before.size() / 2);
    const std::optional<ColumnGrid> grid = columnGridFor(100000.0, 100000.0 + width, false, 10.0,
                                                         static_cast<double>(before.size() / 2));
    REQUIRE(grid.has_value());
    // Far enough from a column's edge that a tenth of a pixel cannot cross it.
    const double onGrid = static_cast<double>(grid->first) * grid->perColumn;
    figure.setViewRange(onGrid, onGrid + width, y0, y1);
    const std::vector<Point> placed = barred.bars();
    const long long folded = figure.plot().columnsFolded();
    figure.setViewRange(onGrid + 0.1 * pixel, onGrid + 0.1 * pixel + width, y0, y1);
    const std::vector<Point> nudged = barred.bars();
    REQUIRE(figure.plot().columnsFolded() == folded);
    REQUIRE(nudged.size() == placed.size());
    for (std::size_t c = 0; c < placed.size(); ++c) {
        REQUIRE(nudged[c].x() == placed[c].x());
        REQUIRE(nudged[c].y() == placed[c].y());
    }
}

TEST_CASE("a y zoom folds nothing", "[bars]")
{
    const std::vector<double> values = walk(400000);
    Barred barred(values);
    Figure& figure = barred.figure;
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();
    const double x0 = figure.camera().viewMinX();
    const double x1 = figure.camera().viewMaxX();
    const std::vector<Point> whole = barred.bars();
    const long long folded = figure.plot().columnsFolded();
    figure.setViewRange(x0, x1, y0, y0 + (y1 - y0) * 0.9);
    const std::vector<Point> closer = barred.bars();
    REQUIRE(figure.plot().columnsFolded() == folded);
    REQUIRE(closer != whole);
}

TEST_CASE("a window of more columns than samples bars the occupied columns", "[bars]")
{
    const std::vector<double> values = walk(100000);
    Barred barred(values);
    Figure& figure = barred.figure;
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();

    figure.setViewRange(1000.0, 1100.0, y0, y1);
    Scene scene = figure.scene();
    REQUIRE_FALSE(scene.lines[0].bars.empty());
    REQUIRE(scene.lines[0].runs.empty());
    REQUIRE(scene.lines[0].bars.size() <
            2 * static_cast<std::size_t>(std::ceil(scene.area.width)));

    // ...and every column is a bar again the moment every column holds an
    // element, with no frame in between that draws from what was kept for the
    // other window.
    figure.setViewRange(1000.0, 5000.0, y0, y1);
    scene = figure.scene();
    REQUIRE_FALSE(scene.lines[0].bars.empty());
    REQUIRE(scene.lines[0].runs.empty());
}

TEST_CASE("a window finer than a line is held at is stroked", "[bars]")
{
    const std::vector<double> values = walk(1 << 20);
    Figure figure;
    figure.setSize(800.0, 400.0);
    figure.plot().setBudgetBytes(1 << 20);
    const int line = figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    const long long base = figure.plot().baseBucket(line);
    REQUIRE(base > 1);
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    figure.setSettings(settings);
    (void)figure.scene();
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();

    // A bar cannot be cut finer than a bucket, and its neighbours would all
    // come out as the same one.
    figure.setViewRange(5000.0, 5000.0 + static_cast<double>(base) * 100.0, y0, y1);
    REQUIRE(figure.scene().lines[0].bars.empty());
    figure.setViewRange(0.0, static_cast<double>(1 << 20), y0, y1);
    REQUIRE_FALSE(figure.scene().lines[0].bars.empty());
}

TEST_CASE("a time base decides what a column holds", "[bars]")
{
    const std::size_t count = 100000;
    const std::vector<double> values = walk(static_cast<long long>(count));
    std::vector<double> time(count);
    for (std::size_t i = 0; i < count; ++i) {
        time[i] = 1000.0 + static_cast<double>(i) * 0.25;
    }
    Barred barred(values);
    Figure& figure = barred.figure;
    const auto timed = [&](const std::vector<double>& t) {
        figure.plot().setTime(t.data(), static_cast<long long>(t.size()));
        figure.resetView();
        return figure.scene();
    };

    SECTION("one that runs one way is folded like an index")
    {
        const Scene scene = timed(time);
        REQUIRE_FALSE(scene.lines[0].bars.empty());
        REQUIRE(scene.lines[0].runs.empty());
    }
    SECTION("one that runs backwards is folded too, a column a run of elements")
    {
        const std::vector<Point> forward = timed(time).lines[0].bars;
        std::vector<double> reversed(time.rbegin(), time.rend());
        std::vector<double> mirrored(values.rbegin(), values.rend());
        Figure other;
        other.setSize(800.0, 400.0);
        (void)other.plot().addLine(mirrored.data(), static_cast<long long>(mirrored.size()));
        other.plot().setTime(reversed.data(), static_cast<long long>(reversed.size()));
        FigureSettings settings = other.settings();
        settings.drawing = LineDrawing::Bars;
        other.setSettings(settings);
        const Scene scene = other.scene();
        REQUIRE(scene.lines[0].bars.size() == forward.size());
    }
    SECTION("one that doubles back is stroked")
    {
        std::vector<double> back = time;
        std::swap(back[500], back[50000]);
        const Scene scene = timed(back);
        REQUIRE(scene.lines[0].bars.empty());
        REQUIRE_FALSE(scene.lines[0].runs.empty());
    }
    SECTION("a pause longer than a column stays empty, and the occupied columns stay bars")
    {
        std::vector<double> paused = time;
        for (std::size_t i = count / 2; i < count; ++i) {
            paused[i] += 5000.0;
        }
        const Scene scene = timed(paused);
        const std::vector<Point>& bars = scene.lines[0].bars;
        REQUIRE_FALSE(bars.empty());
        REQUIRE(scene.lines[0].runs.empty());
        const double pauseFrom = paused[count / 2 - 1];
        const double pauseTo = paused[count / 2];
        const double x0 = figure.camera().viewMinX();
        const double x1 = figure.camera().viewMaxX();
        const double from =
            scene.area.x + (pauseFrom - x0) / (x1 - x0) * scene.area.width + 2.0;
        const double to = scene.area.x + (pauseTo - x0) / (x1 - x0) * scene.area.width - 2.0;
        REQUIRE(to > from);
        for (std::size_t c = 0; c < bars.size(); c += 2) {
            REQUIRE_FALSE((bars[c].x() >= from && bars[c].x() < to));
        }
    }
}

TEST_CASE("a column with nothing finite in it is a gap between two bars", "[bars]")
{
    std::vector<double> values = walk(200000);
    for (std::size_t i = 80000; i < 90000; ++i) {
        values[i] = std::numeric_limits<double>::quiet_NaN();
    }
    Barred barred(values);
    const Scene scene = barred.figure.scene();
    const std::vector<Point>& bars = scene.lines[0].bars;
    REQUIRE(scene.lines[0].runs.empty());
    const auto columns = static_cast<std::size_t>(std::ceil(scene.area.width));
    REQUIRE(bars.size() < 2 * columns);

    // The gap is where the elements say it is, near enough for a pixel either
    // side of it to be the seam's business.
    const double perPixel = 200000.0 / scene.area.width;
    const double from = scene.area.x + 80000.0 / perPixel + 2.0;
    const double to = scene.area.x + 90000.0 / perPixel - 2.0;
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        REQUIRE_FALSE((bars[c].x() >= from && bars[c].x() < to));
    }
}

TEST_CASE("flipped, a bar lies across the pane, from where the line's values put it", "[bars]")
{
    const std::vector<double> values = walk(400000);
    Barred barred(values);
    FigureSettings settings = barred.figure.settings();
    settings.flipped = true;
    barred.figure.setSettings(settings);
    const Scene scene = barred.figure.scene();
    const std::vector<Point>& bars = scene.lines[0].bars;
    REQUIRE(bars.size() == 2 * static_cast<std::size_t>(std::ceil(scene.area.height)));
    const double bottom = scene.area.y + scene.area.height;
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        // A column along the height now, the first of them at the bottom, and
        // the corners still top left and then bottom right.
        REQUIRE(bars[c + 1].x() > bars[c].x());
        REQUIRE(bars[c + 1].y() == bottom - static_cast<double>(c / 2));
        REQUIRE(bars[c].y() == bars[c + 1].y() - 1.0);
    }
}

TEST_CASE("on a display of two, a stroke is two device columns and a bar is one", "[bars]")
{
    // One step up in the middle of the pane, with flat stretches either side:
    // the bars at the step are the only ones with any height to them.
    std::vector<double> values(400000, 0.0);
    for (std::size_t i = 200000; i < values.size(); ++i) {
        values[i] = 1.0;
    }
    Barred barred(values, 2.0);
    const Scene scene = barred.figure.scene();
    const std::vector<Point>& bars = scene.lines[0].bars;
    const auto columns = static_cast<std::size_t>(std::ceil(scene.area.width * 2.0));
    REQUIRE(bars.size() == 2 * columns);
    REQUIRE(bars[1].x() - bars[0].x() == 0.5);

    int tall = 0;
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        const double height = bars[c + 1].y() - bars[c].y();
        if (height > 50.0) {
            ++tall;
        }
        else {
            // A flat stretch as thick as the stroke, in logical pixels.
            REQUIRE(height == Approx(1.0));
        }
    }
    // Two device columns tall at the step: as wide as the flat stretches are
    // thick, so a steep part of a line is not thinner than a level one.
    REQUIRE(tall == 2);
}

TEST_CASE("a stroke of one and a half stays one column of bars", "[bars]")
{
    // The viewer draws at 1.5. Rounding that up to two columns made every
    // folded peak a bar twice as wide, which looked like pixel bars simply
    // drawn thicker.
    std::vector<double> values(400000, 0.0);
    for (std::size_t i = 200000; i < values.size(); ++i) {
        values[i] = 1.0;
    }
    Barred barred(values);
    LineSettings own;
    own.width = 1.5;
    barred.figure.setLineSettings(barred.line, own);
    const Scene scene = barred.figure.scene();
    const std::vector<Point>& bars = scene.lines[0].bars;
    int tall = 0;
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        const double height = bars[c + 1].y() - bars[c].y();
        if (height > 50.0) {
            ++tall;
        }
        else {
            REQUIRE(height == Approx(1.5));
        }
    }
    REQUIRE(tall == 1);
}

TEST_CASE("past a line's share of the vertices a line is stroked", "[bars]")
{
    const std::vector<double> values = walk(4000);
    Figure figure;
    figure.setSize(800.0, 400.0);
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    figure.setSettings(settings);
    // A share of about five hundred columns, on a pane of over seven hundred.
    for (int i = 0; i < 1000; ++i) {
        (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    }
    const Scene many = figure.scene();
    REQUIRE(many.lines[0].bars.empty());
    REQUIRE_FALSE(many.lines[0].runs.empty());
    while (figure.plot().lineCount() > 64) {
        figure.plot().removeLine(figure.plot().lineCount() - 1);
    }
    REQUIRE_FALSE(figure.scene().lines[0].bars.empty());
}

TEST_CASE("a host that does not paint bars is handed the stroke", "[bars]")
{
    const std::vector<double> values = walk(200000);
    Barred barred(values);
    SceneRequest request;
    request.geometry.bars = false;
    const Scene scene = barred.figure.scene(request);
    REQUIRE(scene.lines[0].bars.empty());
    REQUIRE_FALSE(scene.lines[0].runs.empty());
    REQUIRE_FALSE(scene.lines[0].triangles.empty());
}

TEST_CASE("a source that does not fold columns is stroked", "[bars]")
{
    class Silent : public LineSource
    {
    public:
        explicit Silent(const std::vector<double>& values)
        {
            line_ = plot_.addLine(values.data(), static_cast<long long>(values.size()));
        }
        int lineCount() const override { return 1; }
        std::string name(int) const override { return "silent"; }
        long long length(int) const override { return plot_.length(line_); }
        bool ready(int) const override { return true; }
        LineExtent extent(int) const override { return plot_.extent(line_); }
        Span xExtent(int) const override { return plot_.xExtent(line_); }
        double xPositiveMinimum(int) const override { return plot_.xPositiveMinimum(line_); }
        void setPaneColumns(int columns) override { plot_.setPaneColumns(columns); }
        void setView(double low, double high, bool log) override { plot_.setView(low, high, log); }
        PlotLine drawLine(int) const override { return plot_.drawLine(line_); }
        PlotAxis drawAxis(int) const override { return plot_.drawAxis(line_); }

    private:
        Plot plot_;
        int line_ = 0;
    };

    const std::vector<double> values = walk(200000);
    Silent source(values);
    Figure figure;
    figure.setSize(800.0, 400.0);
    figure.setSource(&source);
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines[0].bars.empty());
    REQUIRE_FALSE(scene.lines[0].runs.empty());
}

TEST_CASE("a bar's values are its corners in the data's own units", "[bars]")
{
    const std::vector<double> values = sawtooth(200000, 40000);
    Barred barred(values);
    const Scene scene = barred.figure.scene();
    const DrawnLine& line = scene.lines[0];
    REQUIRE(line.barValues.size() == line.bars.size());
    const double span = scene.y.high - scene.y.low;
    for (std::size_t c = 0; c < line.bars.size(); ++c) {
        const double up = 1.0 - (line.bars[c].y() - scene.area.y) / scene.area.height;
        REQUIRE(line.barValues[c].y() == Approx(scene.y.low + up * span));
    }
    // Across, a column's edges are the window's to within a pixel.
    const double perPixel = (scene.x.high - scene.x.low) / scene.area.width;
    REQUIRE(line.barValues.front().x() == Approx(scene.x.low).margin(perPixel));
    REQUIRE(line.barValues.back().x() == Approx(scene.x.high).margin(perPixel));
}

TEST_CASE("bars are written in a view and read back", "[bars]")
{
    const std::vector<double> values = walk(100000);
    Barred barred(values);
    const std::string state = barred.figure.state();
    REQUIRE(state.find("\"drawing\":\"bars\"") != std::string::npos);

    Figure other;
    other.setSize(800.0, 400.0);
    (void)other.plot().addLine(values.data(), static_cast<long long>(values.size()));
    REQUIRE(other.settings().drawing == LineDrawing::Stroke);
    REQUIRE(other.restore(state));
    REQUIRE(other.settings().drawing == LineDrawing::Bars);
    REQUIRE_FALSE(other.scene().lines[0].bars.empty());
}

TEST_CASE("a picture's bars are as wide as its own pixels, and leave the pane's alone", "[bars]")
{
    const std::vector<double> values = walk(400000);
    Barred barred(values);
    const std::vector<Point> before = barred.bars();
    const long long folded = barred.figure.plot().columnsFolded();

    SceneRequest request;
    request.picture = true;
    request.width = 1600.0;
    request.height = 800.0;
    request.pixelRatio = 1.0;
    const Scene picture = barred.figure.scene(request);
    REQUIRE(picture.lines[0].bars.size() ==
            2 * static_cast<std::size_t>(std::ceil(picture.area.width)));

    const std::vector<Point> after = barred.bars();
    REQUIRE(after == before);
    // Folded once for the picture and once more when the pane came back.
    REQUIRE(barred.figure.plot().columnsFolded() - folded > 0);
}

TEST_CASE("on a logarithmic y axis, a bar is what the fold can place", "[bars]")
{
    // Every column dips to zero, which has no place, beside values that do.
    std::vector<double> values(300000);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = i % 3 == 0 ? 0.0 : 10.0 + static_cast<double>(i % 7);
    }
    Barred barred(values);
    FigureSettings settings = barred.figure.settings();
    settings.yLog = true;
    barred.figure.setSettings(settings);
    const Scene scene = barred.figure.scene();
    const std::vector<Point>& bars = scene.lines[0].bars;
    REQUIRE_FALSE(bars.empty());
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        // Its largest and nothing under it: a stroke's thickness, not a bar
        // down to the bottom of the pane that no value reaches.
        REQUIRE(bars[c + 1].y() - bars[c].y() == Approx(1.0));
    }
}

TEST_CASE("on a logarithmic x axis, bars are drawn on the columns that hold a sample",
          "[bars]")
{
    const std::vector<double> values = walk(2000000);
    Barred barred(values);
    FigureSettings settings = barred.figure.settings();
    settings.xLog = true;
    barred.figure.setSettings(settings);
    const double y0 = barred.figure.camera().viewMinY();
    const double y1 = barred.figure.camera().viewMaxY();

    SECTION("decades of it leave the sparse end with empty columns, and bars on the rest")
    {
        barred.figure.setViewRange(1.0, 1000000.0, y0, y1);
        const Scene scene = barred.figure.scene();
        REQUIRE_FALSE(scene.lines[0].bars.empty());
        REQUIRE(scene.lines[0].runs.empty());
        REQUIRE(scene.lines[0].bars.size() <
                2 * static_cast<std::size_t>(std::ceil(scene.area.width)));
    }
    SECTION("an octave high on the axis is dense all the way across")
    {
        barred.figure.setViewRange(500000.0, 1000000.0, y0, y1);
        const Scene scene = barred.figure.scene();
        REQUIRE(scene.lines[0].bars.size() ==
                2 * static_cast<std::size_t>(std::ceil(scene.area.width)));
        REQUIRE(scene.lines[0].runs.empty());
    }
}

TEST_CASE("the crosshair reads a sample of a line drawn as bars", "[bars]")
{
    const std::vector<double> values = walk(200000);
    Barred barred(values);
    const Scene first = barred.figure.scene();
    REQUIRE_FALSE(first.lines[0].bars.empty());
    barred.figure.hover(first.area.x + first.area.width / 2.0,
                        first.area.y + first.area.height / 2.0);
    const Scene read = barred.figure.scene();
    REQUIRE(read.reading.valid);
    REQUIRE(read.reading.line == 0);
    // A sample of the line, at about the middle of it: what it reads is
    // measured, not a corner of a bar.
    REQUIRE(read.reading.x == Approx(100000.0).margin(3000.0));
    const auto at = static_cast<std::size_t>(std::llround(read.reading.x));
    REQUIRE(std::find(values.begin(), values.end(), read.reading.y) != values.end());
    REQUIRE(at < values.size());
}

TEST_CASE("stacked, a line's bars stay in its own band", "[bars]")
{
    const std::vector<double> values = walk(200000);
    Figure figure;
    figure.setSize(800.0, 600.0);
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    settings.stacked = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 2);
    const auto span = [](const DrawnLine& line) {
        REQUIRE_FALSE(line.bars.empty());
        double top = std::numeric_limits<double>::infinity();
        double bottom = -top;
        for (const Point& corner : line.bars) {
            top = std::min(top, corner.y());
            bottom = std::max(bottom, corner.y());
        }
        return std::pair{top, bottom};
    };
    const auto [firstTop, firstBottom] = span(scene.lines[0]);
    const auto [secondTop, secondBottom] = span(scene.lines[1]);
    // One above the other, with no row of the pane drawn on by both.
    REQUIRE((firstBottom <= secondTop || secondBottom <= firstTop));
}

TEST_CASE("a column grid is the same columns however a pan rounds", "[bars]")
{
    const std::optional<ColumnGrid> grid = columnGridFor(1000.0, 2000.0, false, 10.0, 800.0);
    REQUIRE(grid.has_value());
    REQUIRE(grid->count == 800);

    SECTION("a window a column along is the grid a column along")
    {
        const double column = grid->perColumn;
        const std::optional<ColumnGrid> along =
            columnGridFor(1000.0 + 3.0 * column, 2000.0 + 3.0 * column, false, 10.0, 800.0);
        REQUIRE(along.has_value());
        REQUIRE(along->sameColumns(*grid));
        REQUIRE(along->first == grid->first + 3);
    }
    SECTION("a span that differs only in its last bits is the same columns")
    {
        const std::optional<ColumnGrid> rounded =
            columnGridFor(1000.0, std::nextafter(2000.0, 3000.0), false, 10.0, 800.0);
        REQUIRE(rounded.has_value());
        REQUIRE(rounded->perColumn == grid->perColumn);
    }
    SECTION("each column starts where the last one ended, in ascending x")
    {
        for (long long k = grid->first; k < grid->first + grid->count; ++k) {
            REQUIRE(grid->edge(k + 1) > grid->edge(k));
        }
    }
    SECTION("a zoom is other columns")
    {
        const std::optional<ColumnGrid> closer = columnGridFor(1000.0, 1800.0, false, 10.0, 800.0);
        REQUIRE(closer.has_value());
        REQUIRE_FALSE(closer->sameColumns(*grid));
    }
}

TEST_CASE("a logarithmic column grid is fixed in the logarithm", "[bars]")
{
    const std::optional<ColumnGrid> grid = columnGridFor(10.0, 1000.0, true, 10.0, 200.0);
    REQUIRE(grid.has_value());
    REQUIRE(grid->perColumn == Approx(0.01).epsilon(1e-5));
    REQUIRE(grid->edge(grid->first) == Approx(10.0).epsilon(1e-3));
    // A pan on such an axis multiplies the window, which moves the same columns.
    const std::optional<ColumnGrid> along = columnGridFor(100.0, 10000.0, true, 10.0, 200.0);
    REQUIRE(along.has_value());
    REQUIRE(along->sameColumns(*grid));
    REQUIRE(along->first - grid->first == std::llround(1.0 / grid->perColumn));
    REQUIRE_FALSE(columnGridFor(-1.0, 10.0, true, 10.0, 200.0).has_value());
}

TEST_CASE("no window is no grid", "[bars]")
{
    REQUIRE_FALSE(columnGridFor(5.0, 5.0, false, 10.0, 200.0).has_value());
    REQUIRE_FALSE(columnGridFor(0.0, 1.0, false, 10.0, 0.0).has_value());
    REQUIRE_FALSE(columnGridFor(1e300, 1e300 + 1e285, false, 10.0, 200.0).has_value());
}

// --- adaptive: which columns are bars -----------------------------------------------------

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// What filledColumns() says of columns all `height` tall, each starting `slope`
/// pixels further down the pane than the last.
std::vector<unsigned char> filledOf(double height, double slope, std::size_t count = 40)
{
    std::vector<double> tops(count);
    std::vector<double> bottoms(count);
    for (std::size_t c = 0; c < count; ++c) {
        tops[c] = 100.0 + slope * static_cast<double>(c);
        bottoms[c] = tops[c] + height;
    }
    std::vector<unsigned char> filled;
    filledColumns(tops, bottoms, {}, {}, 1.0, filled);
    return filled;
}

std::size_t countOf(const std::vector<unsigned char>& columns)
{
    return static_cast<std::size_t>(std::count(columns.begin(), columns.end(), 1));
}

/// A stream the same on every machine, for data that must not be tuned to.
class Noise
{
public:
    explicit Noise(unsigned seed) : state_(seed) {}
    double operator()()
    {
        state_ = state_ * 1103515245u + 12345u;
        return static_cast<double>((state_ >> 16) & 0x7fff) / 32767.0 - 0.5;
    }

private:
    unsigned state_;
};

std::vector<double> noisy(std::size_t count, double amplitude, unsigned seed = 7)
{
    Noise noise(seed);
    std::vector<double> values(count);
    for (double& value : values) {
        value = amplitude * noise();
    }
    return values;
}

/// Level either side of a burst of noise: a line with both forms in it.
std::vector<double> burst(std::size_t count, std::size_t from, std::size_t to)
{
    std::vector<double> values = noisy(count, 2.0);
    for (std::size_t i = 0; i < count; ++i) {
        if (i < from || i >= to) {
            values[i] = std::sin(static_cast<double>(i) * 2e-5);
        }
    }
    return values;
}

struct Adaptive
{
    Figure figure;

    explicit Adaptive(const std::vector<double>& values, double width = 800.0, double ratio = 1.0)
    {
        figure.setSize(width, 400.0, ratio);
        (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
        FigureSettings settings = figure.settings();
        settings.drawing = LineDrawing::Adaptive;
        settings.cursor = false;
        settings.legend = false;
        figure.setSettings(settings);
    }
};

/// The pane columns that are bars, from where the bars are.
std::vector<long long> barColumns(const Scene& scene)
{
    std::vector<long long> columns;
    const std::vector<Point>& bars = scene.lines[0].bars;
    for (std::size_t c = 0; c < bars.size(); c += 2) {
        columns.push_back(std::llround(bars[c].x() - scene.area.x));
    }
    return columns;
}

/// Whether `point` lies inside any bar of `line`.
bool insideABar(const DrawnLine& line, const Point& point)
{
    for (std::size_t c = 0; c + 1 < line.bars.size(); c += 2) {
        if (point.x() >= line.bars[c].x() && point.x() <= line.bars[c + 1].x() &&
            point.y() >= line.bars[c].y() && point.y() <= line.bars[c + 1].y()) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("a column with a body in common with its neighbours is filled", "[adaptive]")
{
    SECTION("dense noise: about one height, nearly all of it shared")
    {
        REQUIRE(countOf(filledOf(60.0, 0.5)) == 40);
    }
    SECTION("a noisy line running steeply: the noise is what is shared")
    {
        REQUIRE(countOf(filledOf(40.0, 30.0)) == 40);
    }
    SECTION("a clean steep line: the neighbours only touch")
    {
        REQUIRE(countOf(filledOf(30.0, 30.0)) == 0);
    }
    SECTION("a level line with a little noise on it: under three strokes in common")
    {
        REQUIRE(countOf(filledOf(2.5, 0.0)) == 0);
    }
}

TEST_CASE("a tall column beside a short one is not filled, however much it overlaps", "[adaptive]")
{
    // A spike every column and a half: tall, tall, short. Every short one lies
    // wholly inside its tall neighbour, and is a stripe all the same.
    const std::size_t count = 60;
    std::vector<double> tops(count);
    std::vector<double> bottoms(count);
    for (std::size_t c = 0; c < count; ++c) {
        const bool tall = c % 3 != 2;
        tops[c] = tall ? 100.0 : 350.0;
        bottoms[c] = 400.0;
    }
    std::vector<unsigned char> filled;
    filledColumns(tops, bottoms, {}, {}, 1.0, filled);
    // The first has one neighbour to be judged by, and it is another tall one.
    // Everything else has a short one beside it.
    for (std::size_t c = 1; c < count; ++c) {
        REQUIRE(filled[c] == 0);
    }
}

TEST_CASE("a gap in the data is no neighbour, and a column too thin to draw is", "[adaptive]")
{
    std::vector<double> tops(21, 100.0);
    std::vector<double> bottoms(21, 200.0);
    tops[10] = kNaN;
    bottoms[10] = kNaN;
    std::vector<unsigned char> filled;

    SECTION("a band ending at a hole is a band up to its edge")
    {
        filledColumns(tops, bottoms, {}, {}, 1.0, filled);
        REQUIRE(filled[9] == 1);
        REQUIRE(filled[10] == 0);
        REQUIRE(filled[11] == 1);
    }
    SECTION("beside a column that holds too little, the line goes on as a stroke")
    {
        std::vector<unsigned char> kinds(21, kColumnWhole);
        kinds[10] = kColumnThin;
        filledColumns(tops, bottoms, kinds, {}, 1.0, filled);
        REQUIRE(filled[8] == 1);
        REQUIRE(filled[9] == 0);
        REQUIRE(filled[10] == 0);
        REQUIRE(filled[11] == 0);
        REQUIRE(filled[12] == 1);
    }
    SECTION("a line ending a few elements into a column does not end the band early")
    {
        std::vector<double> top(21, 100.0);
        std::vector<double> bottom(21, 200.0);
        // Two elements' worth, beside columns of hundreds.
        top[20] = 150.0;
        bottom[20] = 151.0;
        std::vector<unsigned char> kinds(21, kColumnWhole);
        filledColumns(top, bottom, kinds, {}, 1.0, filled);
        REQUIRE(filled[19] == 0);
        kinds[20] = kColumnCut;
        filledColumns(top, bottom, kinds, {}, 1.0, filled);
        REQUIRE(filled[19] == 1);
        REQUIRE(filled[20] == 1);
    }
    SECTION("a column with no neighbours at all is not a band")
    {
        const std::vector<double> oneTop = {kNaN, 100.0, kNaN};
        const std::vector<double> oneBottom = {kNaN, 200.0, kNaN};
        filledColumns(oneTop, oneBottom, {}, {}, 1.0, filled);
        REQUIRE(countOf(filled) == 0);
    }
}

TEST_CASE("a column keeps its answer until it is clearly the other", "[adaptive]")
{
    const auto answered = [](double common, unsigned char was) {
        const std::vector<double> tops = {100.0, 100.0, 100.0};
        const std::vector<double> bottoms = {100.0 + common, 100.0 + common, 100.0 + common};
        const std::vector<unsigned char> prior = {was, was, was};
        std::vector<unsigned char> filled;
        filledColumns(tops, bottoms, {}, prior, 1.0, filled);
        return filled[1];
    };
    // Over the bar to enter, under it to leave, and between them each stays.
    REQUIRE(answered(kBarEnterOverlap + 0.1, 0) == 1);
    REQUIRE(answered(kBarLeaveOverlap - 0.1, 1) == 0);
    const double between = (kBarEnterOverlap + kBarLeaveOverlap) / 2.0;
    REQUIRE(answered(between, 0) == 0);
    REQUIRE(answered(between, 1) == 1);
}

TEST_CASE("an answer fed back to itself does not change, so a still view cannot creep",
          "[adaptive]")
{
    Noise noise(3);
    std::vector<double> tops(4000);
    std::vector<double> bottoms(4000);
    for (std::size_t c = 0; c < tops.size(); ++c) {
        tops[c] = 100.0 + 40.0 * noise();
        // Heights from nothing to two hundred, so plenty land either side of
        // every bar and between the pairs of them.
        const double spread = std::abs(noise());
        bottoms[c] = tops[c] + 800.0 * spread * spread;
    }
    std::vector<unsigned char> first;
    filledColumns(tops, bottoms, {}, {}, 1.0, first);
    REQUIRE(countOf(first) > 0);
    REQUIRE(countOf(first) < first.size());
    std::vector<unsigned char> second;
    filledColumns(tops, bottoms, {}, first, 1.0, second);
    std::vector<unsigned char> third;
    filledColumns(tops, bottoms, {}, second, 1.0, third);
    // Once: a column that passed the lower bars only because it was filled had
    // to pass the higher ones to be filled, so the first feedback changes nothing.
    REQUIRE(second == first);
    REQUIRE(third == second);
}

TEST_CASE("stretches are held to a shortest length and a narrowest gap", "[adaptive]")
{
    const ColumnRule rule{16, 8};
    const auto of = [&](const std::string& pattern) {
        std::vector<unsigned char> filled;
        for (const char c : pattern) {
            filled.push_back(c == '#' ? 1 : 0);
        }
        std::vector<unsigned char> dense;
        denseStretches(filled, {}, rule, dense);
        return countOf(dense);
    };
    const std::string run(40, '#');
    const std::string none(40, '.');

    SECTION("a spike's few columns in a band stay in the band")
    {
        REQUIRE(of(none + run + "..." + run + none) == 83);
    }
    SECTION("a gap too wide is left a gap")
    {
        REQUIRE(of(none + run + std::string(9, '.') + run + none) == 80);
    }
    SECTION("a burst too short to be a band is dropped")
    {
        REQUIRE(of(none + std::string(15, '#') + none) == 0);
        REQUIRE(of(none + std::string(16, '#') + none) == 16);
    }
    SECTION("a comb of short runs is not bridged back into a band")
    {
        std::string comb;
        for (int i = 0; i < 40; ++i) {
            comb += "##...";
        }
        REQUIRE(of(none + comb + none) == 0);
    }
    SECTION("what dropping a burst leaves between two stretches is filled")
    {
        // Each gap is wider than the burst beside it, so neither is filled
        // first, and the burst goes: which leaves one gap of twelve -- too wide
        // -- or, here, of seven, which is not.
        REQUIRE(of(none + run + "..#.." + run + none) == 85);
    }
    SECTION("no gap with a column too thin to draw in it is filled")
    {
        std::string pattern = none + run + "..." + run + none;
        std::vector<unsigned char> filled;
        std::vector<unsigned char> kinds(pattern.size(), kColumnWhole);
        for (std::size_t c = 0; c < pattern.size(); ++c) {
            filled.push_back(pattern[c] == '#' ? 1 : 0);
        }
        kinds[81] = kColumnThin;
        std::vector<unsigned char> dense;
        denseStretches(filled, kinds, rule, dense);
        REQUIRE(countOf(dense) == 80);
    }
}

TEST_CASE("whatever the columns do, no stretch or gap comes out shorter than its limit",
          "[adaptive]")
{
    const ColumnRule rule{16, 8};
    Noise noise(11);
    std::vector<unsigned char> filled(20000);
    // Runs of every length, so every rule is reached.
    std::size_t c = 0;
    while (c < filled.size()) {
        const auto length =
            static_cast<std::size_t>(1.0 + 40.0 * std::abs(noise()) * std::abs(noise()) * 4.0);
        const unsigned char value = noise() > 0.0 ? 1 : 0;
        for (std::size_t k = 0; k < length && c < filled.size(); ++k, ++c) {
            filled[c] = value;
        }
    }
    std::vector<unsigned char> dense;
    denseStretches(filled, {}, rule, dense);
    REQUIRE(countOf(dense) > 0);
    std::size_t at = 0;
    bool first = true;
    while (at < dense.size()) {
        std::size_t end = at;
        while (end < dense.size() && dense[end] == dense[at]) {
            ++end;
        }
        // Either end of the columns is the only place a run may be cut short.
        if (at > 0 && end < dense.size()) {
            if (dense[at] != 0) {
                REQUIRE(end - at >= static_cast<std::size_t>(rule.run));
            }
            else {
                REQUIRE(end - at > static_cast<std::size_t>(rule.gap));
            }
        }
        at = end;
        first = false;
    }
    REQUIRE_FALSE(first);
}

TEST_CASE("where the pane stands decides nothing about any column in it", "[adaptive]")
{
    // The pane's edge is not an edge of anything: cut the columns anywhere, as a
    // pan does, and what is in the pane comes out as it did from the whole.
    const ColumnRule rule = columnRuleFor(1.0);
    const auto margin = static_cast<std::size_t>(rule.margin());
    Noise noise(23);
    std::vector<unsigned char> filled(6000);
    std::size_t c = 0;
    while (c < filled.size()) {
        const auto length =
            static_cast<std::size_t>(1.0 + 160.0 * std::abs(noise()) * std::abs(noise()));
        const unsigned char value = noise() > -0.1 ? 1 : 0;
        for (std::size_t k = 0; k < length && c < filled.size(); ++k, ++c) {
            filled[c] = value;
        }
    }
    std::vector<unsigned char> whole;
    denseStretches(filled, {}, rule, whole);
    const std::size_t pane = 800;
    for (std::size_t from = margin; from + pane + margin < filled.size(); from += 37) {
        const auto begin = filled.begin() + static_cast<std::ptrdiff_t>(from - margin);
        const auto end = filled.begin() + static_cast<std::ptrdiff_t>(from + pane + margin);
        const std::vector<unsigned char> seen(begin, end);
        std::vector<unsigned char> part;
        denseStretches(seen, {}, rule, part);
        for (std::size_t k = 0; k < pane; ++k) {
            REQUIRE(part[margin + k] == whole[from + k]);
        }
    }
}

TEST_CASE("a zoom's answers carry over to the same place on the axis", "[adaptive]")
{
    const std::optional<ColumnGrid> before = columnGridFor(0.0, 1000.0, false, 10.0, 100.0);
    const std::optional<ColumnGrid> after = columnGridFor(100.0, 300.0, false, 10.0, 100.0);
    REQUIRE(before.has_value());
    REQUIRE(after.has_value());
    std::vector<unsigned char> answers(100, 0);
    for (std::size_t c = 20; c < 25; ++c) {
        answers[c] = 1; // x from 200 to 250
    }
    std::vector<unsigned char> out;
    carriedColumns(*before, answers, *after, out);
    for (std::size_t c = 0; c < out.size(); ++c) {
        const double middle = 100.0 + (static_cast<double>(c) + 0.5) * 2.0;
        REQUIRE((out[c] != 0) == (middle >= 200.0 && middle < 250.0));
    }
    // Past what was held there is nothing to remember, and across scales nothing
    // that compares.
    const std::optional<ColumnGrid> away = columnGridFor(5000.0, 6000.0, false, 10.0, 100.0);
    carriedColumns(*before, answers, *away, out);
    REQUIRE(countOf(out) == 0);
    const std::optional<ColumnGrid> logarithmic = columnGridFor(1.0, 1000.0, true, 10.0, 100.0);
    carriedColumns(*before, answers, *logarithmic, out);
    REQUIRE(countOf(out) == 0);
}

// --- adaptive: a figure --------------------------------------------------------------------

TEST_CASE("a line is drawn as it is asked to be, and a view says which", "[adaptive]")
{
    for (const LineDrawing drawing :
         {LineDrawing::Stroke, LineDrawing::Bars, LineDrawing::Adaptive}) {
        LineDrawing back = LineDrawing::Stroke;
        REQUIRE(drawingOf(drawingName(drawing), back));
        REQUIRE(back == drawing);
    }
    LineDrawing untouched = LineDrawing::Bars;
    REQUIRE_FALSE(drawingOf("plaid", untouched));
    REQUIRE(untouched == LineDrawing::Bars);

    const std::vector<double> values = burst(200000, 80000, 120000);
    Adaptive adaptive(values);
    const std::string state = adaptive.figure.state();
    REQUIRE(state.find("\"drawing\":\"adaptive\"") != std::string::npos);
    Figure other;
    (void)other.plot().addLine(values.data(), static_cast<long long>(values.size()));
    REQUIRE(other.restore(state));
    REQUIRE(other.settings().drawing == LineDrawing::Adaptive);
}

TEST_CASE("a smooth line with a noisy middle is a stroke, then bars, then a stroke", "[adaptive]")
{
    const std::vector<double> values = burst(400000, 150000, 250000);
    Adaptive adaptive(values);
    const Scene scene = adaptive.figure.scene();
    const DrawnLine& line = scene.lines[0];
    REQUIRE(line.runs.size() == 2);
    REQUIRE_FALSE(line.bars.empty());

    // The bars are where the noise is, to within the column a seam can reach.
    const double perPixel = 400000.0 / scene.area.width;
    const std::vector<long long> columns = barColumns(scene);
    REQUIRE(static_cast<double>(columns.front()) == Approx(150000.0 / perPixel).margin(2.0));
    REQUIRE(static_cast<double>(columns.back()) == Approx(250000.0 / perPixel).margin(2.0));
    // ...in one stretch, with nothing missing from it.
    REQUIRE(columns.back() - columns.front() + 1 == static_cast<long long>(columns.size()));
}

TEST_CASE("where the two forms meet, the stroke ends inside the bar", "[adaptive]")
{
    // A stroke stopping at the bar's edge could stop above or below it, which is
    // a gap in the line. Running on to an element of the bar's column, which the
    // bar holds, it cannot.
    const std::vector<double> values = burst(400000, 150000, 250000);
    const auto check = [](const Scene& scene) {
        const DrawnLine& line = scene.lines[0];
        REQUIRE(line.runs.size() == 2);
        REQUIRE(insideABar(line, line.runs[0].back()));
        REQUIRE(insideABar(line, line.runs[1].front()));
        // And the strokes' other ends do not reach into the bars at all.
        REQUIRE_FALSE(insideABar(line, line.runs[0].front()));
        REQUIRE_FALSE(insideABar(line, line.runs[1].back()));
    };
    SECTION("upright")
    {
        Adaptive adaptive(values);
        check(adaptive.figure.scene());
    }
    SECTION("on a display of two")
    {
        Adaptive adaptive(values, 800.0, 2.0);
        check(adaptive.figure.scene());
    }
    SECTION("at a ratio that puts the gutter between two device pixels")
    {
        Adaptive adaptive(values, 800.0, 1.5);
        check(adaptive.figure.scene());
    }
    SECTION("flipped")
    {
        Adaptive adaptive(values);
        FigureSettings settings = adaptive.figure.settings();
        settings.flipped = true;
        adaptive.figure.setSettings(settings);
        check(adaptive.figure.scene());
    }
}

TEST_CASE("no stroke is drawn under a stretch of bars", "[adaptive]")
{
    const std::vector<double> values = burst(400000, 150000, 250000);
    Adaptive adaptive(values);
    const Scene scene = adaptive.figure.scene();
    const DrawnLine& line = scene.lines[0];
    const double from = line.bars.front().x();
    const double to = line.bars.back().x();
    for (const std::vector<Point>& run : line.runs) {
        for (std::size_t i = 1; i + 1 < run.size(); ++i) {
            REQUIRE_FALSE((run[i].x() > from && run[i].x() < to));
        }
    }
}

TEST_CASE("a pan changes no column's answer and moves both forms rigidly", "[adaptive]")
{
    const std::vector<double> values = burst(800000, 300000, 500000);
    Adaptive adaptive(values);
    Figure& figure = adaptive.figure;
    (void)figure.scene();
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();
    figure.setViewRange(200000.0, 400000.0, y0, y1);
    const Scene first = figure.scene();
    const auto paneColumns = static_cast<double>(std::ceil(first.area.width));
    const double width = figure.camera().viewMaxX() - figure.camera().viewMinX();
    const std::optional<ColumnGrid> grid = columnGridFor(
        figure.camera().viewMinX(), figure.camera().viewMaxX(), false, 10.0, first.area.width);
    REQUIRE(grid.has_value());
    const double column = grid->perColumn;
    const double start = figure.camera().viewMinX();
    (void)paneColumns;

    // The border enters the pane from the right as this goes on, so a column's
    // answer is asked at the pane's edge and again well inside it.
    const auto barsAt = [&](int step) {
        const double at = start + step * column;
        figure.setViewRange(at, at + width, y0, y1);
        return figure.scene();
    };
    const long long foldedBefore = figure.plot().columnsFolded();
    const Scene origin = barsAt(0);
    const long long foldedAtOrigin = figure.plot().columnsFolded();
    std::vector<long long> before = barColumns(origin);
    std::vector<Point> stroke =
        origin.lines[0].runs.empty() ? std::vector<Point>{} : origin.lines[0].runs[0];
    (void)foldedBefore;
    for (int step = 1; step <= 300; ++step) {
        const Scene scene = barsAt(step);
        const std::vector<long long> now = barColumns(scene);
        // Every column on screen in both frames gave the same answer.
        for (const long long c : before) {
            const long long moved = c - 1;
            if (moved >= 0) {
                REQUIRE(std::binary_search(now.begin(), now.end(), moved));
            }
        }
        for (const long long c : now) {
            const long long back = c + 1;
            if (back < static_cast<long long>(scene.area.width) - 1) {
                REQUIRE(std::binary_search(before.begin(), before.end(), back));
            }
        }
        before = now;
    }
    // One new column a frame, past the far side of the margin and no others.
    REQUIRE(figure.plot().columnsFolded() - foldedAtOrigin == 300);
    REQUIRE_FALSE(before.empty());
}

TEST_CASE("the stroke moves with the bars, a whole device pixel at a time", "[adaptive]")
{
    const std::vector<double> values = burst(800000, 300000, 500000);
    Adaptive adaptive(values);
    Figure& figure = adaptive.figure;
    (void)figure.scene();
    const double y0 = figure.camera().viewMinY();
    const double y1 = figure.camera().viewMaxY();
    figure.setViewRange(100000.0, 400000.0, y0, y1);
    const Scene first = figure.scene();
    const double width = figure.camera().viewMaxX() - figure.camera().viewMinX();
    const std::optional<ColumnGrid> grid =
        columnGridFor(100000.0, 100000.0 + width, false, 10.0, first.area.width);
    REQUIRE(grid.has_value());
    const double column = grid->perColumn;
    const double onGrid = static_cast<double>(grid->first) * column;

    figure.setViewRange(onGrid, onGrid + width, y0, y1);
    const Scene placed = figure.scene();
    REQUIRE_FALSE(placed.lines[0].runs.empty());
    const std::vector<Point> run = placed.lines[0].runs[0];

    SECTION("a fraction of a column moves nothing")
    {
        figure.setViewRange(onGrid + 0.2 * column, onGrid + 0.2 * column + width, y0, y1);
        const Scene nudged = figure.scene();
        REQUIRE(nudged.lines[0].runs[0].size() == run.size());
        for (std::size_t i = 0; i < run.size(); ++i) {
            REQUIRE(nudged.lines[0].runs[0][i].x() == Approx(run[i].x()).margin(1e-6));
            REQUIRE(nudged.lines[0].runs[0][i].y() == run[i].y());
        }
    }
    SECTION("three columns move it three pixels")
    {
        figure.setViewRange(onGrid + 3.0 * column, onGrid + 3.0 * column + width, y0, y1);
        const Scene moved = figure.scene();
        const std::vector<Point>& now = moved.lines[0].runs[0];
        // The same points, by what they are, however many are off the end.
        for (std::size_t i = 10; i + 10 < run.size(); ++i) {
            const auto found = std::find_if(now.begin(), now.end(), [&](const Point& p) {
                return std::abs(p.x() - (run[i].x() - 3.0)) < 1e-6 && p.y() == run[i].y();
            });
            REQUIRE(found != now.end());
        }
    }
}

TEST_CASE("going back and forth over a threshold settles rather than flickering", "[adaptive]")
{
    // Noise a little over what it takes to be bars, at the zoom this starts from,
    // so that a y zoom out takes it under and a zoom in brings it back.
    const std::vector<double> values = noisy(400000, 2.0);
    Adaptive adaptive(values);
    Figure& figure = adaptive.figure;
    (void)figure.scene();
    const double x0 = figure.camera().viewMinX();
    const double x1 = figure.camera().viewMaxX();

    SECTION("a y zoom")
    {
        // Half the noise's height in stroke widths is the bar to leave by, and
        // between the bars it stays what it was. So find a window in between.
        double span = 400.0;
        Scene scene;
        figure.setViewRange(x0, x1, -span, span);
        for (; span > 0.1; span /= 1.1) {
            figure.setViewRange(x0, x1, -span, span);
            scene = figure.scene();
            if (!scene.lines[0].bars.empty()) {
                break;
            }
        }
        REQUIRE_FALSE(scene.lines[0].bars.empty());
        const std::size_t bars = scene.lines[0].bars.size();
        // A few percent either way, back and forth: nothing changes.
        for (int i = 0; i < 20; ++i) {
            const double wobble = i % 2 == 0 ? span * 1.04 : span;
            figure.setViewRange(x0, x1, -wobble, wobble);
            REQUIRE(figure.scene().lines[0].bars.size() == bars);
        }
    }
    SECTION("a zoom along x")
    {
        const auto wheel = [&](double delta) {
            figure.wheel(400.0, 200.0, delta, Modifiers{});
            return figure.scene();
        };
        (void)wheel(120.0);
        const std::vector<long long> settledIn = barColumns(wheel(0.0));
        (void)wheel(-120.0);
        const std::vector<long long> settledOut = barColumns(wheel(0.0));
        for (int i = 0; i < 10; ++i) {
            (void)wheel(120.0);
            REQUIRE(barColumns(wheel(0.0)) == settledIn);
            (void)wheel(-120.0);
            REQUIRE(barColumns(wheel(0.0)) == settledOut);
        }
    }
    SECTION("no wobble at all: a still view stays exactly as it is")
    {
        const std::vector<Point> bars = figure.scene().lines[0].bars;
        for (int i = 0; i < 5; ++i) {
            REQUIRE(figure.scene().lines[0].bars == bars);
        }
    }
}

TEST_CASE("what a line's columns last answered goes with the line, not with its number",
          "[adaptive]")
{
    // Between the bar to enter bars by and the bar to leave them by, a column
    // stays what it last was: the noise below is bars there if it came from
    // bars and a stroke if it came from a stroke, as the smooth line before it
    // is. Taking the smooth line away makes the noise line 0, and it is to
    // keep its own answers rather than inherit the stroke's.
    const std::vector<double> values = noisy(400000, 2.0);
    std::vector<double> smooth(values.size());
    for (std::size_t i = 0; i < smooth.size(); ++i) {
        smooth[i] = std::sin(static_cast<double>(i) * 2e-5);
    }
    Adaptive adaptive(smooth);
    Figure& figure = adaptive.figure;
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    // Room to zoom out to where the noise is a stroke: a view is held to the
    // lines' extent.
    FigureSettings settings = figure.settings();
    settings.fitYLow = -1e4;
    settings.fitYHigh = 1e4;
    figure.setSettings(settings);
    (void)figure.scene();
    const double x0 = figure.camera().viewMinX();
    const double x1 = figure.camera().viewMaxX();
    const auto barsAt = [&](double span, int line) {
        figure.setViewRange(x0, x1, -span, span);
        return figure.scene().lines[static_cast<std::size_t>(line)].bars.size();
    };
    // Zoomed in from a stroke until the noise enters bars, at `enter`; the
    // span before it, `between`, it did not enter at.
    double between = 1e4;
    double enter = between;
    REQUIRE(barsAt(enter, 1) == 0);
    while (enter > 0.01 && barsAt(enter, 1) == 0) {
        between = enter;
        enter /= 1.1;
    }
    REQUIRE(barsAt(enter, 1) > 0);
    // From bars, out to `between`: still bars, so the answer there is memory.
    const std::size_t bars = barsAt(between, 1);
    REQUIRE(bars > 0);
    REQUIRE(figure.scene().lines[0].bars.empty());
    figure.removeLine(0);
    CHECK(barsAt(between, 0) == bars);

    // A figure emptied starts every line afresh, as it first did: a stroke
    // there, whatever a line of the same number last answered.
    REQUIRE(barsAt(enter, 0) > 0);
    REQUIRE(barsAt(between, 0) == bars);
    figure.clear();
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    CHECK(barsAt(between, 0) == 0);
    // And so does a figure handed another source, which numbers its own lines.
    REQUIRE(barsAt(enter, 0) > 0);
    REQUIRE(barsAt(between, 0) == bars);
    Plot other;
    (void)other.addLine(values.data(), static_cast<long long>(values.size()));
    figure.setSource(&other);
    CHECK(barsAt(between, 0) == 0);
    figure.setSource(nullptr);
}

TEST_CASE("each signal gets the form that suits it", "[adaptive]")
{
    SECTION("dense noise fills the pane")
    {
        const std::vector<double> values = noisy(400000, 2.0);
        Adaptive adaptive(values);
        const Scene scene = adaptive.figure.scene();
        REQUIRE(scene.lines[0].runs.empty());
        REQUIRE_FALSE(scene.lines[0].bars.empty());
    }
    SECTION("a clean curve is a stroke from end to end")
    {
        std::vector<double> values(400000);
        for (std::size_t i = 0; i < values.size(); ++i) {
            values[i] = std::sin(static_cast<double>(i) * 1e-4);
        }
        Adaptive adaptive(values);
        const Scene scene = adaptive.figure.scene();
        REQUIRE(scene.lines[0].bars.empty());
        REQUIRE(scene.lines[0].runs.size() == 1);
    }
    SECTION("a spike every column and a half is not a band of stripes")
    {
        // What the demo's random walk is, at about 1.6 columns a spike.
        std::vector<double> values(1000000, 0.0);
        Noise noise(5);
        double at = 0.0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            at += noise();
            values[i] = i % 997 == 996 ? at + 500.0 : at;
        }
        Adaptive adaptive(values, 1628.0);
        const Scene scene = adaptive.figure.scene();
        REQUIRE(scene.lines[0].bars.empty());
    }
    SECTION("under a sample a column there is nothing to fill")
    {
        const std::vector<double> values = noisy(800, 2.0);
        Adaptive adaptive(values);
        const Scene scene = adaptive.figure.scene();
        REQUIRE(scene.lines[0].bars.empty());
        REQUIRE(scene.lines[0].runs.size() == 1);
    }
}

TEST_CASE("a logarithmic x axis is a stroke where it is sparse and bars where it is not",
          "[adaptive]")
{
    const std::vector<double> values = noisy(2000000, 2.0);
    Adaptive adaptive(values);
    FigureSettings settings = adaptive.figure.settings();
    settings.xLog = true;
    adaptive.figure.setSettings(settings);
    const Scene scene = adaptive.figure.scene();
    const DrawnLine& line = scene.lines[0];
    REQUIRE_FALSE(line.bars.empty());
    REQUIRE_FALSE(line.runs.empty());
    // The first decades are a few elements a column, so the bars start late, and
    // reach the pane's right edge.
    const double first = line.bars.front().x() - scene.area.x;
    REQUIRE(first > scene.area.width / 4.0);
    REQUIRE(line.bars.back().x() >= scene.area.x + scene.area.width - 2.0);
    // ...and the stroke comes up to them.
    REQUIRE(insideABar(line, line.runs.back().back()));
}

TEST_CASE("a dense oscillation stays bars where neighbouring columns differ in height",
          "[adaptive]")
{
    std::vector<double> values(400000);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(static_cast<double>(i) * 0.7);
    }
    Adaptive adaptive(values);
    const Scene scene = adaptive.figure.scene();
    REQUIRE_FALSE(scene.lines[0].bars.empty());
    REQUIRE(scene.lines[0].runs.empty());
}

TEST_CASE("a hole in a band is a hole, with no stroke across it", "[adaptive]")
{
    std::vector<double> values = noisy(400000, 2.0);
    for (std::size_t i = 150000; i < 170000; ++i) {
        values[i] = kNaN;
    }
    Adaptive adaptive(values);
    const Scene scene = adaptive.figure.scene();
    const double perPixel = 400000.0 / scene.area.width;
    const double from = scene.area.x + 150000.0 / perPixel + 2.0;
    const double to = scene.area.x + 170000.0 / perPixel - 2.0;
    const DrawnLine& line = scene.lines[0];
    for (std::size_t c = 0; c < line.bars.size(); c += 2) {
        REQUIRE_FALSE((line.bars[c].x() >= from && line.bars[c].x() < to));
    }
    for (const std::vector<Point>& run : line.runs) {
        for (const Point& point : run) {
            REQUIRE_FALSE((point.x() >= from && point.x() < to));
        }
    }
}

TEST_CASE("wherever adaptive cannot use bars, it is the stroke itself", "[adaptive]")
{
    const std::vector<double> values = burst(400000, 150000, 250000);
    Adaptive adaptive(values);
    Figure plain;
    plain.setSize(800.0, 400.0);
    (void)plain.plot().addLine(values.data(), static_cast<long long>(values.size()));
    FigureSettings settings = plain.settings();
    settings.cursor = false;
    settings.legend = false;
    plain.setSettings(settings);
    const Scene stroke = plain.scene();

    SECTION("for a host that does not paint them")
    {
        SceneRequest request;
        request.geometry.bars = false;
        const Scene scene = adaptive.figure.scene(request);
        REQUIRE(scene.lines[0].bars.empty());
        REQUIRE(scene.lines[0].runs == stroke.lines[0].runs);
        REQUIRE(scene.lines[0].triangles == stroke.lines[0].triangles);
    }
    SECTION("past a line's share of the vertices")
    {
        const std::vector<double> small = noisy(4000, 2.0);
        Adaptive many(small);
        for (int i = 0; i < 999; ++i) {
            (void)many.figure.plot().addLine(small.data(), static_cast<long long>(small.size()));
        }
        const Scene scene = many.figure.scene();
        REQUIRE(scene.lines[0].bars.empty());
        REQUIRE_FALSE(scene.lines[0].runs.empty());
    }
}

TEST_CASE("the stroke's values are the data's, wherever the columns put it", "[adaptive]")
{
    const std::vector<double> values = burst(400000, 150000, 250000);
    Adaptive adaptive(values);
    const Scene scene = adaptive.figure.scene();
    const DrawnLine& line = scene.lines[0];
    REQUIRE(line.values.size() == line.runs.size());
    for (const std::vector<Point>& run : line.values) {
        for (const Point& point : run) {
            const auto at = static_cast<std::size_t>(std::llround(point.x()));
            REQUIRE(at < values.size());
            REQUIRE(point.y() == Approx(values[at]).margin(1e-6));
        }
    }
}

TEST_CASE("a marker marks a sample, whichever form it is drawn in", "[adaptive]")
{
    // Markers only come with a fold of bucket one, which is under a sample a
    // column, so here adaptive is a stroke and the two must agree.
    const std::vector<double> values = noisy(100000, 2.0);
    Adaptive adaptive(values);
    FigureSettings settings = adaptive.figure.settings();
    settings.markers = true;
    adaptive.figure.setSettings(settings);
    (void)adaptive.figure.scene();
    const double y0 = adaptive.figure.camera().viewMinY();
    const double y1 = adaptive.figure.camera().viewMaxY();
    adaptive.figure.setViewRange(1000.0, 1300.0, y0, y1);
    const Scene mixed = adaptive.figure.scene();
    settings.drawing = LineDrawing::Stroke;
    adaptive.figure.setSettings(settings);
    const Scene stroked = adaptive.figure.scene();
    REQUIRE_FALSE(stroked.lines[0].markers.empty());
    REQUIRE(mixed.lines[0].markers.size() == stroked.lines[0].markers.size());
}

TEST_CASE("a picture is decided for its own columns and leaves the pane's as they were",
          "[adaptive]")
{
    const std::vector<double> values = burst(400000, 150000, 250000);
    Adaptive adaptive(values);
    const std::vector<Point> before = adaptive.figure.scene().lines[0].bars;

    SceneRequest request;
    request.picture = true;
    request.width = 1600.0;
    request.height = 800.0;
    request.pixelRatio = 1.0;
    const Scene picture = adaptive.figure.scene(request);
    REQUIRE_FALSE(picture.lines[0].bars.empty());
    REQUIRE(picture.lines[0].runs.size() == 2);
    REQUIRE(insideABar(picture.lines[0], picture.lines[0].runs[0].back()));

    REQUIRE(adaptive.figure.scene().lines[0].bars == before);
}

// --- points ---------------------------------------------------------------------

namespace {

/// A cloud the same on every machine: about a bell in each coordinate, the sum
/// of four draws, from `x0` to `x0 + 1` and `y0` to `y0 + 1`.
struct Cloud
{
    std::vector<double> x;
    std::vector<double> y;
};

Cloud cloud(std::size_t count, unsigned seed, double x0 = 0.0, double y0 = 0.0)
{
    Cloud c;
    unsigned state = seed;
    const auto draw = [&] {
        state = state * 1103515245u + 12345u;
        return static_cast<double>((state >> 16) & 0x7fff) / 32767.0;
    };
    for (std::size_t i = 0; i < count; ++i) {
        c.x.push_back(x0 + (draw() + draw() + draw() + draw()) / 4.0);
        c.y.push_back(y0 + (draw() + draw() + draw() + draw()) / 4.0);
    }
    return c;
}

int addCloud(Figure& figure, const Cloud& c, const std::string& name = "cloud")
{
    return figure.plot().addPoints(c.x.data(), c.y.data(), static_cast<long long>(c.x.size()),
                                   name);
}

} // namespace

TEST_CASE("points copied in are held whole and say what they span", "[points][plot]")
{
    Plot plot;
    Cloud c = cloud(5000, 3, 10.0, -2.0);
    c.x[7] = std::nan("");
    c.y[9] = -1e9; // far below the rest, and finite: part of the extent
    const int line = plot.addPoints(c.x.data(), c.y.data(), 5000, "cloud");
    CHECK(plot.kind(line) == LineKind::Points);
    CHECK(plot.length(line) == 5000);
    CHECK(plot.ready(line));
    CHECK(plot.name(line) == "cloud");
    const LineExtent y = plot.extent(line);
    REQUIRE(y.finite);
    CHECK(y.minimum == -1e9);
    CHECK(y.maximum == *std::max_element(c.y.begin(), c.y.end()));
    const Span x = plot.xExtent(line);
    double low = 1e300;
    double high = -1e300;
    for (const double v : c.x) {
        if (std::isfinite(v)) {
            low = std::min(low, v);
            high = std::max(high, v);
        }
    }
    CHECK(x.low == low);
    CHECK(x.high == high);
    CHECK(plot.xPositiveMinimum(line) == low);
    // Not a line: nothing to fold, and a tree of every point to draw.
    CHECK(plot.drawLine(line).count == 0);
    const PointTree* tree = plot.drawPoints(line, false, false);
    REQUIRE(tree != nullptr);
    CHECK(tree->size() == 5000);
    CHECK(tree->drawable == 4999); // the NaN
}

TEST_CASE("points streamed in pieces are the points copied in whole", "[points][plot]")
{
    const Cloud c = cloud(10000, 5);
    Plot plot;
    const int whole = plot.addPoints(c.x.data(), c.y.data(), 10000);
    const int pieces = plot.beginPoints(10000);
    CHECK_FALSE(plot.ready(pieces));
    for (long long at = 0; at < 10000; at += 777) {
        const long long count = std::min<long long>(777, 10000 - at);
        plot.appendPoints(pieces, c.x.data() + at, c.y.data() + at, count);
    }
    plot.finishLine(pieces);
    REQUIRE(plot.ready(pieces));
    const PointTree* a = plot.drawPoints(whole, false, false);
    const PointTree* b = plot.drawPoints(pieces, false, false);
    REQUIRE(a->size() == b->size());
    CHECK(a->element == b->element);
    CHECK(a->x == b->x);
    CHECK(plot.extent(whole).minimum == plot.extent(pieces).minimum);
}

TEST_CASE("a scatter's x is its own, and it refuses a time base and a reader", "[points][plot]")
{
    const Cloud c = cloud(100, 7);
    Plot plot;
    const int line = plot.addPoints(c.x.data(), c.y.data(), 100);
    const std::vector<double> time = ramp(100, 0.0, 1.0);
    CHECK_THROWS(plot.setLineTime(line, time.data(), 100));
    CHECK_THROWS(plot.setLineReader(line, [](long long, long long, double*) { return true; }));
    // ...and the plot's x is not its x either.
    const Span before = plot.xExtent(line);
    plot.setIndexAxis(1000.0, 3.0);
    plot.setTime(time.data(), 100);
    CHECK(plot.xExtent(line) == before);
}

TEST_CASE("values and colours handed over are kept with each point", "[points][plot]")
{
    const Cloud c = cloud(3000, 11);
    Plot plot;
    const int line = plot.addPoints(c.x.data(), c.y.data(), 3000);
    CHECK_FALSE(plot.valueExtent(line).finite);
    std::vector<double> values = ramp(3000, -5.0, 0.01);
    values[100] = std::nan("");
    plot.setPointValues(line, values.data(), 3000);
    const LineExtent extent = plot.valueExtent(line);
    REQUIRE(extent.finite);
    CHECK(extent.minimum == -5.0);
    CHECK(extent.maximum == Approx(-5.0 + 2999 * 0.01));
    std::vector<std::uint8_t> rgba(4 * 3000);
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = static_cast<std::uint8_t>(i % 251);
    }
    plot.setPointColours(line, rgba.data(), 3000);
    CHECK_THROWS(plot.setPointValues(line, values.data(), 2999)); // a value a point
    // Ordered again for other scales, each point keeps what it carries.
    const PointTree* tree = plot.drawPoints(line, true, false);
    REQUIRE(tree->xLog);
    for (std::size_t s = 0; s < tree->x.size(); ++s) {
        const std::uint32_t e = tree->element[s];
        CHECK(tree->x[s] == c.x[e]);
        if (!std::isnan(values[e])) {
            CHECK(tree->values[s] == values[e]);
        }
        CHECK(tree->rgba[4 * s + 1] == rgba[4 * e + 1]);
    }
    plot.setPointValues(line, nullptr, 0);
    CHECK_FALSE(plot.valueExtent(line).finite);
}

TEST_CASE("a scatter is held against the budget, and the lines share what it leaves",
          "[points][plot]")
{
    Plot plot;
    plot.setBudgetBytes(64LL << 20); // eight million doubles
    const std::vector<double> long_ = walk(2000000);
    const int line = plot.addLine(long_.data(), 2000000);
    CHECK(plot.baseBucket(line) == 1);
    // A scatter of a million points holds four or five million doubles, which
    // leaves the line too little to be held element for element: it gives back
    // what it must, and the two together stay inside the budget.
    const Cloud c = cloud(1000000, 13);
    const int points = plot.addPoints(c.x.data(), c.y.data(), 1000000);
    CHECK(plot.length(points) == 1000000);
    CHECK(plot.baseBucket(line) > 1);
    CHECK(plot.heldDoubles() <= plot.budgetDoubles());
}

namespace {

/// A figure of a scatter alone, its points drawn as markers so a test can read
/// where each one is.
Figure scatterOf(const Cloud& c, double width = 800.0, double height = 500.0)
{
    Figure figure;
    (void)addCloud(figure, c);
    figure.setSize(width, height);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    return figure;
}

/// Where a scatter drew element `e`, or nothing.
std::optional<Point> markerOf(const DrawnLine& drawn, long long e)
{
    for (std::size_t i = 0; i < drawn.markerElements.size(); ++i) {
        if (drawn.markerElements[i] == e) {
            return drawn.markers[i];
        }
    }
    return std::nullopt;
}

bool inside(const Point& p, const PaneRect& a, double slack = 0.0)
{
    return p.x() >= a.x - slack && p.x() <= a.x + a.width + slack && p.y() >= a.y - slack &&
           p.y() <= a.y + a.height + slack;
}

} // namespace

TEST_CASE("a scatter is drawn as dots in the pane it shares with a line", "[points][figure]")
{
    Figure figure = figureOf({ramp(1000, 0.0, 0.01)}); // x from 0 to 999, y to 10
    Cloud c = cloud(2000, 17, 0.0, 4.0);
    for (double& x : c.x) {
        x = 200.0 + 900.0 * x; // from 200 to 1100: past the line's end
    }
    const int points = addCloud(figure, c);
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 2);
    const DrawnLine& dots = drawnOf(scene, points);
    CHECK(dots.kind == LineKind::Points);
    CHECK(dots.runs.empty());
    CHECK(dots.triangles.empty());
    REQUIRE_FALSE(dots.markers.empty());
    CHECK(dots.markers.size() == dots.markerElements.size());
    CHECK(dots.markerColours.empty()); // one colour, the scatter's
    for (const Point& p : dots.markers) {
        CHECK(inside(p, scene.area, dots.markerRadius + 1.0));
    }
    // One x axis over both, and one y.
    CHECK(scene.x.low == 0.0);
    CHECK(scene.x.high > 1000.0);
    CHECK(scene.y.high > 5.0);
    CHECK(scene.y.low < 0.0);
    // Every point of a cloud this sparse has a cell of its own.
    CHECK(dots.markers.size() > 1500);
}

TEST_CASE("a scatter keeps its colour when a line before it is hidden", "[points][figure]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0), ramp(100, 1.0, 1.0)});
    const int points = addCloud(figure, cloud(100, 19));
    const Rgba before = drawnOf(figure.scene(), points).colour;
    LineSettings hidden;
    hidden.visible = false;
    figure.setLineSettings(0, hidden);
    const Rgba after = drawnOf(figure.scene(), points).colour;
    CHECK(before == after);
}

TEST_CASE("a pan moves a scatter's dots and changes none of them", "[points][figure]")
{
    Figure figure = scatterOf(cloud(200000, 23));
    figure.wheel(400, 250, 240, {}); // in a little, so there is somewhere to pan
    const Scene at = figure.scene();
    figure.press(400, 250, Button::Left, {});
    figure.move(437, 231, {});
    figure.release(437, 231, Button::Left, {});
    const Scene moved = figure.scene();
    const DrawnLine& a = at.lines.front();
    const DrawnLine& b = moved.lines.front();
    // Every point drawn well inside both panes before is drawn after, the drag
    // away from where it was.
    PaneRect inner = at.area;
    inner.x += 60;
    inner.y += 60;
    inner.width -= 120;
    inner.height -= 120;
    long long kept = 0;
    for (std::size_t i = 0; i < a.markers.size(); ++i) {
        if (!inside(a.markers[i], inner)) {
            continue;
        }
        const std::optional<Point> there = markerOf(b, a.markerElements[i]);
        REQUIRE(there.has_value());
        CHECK(there->x() - a.markers[i].x() == Approx(37.0).margin(1e-6));
        CHECK(there->y() - a.markers[i].y() == Approx(-19.0).margin(1e-6));
        ++kept;
    }
    CHECK(kept > 1000);
}

TEST_CASE("past its share of markers a scatter is an image, and a host without images gets dots",
          "[points][figure]")
{
    Figure figure = scatterOf(cloud(300000, 29));
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Adaptive;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    REQUIRE(dots.image.has_value());
    CHECK(dots.markers.empty());
    const PaneImage& image = *dots.image;
    CHECK(image.rgba.size() == 4u * static_cast<std::size_t>(image.width * image.height));
    CHECK(image.at.x >= scene.area.x);
    CHECK(image.at.x + image.at.width <= scene.area.x + scene.area.width + 1e-9);
    long long inked = 0;
    for (std::size_t p = 3; p < image.rgba.size(); p += 4) {
        inked += image.rgba[p] > 0 ? 1 : 0;
    }
    CHECK(inked > 1000);
    // A host that paints no images is handed every point as a dot.
    SceneRequest request;
    request.geometry.images = false;
    const Scene dotted = figure.scene(request);
    const DrawnLine& every = dotted.lines.front();
    CHECK_FALSE(every.image.has_value());
    CHECK(static_cast<long long>(every.markers.size()) > maxMarkersFor(1));
    // A small scatter beside it is still dots: each has its share.
    const int small = addCloud(figure, cloud(500, 31, 0.3, 0.3));
    const Scene both = figure.scene();
    CHECK(drawnOf(both, 0).image.has_value());
    CHECK_FALSE(drawnOf(both, small).image.has_value());
    CHECK_FALSE(drawnOf(both, small).markers.empty());
}

TEST_CASE("the image of a scatter differs little from every point of it painted",
          "[points][figure]")
{
    // The image is of the points the walk drew; the reference is every point,
    // painted in the order handed over. Where they differ is where a cell
    // holds two points of different colour and the walk drew the later one a
    // cell over: the measure is the share of covered pixels whose colour is
    // off by more than an eighth.
    for (const bool dense : {false, true}) {
        const Cloud c = cloud(dense ? 400000 : 40000, 37);
        Figure figure = scatterOf(c, 640, 400);
        figure.plot().setPointValues(0, c.x.data(), static_cast<long long>(c.x.size()));
        FigureSettings settings = figure.settings();
        settings.pointDrawing = PointDrawing::Image;
        settings.colourBar = false;
        figure.setSettings(settings);
        const Scene scene = figure.scene();
        REQUIRE(scene.lines.front().image.has_value());
        const PaneImage& image = *scene.lines.front().image;
        // Every point, by hand, where the scene placed the image.
        const double xLow = scene.x.low;
        const double xHigh = scene.x.high;
        const double yLow = scene.y.low;
        const double yHigh = scene.y.high;
        const std::vector<Rgba> stops = *ramp("viridis");
        const double vLow = *std::min_element(c.x.begin(), c.x.end());
        const double vHigh = *std::max_element(c.x.begin(), c.x.end());
        std::vector<Point> centres;
        std::vector<Rgba> colours;
        for (std::size_t i = 0; i < c.x.size(); ++i) {
            const double px = scene.area.x + (c.x[i] - xLow) / (xHigh - xLow) * scene.area.width;
            const double py =
                scene.area.y + (1.0 - (c.y[i] - yLow) / (yHigh - yLow)) * scene.area.height;
            centres.emplace_back(px - image.at.x, py - image.at.y);
            colours.push_back(rampColor(stops, (c.x[i] - vLow) / (vHigh - vLow)));
        }
        std::vector<std::uint8_t> reference;
        paintDiscs(centres, colours, scene.lines.front().markerRadius, image.width, image.height,
                   reference);
        long long covered = 0;
        long long off = 0;
        for (std::size_t p = 0; p + 3 < reference.size(); p += 4) {
            if (reference[p + 3] == 0 && image.rgba[p + 3] == 0) {
                continue;
            }
            ++covered;
            int worst = 0;
            for (int k = 0; k < 4; ++k) {
                worst = std::max(worst, std::abs(int{reference[p + k]} - int{image.rgba[p + k]}));
            }
            off += worst > 32 ? 1 : 0;
        }
        const double share = static_cast<double>(off) / static_cast<double>(covered);
        CAPTURE(dense, covered, off, share);
        CHECK(covered > 10000);
        CHECK(share < (dense ? 0.03 : 0.01));
    }
}

TEST_CASE("values are coloured through the colour axis, whose bar is numbered right of the pane",
          "[points][figure]")
{
    const Cloud c = cloud(400, 41);
    Figure figure = scatterOf(c);
    std::vector<double> values = ramp(400, 10.0, 1.0); // 10 .. 409
    values[123] = std::nan("");
    figure.plot().setPointValues(0, values.data(), 400);
    FigureSettings settings = figure.settings();
    settings.colourLabel = "temperature";
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.colourAxis.has_value());
    const SceneAxis& axis = *scene.colourAxis;
    CHECK(axis.window.low == 10.0);
    CHECK(axis.window.high == 409.0);
    CHECK(axis.box.x > scene.area.x + scene.area.width);
    CHECK(axis.box.y == scene.area.y);
    CHECK(axis.box.height == scene.area.height);
    CHECK_FALSE(axis.ticks.values.empty());
    // The bar's ramp: a box between each two stops, filled from one to the next.
    const std::vector<Rgba> stops = *ramp("viridis");
    long long ramps = 0;
    for (const Mark& mark : scene.marks(Mark::Kind::Box)) {
        ramps += mark.fillTo.alpha > 0.0 ? 1 : 0;
    }
    CHECK(ramps == static_cast<long long>(stops.size()) - 1);
    // The name, turned to read down the side.
    bool named = false;
    for (const TextItem& text : scene.texts()) {
        named = named || (text.text == "temperature" && text.turn == 90.0);
    }
    CHECK(named);
    // Each point in its value's colour: the ends of the map at the ends of the
    // values, and the faint ink for the one with none.
    const DrawnLine& dots = scene.lines.front();
    REQUIRE(dots.markerColours.size() == dots.markers.size());
    const Chrome chrome = chromeFor(true, false);
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        const long long e = dots.markerElements[i];
        const Rgba expected =
            e == 123 ? chrome.faint : rampColor(stops, (values[e] - 10.0) / (409.0 - 10.0));
        CHECK(dots.markerColours[i].red == Approx(expected.red));
        CHECK(dots.markerColours[i].green == Approx(expected.green));
    }
    // A pane with no scatter coloured by values has no bar, and the plain gutter.
    Figure plain = scatterOf(c);
    const Scene without = plain.scene();
    CHECK_FALSE(without.colourAxis.has_value());
    CHECK(without.area.width > scene.area.width);
}

TEST_CASE("values past a chosen colour window are drawn at its ends", "[points][figure]")
{
    const Cloud c = cloud(200, 43);
    Figure figure = scatterOf(c);
    const std::vector<double> values = ramp(200, 0.0, 1.0);
    figure.plot().setPointValues(0, values.data(), 200);
    FigureSettings settings = figure.settings();
    settings.colourLow = 50.0;
    settings.colourHigh = 150.0;
    settings.colourReversed = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.colourAxis.has_value());
    CHECK(scene.colourAxis->window.low == 50.0);
    const std::vector<Rgba> stops = *ramp("viridis");
    const DrawnLine& dots = scene.lines.front();
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        const long long e = dots.markerElements[i];
        const double f = std::clamp((values[e] - 50.0) / 100.0, 0.0, 1.0);
        // Reversed: the map's last stop at the window's foot.
        const Rgba expected = rampColor(std::vector<Rgba>(stops.rbegin(), stops.rend()), f);
        CHECK(dots.markerColours[i].blue == Approx(expected.blue));
    }
}

TEST_CASE("a scatter's own colours beat its values, and draw no bar", "[points][figure]")
{
    const Cloud c = cloud(100, 47);
    Figure figure = scatterOf(c);
    const std::vector<double> values = ramp(100, 0.0, 1.0);
    std::vector<std::uint8_t> rgba(400);
    for (std::size_t i = 0; i < 100; ++i) {
        rgba[4 * i] = static_cast<std::uint8_t>(i);
        rgba[4 * i + 1] = 0;
        rgba[4 * i + 2] = 255;
        rgba[4 * i + 3] = 255;
    }
    figure.plot().setPointValues(0, values.data(), 100);
    figure.plot().setPointColours(0, rgba.data(), 100);
    const Scene scene = figure.scene();
    CHECK_FALSE(scene.colourAxis.has_value());
    const DrawnLine& dots = scene.lines.front();
    REQUIRE(dots.markerColours.size() == dots.markers.size());
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        CHECK(dots.markerColours[i].red == Approx(dots.markerElements[i] / 255.0));
        CHECK(dots.markerColours[i].blue == 1.0);
    }
}

TEST_CASE("the crosshair snaps to a scatter's point and reads its element and value",
          "[points][figure]")
{
    const Cloud c = cloud(300, 53);
    Figure figure = scatterOf(c);
    const std::vector<double> values = ramp(300, 0.5, 0.25);
    figure.plot().setPointValues(0, values.data(), 300);
    const Scene before = figure.scene();
    const DrawnLine& dots = before.lines.front();
    const std::size_t i = dots.markers.size() / 2;
    const Point at = dots.markers[i];
    figure.hover(at.x() + 1.0, at.y() - 1.0);
    const Scene scene = figure.scene();
    REQUIRE(scene.reading.valid);
    CHECK(scene.reading.line == 0);
    CHECK(scene.reading.element == dots.markerElements[i]);
    CHECK(scene.reading.x == c.x[static_cast<std::size_t>(dots.markerElements[i])]);
    CHECK(scene.reading.value == values[static_cast<std::size_t>(dots.markerElements[i])]);
    CHECK_FALSE(scene.reading.valueText.empty());
    CHECK(scene.reading.at.x() == Approx(at.x()));
    bool said = false;
    for (const TextItem& text : scene.texts()) {
        said = said || text.text.find("   c " + scene.reading.valueText) != std::string::npos;
    }
    CHECK(said);
}

TEST_CASE("a click selects the point under it, Shift adds or takes it out, nothing clears",
          "[points][figure]")
{
    Figure figure = scatterOf(cloud(500, 59));
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    const Point a = dots.markers[10];
    const Point b = dots.markers[200];
    const auto click = [&](Point p, Modifiers m = {}) {
        figure.press(p.x(), p.y(), Button::Left, m);
        figure.release(p.x(), p.y(), Button::Left, m);
    };
    click(a);
    CHECK(figure.selection(0) == std::vector<long long>{dots.markerElements[10]});
    const std::uint64_t version = figure.selectionVersion();
    Modifiers shift;
    shift.shift = true;
    click(b, shift);
    CHECK(figure.selectionCount(0) == 2);
    CHECK(figure.selectionVersion() > version);
    click(a, shift);
    CHECK(figure.selection(0) == std::vector<long long>{dots.markerElements[200]});
    click(b); // a plain click on a selected point: that point alone
    CHECK(figure.selectionCount(0) == 1);
    // A click on nothing -- a corner of the pane, far from the cloud.
    click(Point(scene.area.x + 2.0, scene.area.y + 2.0));
    CHECK(figure.selectionCount(0) == 0);
    // A drag is a pan, and selects nothing.
    figure.press(a.x(), a.y(), Button::Left, {});
    figure.move(a.x() + 30, a.y(), {});
    figure.release(a.x() + 30, a.y(), Button::Left, {});
    CHECK(figure.selectionCount(0) == 0);
}

TEST_CASE("a double click resets the view and keeps the selection", "[points][figure]")
{
    Figure figure = scatterOf(cloud(500, 61));
    const Point a = figure.scene().lines.front().markers[5];
    figure.press(a.x(), a.y(), Button::Left, {});
    figure.release(a.x(), a.y(), Button::Left, {});
    REQUIRE(figure.selectionCount(0) == 1);
    figure.wheel(400, 250, 480, {});
    const Scene scene = figure.scene();
    // The double click's first click falls on nothing and clears; the double
    // click puts back what was there.
    const Point empty(scene.area.x + 3.0, scene.area.y + 3.0);
    figure.press(empty.x(), empty.y(), Button::Left, {});
    figure.release(empty.x(), empty.y(), Button::Left, {});
    CHECK(figure.selectionCount(0) == 0);
    figure.doubleClick(empty.x(), empty.y(), Button::Left);
    CHECK(figure.selectionCount(0) == 1);
    CHECK_FALSE(figure.camera().zoomed());
}

TEST_CASE("Shift and a right drag zoom y alone and select nothing", "[points][figure]")
{
    Figure figure = scatterOf(cloud(500, 67));
    FigureSettings modifiers = figure.settings();
    modifiers.zoomModifiers = ZoomModifiers::Keycaps;
    figure.setSettings(modifiers);
    const Scene scene = figure.scene();
    const PaneRect& a = scene.area;
    Modifiers shift;
    shift.shift = true;
    const double x0 = a.x + a.width * 0.3;
    const double x1 = a.x + a.width * 0.6;
    const double y0 = a.y + a.height * 0.2;
    const double y1 = a.y + a.height * 0.5;
    figure.press(x0, y0, Button::Right, shift);
    figure.move(x1, y1, shift);
    CHECK(figure.scene().band.has_value());
    figure.release(x1, y1, Button::Right, shift);
    const Scene zoomed = figure.scene();
    CHECK(figure.selectionCount(0) == 0);
    REQUIRE(zoomed.x.low == scene.x.low);
    REQUIRE(zoomed.x.high == scene.x.high);
    REQUIRE(zoomed.y.high - zoomed.y.low < scene.y.high - scene.y.low);
    // A left click still selects the point under it.
    figure.resetView();
    const Scene home = figure.scene();
    REQUIRE_FALSE(home.lines.front().markers.empty());
    const Point marker = home.lines.front().markers.front();
    figure.press(marker.x(), marker.y(), Button::Left, {});
    figure.release(marker.x(), marker.y(), Button::Left, {});
    CHECK(figure.selectionCount(0) == 1);
}

TEST_CASE("unselected points go back, and the selected are drawn after them", "[points][figure]")
{
    Figure figure = scatterOf(cloud(1000, 71));
    const std::vector<long long> chosen{3, 500, 999};
    figure.setSelection(0, chosen);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    REQUIRE(dots.markerColours.size() == dots.markers.size());
    bool selectedSeen = false;
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        const bool selected =
            std::find(chosen.begin(), chosen.end(), dots.markerElements[i]) != chosen.end();
        CHECK((selected || !selectedSeen));
        selectedSeen = selectedSeen || selected;
        CHECK(dots.markerColours[i].alpha == Approx(selected ? 1.0 : 0.275));
    }
    CHECK(selectedSeen);
}

TEST_CASE("a host may keep points from being selected by gesture", "[points][figure]")
{
    Figure figure = scatterOf(cloud(200, 73));
    FigureSettings settings = figure.settings();
    settings.pointGestures = false;
    figure.setSettings(settings);
    const Point a = figure.scene().lines.front().markers[0];
    figure.press(a.x(), a.y(), Button::Left, {});
    figure.release(a.x(), a.y(), Button::Left, {});
    CHECK(figure.selectionCount(0) == 0);
    const std::vector<long long> chosen{1, 2};
    figure.setSelection(0, chosen); // and selects in its own way
    CHECK(figure.selectionCount(0) == 2);
}

TEST_CASE("a selection is kept by its line's number and follows it", "[points][figure]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0)});
    const int points = addCloud(figure, cloud(300, 79));
    const std::vector<long long> chosen{7, 8, 9};
    figure.setSelection(points, chosen);
    figure.removeLine(0);
    CHECK(figure.selection(points - 1) == chosen);
    CHECK(figure.selectionCount(points) == 0);
}

TEST_CASE("a scatter on an axis of its own, stacked or flipped is drawn in that window",
          "[points][figure]")
{
    Figure figure = figureOf({ramp(1000, 0.0, 1.0)}); // y from 0 to 999
    const Cloud c = cloud(500, 83, 400.0, 0.0);       // y from 0 to 1
    const int points = addCloud(figure, c);
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    // On the common axis the cloud is a flat smear along the foot.
    const Scene common = figure.scene();
    const DrawnLine& flat = drawnOf(common, points);
    double top = 1e9;
    for (const Point& p : flat.markers) {
        top = std::min(top, p.y());
    }
    CHECK(top > common.area.y + common.area.height * 0.9);
    // On an axis of its own it fills the pane, and is numbered beside it.
    LineSettings own;
    own.ownAxis = true;
    figure.setLineSettings(points, own);
    const Scene apart = figure.scene();
    const DrawnLine& tall = drawnOf(apart, points);
    CHECK(tall.own);
    CHECK(tall.numbered);
    CHECK(tall.y.high < 2.0);
    top = 1e9;
    for (const Point& p : tall.markers) {
        top = std::min(top, p.y());
    }
    CHECK(top < apart.area.y + apart.area.height * 0.4);
    REQUIRE(apart.sideAxes.size() == 1);
    CHECK(apart.sideAxes.front().line == points);
    // Stacked, in the lower of two bands.
    figure.setLineSettings(points, LineSettings{});
    settings.stacked = true;
    figure.setSettings(settings);
    const Scene bands = figure.scene();
    for (const Point& p : drawnOf(bands, points).markers) {
        CHECK(p.y() > bands.area.y + bands.area.height * 0.45);
    }
    // Flipped: x runs up the pane.
    settings.stacked = false;
    settings.flipped = true;
    figure.setSettings(settings);
    const Scene up = figure.scene();
    const DrawnLine& turned = drawnOf(up, points);
    REQUIRE_FALSE(turned.markers.empty());
    for (std::size_t i = 0; i < turned.markers.size(); ++i) {
        const auto e = static_cast<std::size_t>(turned.markerElements[i]);
        const double along = (c.x[e] - up.x.low) / (up.x.high - up.x.low);
        CHECK(turned.markers[i].y() ==
              Approx(up.area.y + (1.0 - along) * up.area.height).margin(1e-6));
    }
}

TEST_CASE("a logarithmic axis leaves out a scatter's points at or below zero", "[points][figure]")
{
    Cloud c = cloud(400, 89, 1.0, 1.0);
    c.x[0] = -3.0;
    c.y[1] = 0.0;
    Figure figure = scatterOf(c);
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    settings.yLog = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    CHECK_FALSE(markerOf(dots, 0).has_value());
    CHECK_FALSE(markerOf(dots, 1).has_value());
    CHECK(dots.markers.size() > 300);
    CHECK(scene.message.empty());
}

TEST_CASE("Alt and a drag move a scatter on its axis, as they move a line", "[points][figure]")
{
    Figure figure = figureOf({ramp(1000, 0.0, 1.0)});
    const int points = addCloud(figure, cloud(400, 97, 300.0, 300.0));
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    const Point at = drawnOf(figure.scene(), points).markers[0];
    CHECK(figure.lineAt(at.x(), at.y()) == points);
    Modifiers alt;
    alt.alt = true;
    figure.press(at.x(), at.y(), Button::Left, alt);
    figure.move(at.x(), at.y() + 40, alt);
    figure.release(at.x(), at.y() + 40, Button::Left, alt);
    CHECK(figure.lineSettings(points).shift != 0.0);
    CHECK(figure.lineSettings(0).shift == 0.0);
    CHECK(figure.selectionCount(points) == 0); // a drag selects nothing
}

TEST_CASE("a picture draws a scatter again at its own size", "[points][figure]")
{
    Figure figure = scatterOf(cloud(3000, 101));
    const Scene pane = figure.scene();
    SceneRequest request;
    request.picture = true;
    request.width = 1600;
    request.height = 1000;
    const Scene picture = figure.scene(request);
    const DrawnLine& dots = picture.lines.front();
    CHECK(picture.area.width > pane.area.width * 1.8);
    for (const Point& p : dots.markers) {
        CHECK(inside(p, picture.area, dots.markerRadius + 1.0));
    }
    CHECK(dots.markers.size() >= pane.lines.front().markers.size());
    // ...and the pane is as it was.
    const Scene again = figure.scene();
    CHECK(again.area.width == pane.area.width);
}

TEST_CASE("a line on the colour axis is drawn in its value's colour, and the bar is drawn for it",
          "[colour][figure]")
{
    Figure figure =
        figureOf({ramp(50, 0.0, 1.0), ramp(50, 1.0, 1.0), ramp(50, 2.0, 1.0), ramp(50, 3.0, 1.0)});
    const Scene plain = figure.scene();
    CHECK_FALSE(plain.colourAxis.has_value());
    const double values[] = {2.0, 8.0, std::nan("")};
    for (int line = 0; line < 3; ++line) {
        LineSettings own = figure.lineSettings(line);
        own.colourByValue = true;
        own.colourValue = values[line];
        figure.setLineSettings(line, own);
    }
    FigureSettings settings = figure.settings();
    settings.colourLabel = "parameter";
    settings.legend = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    // The bar is drawn for lines alone, over their values, and the one with
    // none takes no part in the window.
    REQUIRE(scene.colourAxis.has_value());
    CHECK(scene.colourAxis->window.low == 2.0);
    CHECK(scene.colourAxis->window.high == 8.0);
    CHECK(scene.colourAxis->label == "parameter");
    const std::vector<Rgba> stops = *ramp("viridis");
    const Chrome chrome = chromeFor(true, false);
    const auto same = [](const Rgba& a, const Rgba& b) {
        return a.red == Approx(b.red) && a.green == Approx(b.green) && a.blue == Approx(b.blue);
    };
    CHECK(same(drawnOf(scene, 0).colour, stops.front()));
    CHECK(same(drawnOf(scene, 1).colour, stops.back()));
    CHECK(same(drawnOf(scene, 2).colour, chrome.faint));
    // A line not on it keeps its series' colour, as it was drawn before.
    CHECK(same(drawnOf(scene, 3).colour, drawnOf(plain, 3).colour));
    // The legend says what each line was drawn in.
    REQUIRE(scene.legend.size() == 4);
    CHECK(same(scene.legend[1].colour, stops.back()));

    // A colour for what has no value; and a value moved moves the window.
    settings.colourMissing = Rgba::of(1.0, 0.0, 0.0, 1.0);
    figure.setSettings(settings);
    LineSettings moved = figure.lineSettings(1);
    moved.colourValue = 5.0;
    figure.setLineSettings(1, moved);
    const Scene again = figure.scene();
    CHECK(same(drawnOf(again, 2).colour, Rgba::of(1.0, 0.0, 0.0, 1.0)));
    CHECK(again.colourAxis->window.high == 5.0);

    // Both written in a view and read back.
    const std::string state = figure.state();
    CHECK(state.find("\"colourMissing\":\"#ff0000\"") != std::string::npos);
    CHECK(state.find("\"colourByValue\":true") != std::string::npos);
    Figure back =
        figureOf({ramp(50, 0.0, 1.0), ramp(50, 1.0, 1.0), ramp(50, 2.0, 1.0), ramp(50, 3.0, 1.0)});
    REQUIRE(back.restore(state));
    CHECK(back.settings().colourMissing.has_value());
    CHECK(back.lineSettings(1).colourByValue);
    CHECK(back.lineSettings(1).colourValue == 5.0);
    CHECK(std::isnan(back.lineSettings(2).colourValue));
}

TEST_CASE("a point with no value is drawn in colourMissing, and one with no alpha is not seen",
          "[colour][points][figure]")
{
    const Cloud c = cloud(200, 43);
    Figure figure = scatterOf(c);
    std::vector<double> values = ramp(200, 1.0, 1.0);
    values[7] = std::nan("");
    figure.plot().setPointValues(0, values.data(), 200);
    FigureSettings settings = figure.settings();
    settings.colourMissing = Rgba::of(0.0, 0.0, 0.0, 0.0);
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    bool seen = false;
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        if (dots.markerElements[i] == 7) {
            seen = true;
            CHECK(dots.markerColours[i].alpha == 0.0);
        }
        else {
            CHECK(dots.markerColours[i].alpha > 0.0);
        }
    }
    CHECK(seen);
}

TEST_CASE("rampColour gives a host the colour axis's colours", "[colour]")
{
    const std::vector<Rgba> stops = *ramp("inferno");
    const auto same = [](const Rgba& a, const Rgba& b) {
        return a.red == Approx(b.red) && a.green == Approx(b.green) && a.blue == Approx(b.blue);
    };
    CHECK(same(*rampColour("inferno", 0.0), stops.front()));
    CHECK(same(*rampColour("inferno", 1.0), stops.back()));
    CHECK(same(*rampColour("inferno", 0.3), rampColor(stops, 0.3)));
    CHECK(same(*rampColour("inferno", 0.0, true), stops.back()));
    CHECK(same(*rampColour("inferno", 2.0), stops.back()));
    CHECK_FALSE(rampColour("rainbow", 0.5).has_value());
    CHECK_FALSE(rampColour("inferno", std::nan("")).has_value());
}

TEST_CASE("a ramp can be colours of the host's own", "[points][figure]")
{
    const auto coloured = [](Figure& figure) {
        std::vector<double> values(100);
        std::iota(values.begin(), values.end(), 0.0);
        figure.plot().setPointValues(0, values.data(), 100);
    };
    Figure figure = scatterOf(cloud(100, 103));
    coloured(figure);
    const auto check = [](Figure& of, const std::vector<Rgba>& stops) {
        const Scene scene = of.scene();
        const DrawnLine& dots = scene.lines.front();
        REQUIRE(dots.markerColours.size() == dots.markers.size());
        for (std::size_t i = 0; i < dots.markers.size(); ++i) {
            const double at = static_cast<double>(dots.markerElements[i]) / 99.0;
            const Rgba expected = rampColor(stops, at);
            CHECK(dots.markerColours[i].red == Approx(expected.red));
            CHECK(dots.markerColours[i].blue == Approx(expected.blue));
        }
    };
    check(figure, *ramp("viridis"));
    const std::vector<Rgba> own{colourOf("#000000"), colourOf("#ff0000"), colourOf("#ffffff")};
    FigureSettings settings = figure.settings();
    settings.colourStops = own;
    figure.setSettings(settings);
    check(figure, own);
    const std::string state = figure.state();
    CHECK(state.find("colourStops") != std::string::npos);
    Figure other = scatterOf(cloud(100, 103));
    coloured(other);
    const std::string before = other.state();
    CHECK(before.find("colourStops") == std::string::npos);
    REQUIRE(other.restore(state));
    CHECK(other.settings().colourStops == own);
    settings.colourReversed = true;
    other.setSettings(settings);
    check(other, {own[2], own[1], own[0]});
    // A view that says nothing of it has none, whatever the figure had.
    REQUIRE(other.restore(before));
    CHECK(other.settings().colourStops.empty());
}

TEST_CASE("the colour axis is written in a view and read back, and the selection is not",
          "[points][figure]")
{
    Figure figure = scatterOf(cloud(100, 103));
    FigureSettings settings = figure.settings();
    settings.colourMap = "inferno";
    settings.colourLog = true;
    settings.colourLogBase = 2.0;
    settings.colourLow = 1.0;
    settings.colourHigh = 64.0;
    settings.colourLabel = "count";
    settings.colourBar = false;
    settings.colourReversed = true;
    settings.pointDrawing = PointDrawing::Image;
    settings.pointGestures = false;
    figure.setSettings(settings);
    const std::vector<long long> chosen{1, 2, 3};
    figure.setSelection(0, chosen);
    const std::string state = figure.state();
    Figure other = scatterOf(cloud(100, 103));
    REQUIRE(other.restore(state));
    const FigureSettings& read = other.settings();
    CHECK(read.colourMap == "inferno");
    CHECK(read.colourLog);
    CHECK(read.colourLogBase == 2.0);
    CHECK(read.colourLow == 1.0);
    CHECK(read.colourHigh == 64.0);
    CHECK(read.colourLabel == "count");
    CHECK_FALSE(read.colourBar);
    CHECK(read.colourReversed);
    CHECK(read.pointDrawing == PointDrawing::Image);
    CHECK_FALSE(read.pointGestures);
    CHECK(other.selectionCount(0) == 0);
    // The points selected are data, not a view; how a selection is shown is.
    CHECK(state.find("\"selection\"") == std::string::npos);
    CHECK(state.find("\"selectionStyle\":\"dim\"") != std::string::npos);
}

TEST_CASE("a pan of a scatter walks only what it uncovers", "[points][figure]")
{
    Figure figure = scatterOf(cloud(400000, 107));
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Image;
    figure.setSettings(settings);
    (void)figure.scene();
    // A zoom is a grid of its own, and walked whole...
    figure.wheel(400, 250, 240, {});
    const PointWalk start = figure.pointsWalked();
    const Scene before = figure.scene();
    const long long whole = figure.pointsWalked().nodes - start.nodes;
    // ...and the same frame again takes all it knew and walks its edges.
    const PointWalk again = figure.pointsWalked();
    figure.press(400, 250, Button::Left, {});
    figure.move(403, 250, {});
    figure.release(403, 250, Button::Left, {});
    const Scene panned = figure.scene();
    const long long pan = figure.pointsWalked().nodes - again.nodes;
    CAPTURE(whole, pan);
    CHECK(pan * 4 < std::max<long long>(whole, 1) + 1);
    // ...and draws what a frame walked whole draws: the same figure, with
    // nothing remembered, laid out at the same window.
    Figure fresh = scatterOf(cloud(400000, 107));
    fresh.setSettings(figure.settings());
    fresh.setViewRange(panned.x.low, panned.x.high, panned.y.low, panned.y.high);
    const Scene expected = fresh.scene();
    REQUIRE(panned.lines.front().image.has_value());
    REQUIRE(expected.lines.front().image.has_value());
    CHECK(panned.lines.front().image->rgba == expected.lines.front().image->rgba);
    (void)before;
}

// --- what a host asks of the view ----------------------------------------------

TEST_CASE("a view written without its lines leaves the lines as they were", "[figure][view]")
{
    const std::vector<double> a = walk(5000);
    Figure figure = figureOf({a, a});
    LineSettings own;
    own.ownAxis = true;
    own.axisLabel = "volts";
    figure.setLineSettings(1, own);
    FigureSettings settings = figure.settings();
    settings.title = "remembered";
    figure.setSettings(settings);
    const Scene first = figure.scene();
    figure.wheel(first.area.x + 100.0, first.area.y + 100.0, 240.0, {});
    const Scene zoomed = figure.scene();
    const std::string view = figure.state(false);
    REQUIRE(view.find("\"lines\"") == std::string::npos);
    REQUIRE(figure.state().find("\"lines\"") != std::string::npos);

    Figure other = figureOf({a, a});
    LineSettings coloured;
    coloured.colour = Rgba::of(1.0, 0.0, 0.0);
    other.setLineSettings(1, coloured);
    REQUIRE(other.restore(view));
    REQUIRE(other.settings().title == "remembered");
    REQUIRE(other.lineSettings(1).colour.has_value());
    REQUIRE_FALSE(other.lineSettings(1).ownAxis);
    const Scene restored = other.scene();
    REQUIRE(restored.x.low == zoomed.x.low);
    REQUIRE(restored.x.high == zoomed.x.high);
}

TEST_CASE("the zoom of each axis is what the gestures made it", "[figure][view]")
{
    Figure figure = figureOf({walk(5000)});
    const Scene first = figure.scene();
    REQUIRE(figure.zoom().x == 1.0);
    REQUIRE(figure.zoom().y == 1.0);
    figure.wheel(first.area.x + 100.0, first.area.y + 100.0, 240.0, Modifiers{true, false, false});
    REQUIRE(figure.zoom().x > 1.0);
    REQUIRE(figure.zoom().y == 1.0);
    figure.resetView();
    REQUIRE(figure.zoom().x == 1.0);
}

TEST_CASE("a window of x is set with y fitted to what the lines hold inside it", "[figure][view]")
{
    // y = x, so the y inside [100, 200] is [100, 200], padded as a fit pads.
    Figure figure = figureOf({ramp(1000, 0.0, 1.0)});
    // A line of its own axis is no part of the common y.
    figure.plot().addLine(ramp(1000, 1e6, 1.0).data(), 1000, "own");
    LineSettings own;
    own.ownAxis = true;
    figure.setLineSettings(1, own);
    (void)figure.scene();
    figure.setXView(100.0, 200.0);
    const Scene scene = figure.scene();
    REQUIRE(scene.x.low == Approx(100.0));
    REQUIRE(scene.x.high == Approx(200.0));
    const Span expected = padded(100.0, 200.0, false, 10.0);
    REQUIRE(scene.y.low == Approx(expected.low));
    REQUIRE(scene.y.high == Approx(expected.high));
    REQUIRE(figure.zoom().y > 1.0);

    SECTION("a scatter answers by what lies in the window, and nothing there keeps y")
    {
        Figure points;
        points.setSize(800.0, 500.0);
        std::vector<double> x;
        std::vector<double> y;
        for (int i = 0; i <= 100; ++i) {
            if (i > 10 && i < 90) {
                continue;
            }
            x.push_back(i);
            y.push_back(2.0 * i);
        }
        points.plot().addPoints(x.data(), y.data(), static_cast<long long>(x.size()), "points");
        (void)points.scene();
        points.setXView(0.0, 10.0);
        Scene fitted = points.scene();
        const Span twice = padded(0.0, 20.0, false, 10.0);
        REQUIRE(fitted.y.low == Approx(twice.low));
        REQUIRE(fitted.y.high == Approx(twice.high));
        points.setXView(40.0, 60.0);
        const Scene empty = points.scene();
        REQUIRE(empty.x.low == Approx(40.0));
        REQUIRE(empty.y.low == fitted.y.low);
        REQUIRE(empty.y.high == fitted.y.high);
    }
}

TEST_CASE("the value under a pixel and the pixel of a value undo each other", "[figure][view]")
{
    Figure figure = figureOf({ramp(1000, 1.0, 1.0), ramp(1000, 5000.0, 3.0)});
    LineSettings own;
    own.ownAxis = true;
    figure.setLineSettings(1, own);
    for (const bool log : {false, true}) {
        for (const bool flipped : {false, true}) {
            FigureSettings settings = figure.settings();
            settings.xLog = log;
            settings.yLog = log;
            settings.flipped = flipped;
            figure.setSettings(settings);
            const Scene scene = figure.scene();
            const PaneRect& a = scene.area;
            for (const Point pixel : {Point(a.x + 10.0, a.y + 20.0),
                                      Point(a.x + a.width * 0.7, a.y + a.height * 0.4)}) {
                INFO("log " << log << " flipped " << flipped);
                const std::optional<Point> value = figure.dataAt(pixel.x(), pixel.y());
                REQUIRE(value.has_value());
                const std::optional<Point> back = figure.pixelAt(value->x(), value->y());
                REQUIRE(back.has_value());
                REQUIRE(back->x() == Approx(pixel.x()));
                REQUIRE(back->y() == Approx(pixel.y()));
                // The own axis reads y in its own window, and x as every line does.
                const std::optional<Point> owned = figure.dataAt(pixel.x(), pixel.y(), 1);
                REQUIRE(owned.has_value());
                REQUIRE(owned->x() == Approx(value->x()));
                REQUIRE(owned->y() > 4000.0);
            }
            // The pane's top-left corner is the window's low x and high y, upright.
            if (!flipped) {
                const std::optional<Point> corner = figure.dataAt(a.x, a.y);
                REQUIRE(corner->x() == Approx(scene.x.low));
                REQUIRE(corner->y() == Approx(scene.y.high));
            }
        }
    }
    REQUIRE_FALSE(figure.dataAt(10.0, 10.0, 7).has_value());
    REQUIRE_FALSE(figure.pixelAt(-1.0, 5.0).has_value()); // a log x has no place for it
}

TEST_CASE("a wheel the figure does not take is left to the page", "[figure][view]")
{
    Figure figure = figureOf({walk(5000)});
    const Scene first = figure.scene();
    const double px = first.area.x + 200.0;
    const double py = first.area.y + 100.0;
    const Modifiers none{};
    const Modifiers shift{true, false, false};
    const Modifiers control{false, true, false};
    const Modifiers controlShift{true, true, false};
    REQUIRE(figure.takesWheel(none));

    FigureSettings settings = figure.settings();
    settings.wheelZoom = WheelZoom::Never;
    figure.setSettings(settings);
    REQUIRE_FALSE(figure.takesWheel(none));
    REQUIRE_FALSE(figure.takesWheel(control));
    figure.wheel(px, py, 240.0, control);
    REQUIRE(figure.zoom().x == 1.0);
    REQUIRE(figure.zoom().y == 1.0);

    settings.wheelZoom = WheelZoom::Control;
    figure.setSettings(settings);
    REQUIRE_FALSE(figure.takesWheel(none));
    REQUIRE_FALSE(figure.takesWheel(shift));
    REQUIRE(figure.takesWheel(control));
    figure.wheel(px, py, 240.0, none);
    REQUIRE(figure.zoom().x == 1.0);
    // Control lets the wheel in and is read no further: both axes, and x with
    // Shift.
    figure.wheel(px, py, 240.0, control);
    REQUIRE(figure.zoom().x > 1.0);
    REQUIRE(figure.zoom().y > 1.0);
    figure.resetView();
    figure.wheel(px, py, 240.0, controlShift);
    REQUIRE(figure.zoom().x > 1.0);
    REQUIRE(figure.zoom().y == 1.0);

    Figure again = figureOf({walk(5000)});
    REQUIRE(again.restore(figure.state()));
    REQUIRE(again.settings().wheelZoom == WheelZoom::Control);
}

TEST_CASE("a bare frame is the pane and its border, as large as the figure", "[figure][frame]")
{
    Figure figure = figureOf({walk(5000), ramp(5000, 1e6, 1.0)}, 300.0, 200.0);
    FigureSettings settings = figure.settings();
    settings.title = "a title";
    settings.xLabel = "x";
    settings.yLabel = "y";
    figure.setSettings(settings);
    LineSettings own;
    own.ownAxis = true;
    figure.setLineSettings(1, own);
    const Scene full = figure.scene();
    REQUIRE(full.area.x > 20.0);
    REQUIRE(!full.sideAxes.empty());
    REQUIRE(!full.texts().empty());

    settings.frame = FrameKind::Bare;
    figure.setSettings(settings);
    const Scene bare = figure.scene();
    const double rule = figure.style().ruleWidth;
    REQUIRE(bare.area.x == 0.0);
    REQUIRE(bare.area.y == 0.0);
    REQUIRE(bare.area.width == 300.0 - rule);
    REQUIRE(bare.area.height == 200.0 - rule);
    REQUIRE(bare.texts().empty());  // no title, numbers or names, and no legend asked for
    REQUIRE(bare.sideAxes.empty()); // the line's own axis is outside the pane
    REQUIRE(bare.lines.size() == 2);
    // The grid is in the pane, and keeps its setting.
    long long rules = 0;
    for (const Mark& mark : bare.under) {
        rules += mark.layer == Mark::Layer::Grid ? 1 : 0;
    }
    REQUIRE(rules > 0);

    Figure again = figureOf({walk(5000)});
    REQUIRE(again.restore(figure.state()));
    REQUIRE(again.settings().frame == FrameKind::Bare);
}

TEST_CASE("an axis left out takes its numbers, its name and its gutter with it", "[figure][frame]")
{
    for (const bool flipped : {false, true}) {
        INFO("flipped " << flipped);
        Figure figure = figureOf({walk(5000)});
        FigureSettings settings = figure.settings();
        settings.xLabel = "the x";
        settings.yLabel = "the y";
        settings.flipped = flipped;
        figure.setSettings(settings);
        const Scene both = figure.scene();
        const auto named = [](const Scene& scene, const std::string& name) {
            const std::vector<TextItem> texts = scene.texts();
            return std::any_of(texts.begin(), texts.end(),
                               [&](const TextItem& text) { return text.text == name; });
        };
        REQUIRE(named(both, "the x"));
        REQUIRE(named(both, "the y"));

        settings.xAxis = false;
        figure.setSettings(settings);
        const Scene noX = figure.scene();
        REQUIRE_FALSE(named(noX, "the x"));
        REQUIRE(named(noX, "the y"));
        // x is the foot upright and the left side flipped: that gutter is gone.
        if (flipped) {
            REQUIRE(noX.area.x < both.area.x);
        }
        else {
            REQUIRE(noX.area.height > both.area.height);
        }
        REQUIRE(noX.xAxis.ticks.values == both.xAxis.ticks.values); // still ruled at them

        settings.xAxis = true;
        settings.yAxis = false;
        figure.setSettings(settings);
        const Scene noY = figure.scene();
        REQUIRE(named(noY, "the x"));
        REQUIRE_FALSE(named(noY, "the y"));
        if (flipped) {
            REQUIRE(noY.area.height > both.area.height);
        }
        else {
            REQUIRE(noY.area.x < both.area.x);
        }
        // Every text left is x's: its numbers and its name.
        REQUIRE(noY.texts().size() < both.texts().size());
    }
}

TEST_CASE("without view gestures the pointer reads, selects and moves lines, and the view stays",
          "[figure][frame]")
{
    // Scatters, which read, are selected, and are moved and scaled as a line
    // is -- two, because a lone line's axis is the common one.
    Figure figure = figureOf({});
    addCloud(figure, cloud(2000, 5, 0.0, 0.0));
    addCloud(figure, cloud(2000, 6, 0.0, 0.0));
    FigureSettings settings = figure.settings();
    settings.viewGestures = false;
    figure.setSettings(settings);
    const Scene first = figure.scene();
    const PaneRect a = first.area;
    const std::array<double, 4> view = {first.x.low, first.x.high, first.y.low, first.y.high};
    const auto still = [&] {
        const Scene now = figure.scene();
        return now.x.low == view[0] && now.x.high == view[1] && now.y.low == view[2] &&
               now.y.high == view[3];
    };
    const double cx = a.x + a.width / 2.0;
    const double cy = a.y + a.height / 2.0;
    const Modifiers none{};
    const Modifiers shift{true, false, false};
    const Modifiers altControl{false, true, true};

    REQUIRE_FALSE(figure.takesWheel(none));
    figure.wheel(cx, cy, 360.0, none);
    figure.press(cx, cy, Button::Left, none);
    figure.move(cx + 80.0, cy + 30.0, none);
    figure.release(cx + 80.0, cy + 30.0, Button::Left, none);
    figure.press(cx - 100.0, cy - 60.0, Button::Right, none);
    figure.move(cx + 100.0, cy + 60.0, none);
    REQUIRE_FALSE(figure.scene().band.has_value());
    figure.release(cx + 100.0, cy + 60.0, Button::Right, none);
    figure.doubleClick(cx, cy, Button::Left);
    REQUIRE(still());

    // What is not the view's is the figure's still.
    figure.hover(cx, cy);
    REQUIRE(figure.scene().reading.valid);
    figure.press(cx - 100.0, cy - 60.0, Button::Right, shift);
    figure.move(cx + 100.0, cy + 60.0, shift);
    REQUIRE(figure.scene().band.has_value());
    figure.release(cx + 100.0, cy + 60.0, Button::Right, shift);
    REQUIRE(figure.selectionCount(0) + figure.selectionCount(1) > 0);
    REQUIRE(figure.takesWheel(altControl));
    const int under = figure.lineAt(cx, cy, 1e6);
    REQUIRE(under >= 0);
    figure.wheel(cx, cy, 240.0, altControl);
    REQUIRE(figure.lineSettings(under).scale != 1.0);
    REQUIRE(still());
}

TEST_CASE("the points a box holds are what a band with Shift selects, and none is selected",
          "[figure][points][gestures]")
{
    Figure figure = figureOf({});
    addCloud(figure, cloud(3000, 7));
    addCloud(figure, cloud(3000, 8));
    const Scene first = figure.scene();
    const PaneRect a = first.area;
    const Point from(a.x + a.width * 0.3, a.y + a.height * 0.35);
    const Point to(a.x + a.width * 0.6, a.y + a.height * 0.7);

    const std::vector<PointRef> held = figure.pointsIn(from.x(), from.y(), to.x(), to.y());
    REQUIRE(held.size() > 100);
    REQUIRE(figure.selectionCount(0) + figure.selectionCount(1) == 0);
    REQUIRE(std::is_sorted(held.begin(), held.end(), [](const PointRef& p, const PointRef& q) {
        return p.line < q.line || (p.line == q.line && p.element < q.element);
    }));
    // The same box the other way round holds the same points.
    REQUIRE(figure.pointsIn(to.x(), to.y(), from.x(), from.y()) == held);

    const Modifiers shift{true, false, false};
    figure.press(from.x(), from.y(), Button::Right, shift);
    figure.move(to.x(), to.y(), shift);
    figure.release(to.x(), to.y(), Button::Right, shift);
    std::vector<PointRef> selected;
    for (const int line : {0, 1}) {
        for (const long long element : figure.selection(line)) {
            selected.push_back(PointRef{line, element});
        }
    }
    REQUIRE(selected == held);
}

TEST_CASE("a band drawn with Shift and the left button selects, and the right one zooms",
          "[figure][points][gestures]")
{
    Figure figure = figureOf({});
    const Cloud c = cloud(3000, 9);
    addCloud(figure, c);
    FigureSettings settings = figure.settings();
    settings.bandButton = BandButton::Left;
    figure.setSettings(settings);
    const PaneRect a = figure.scene().area;
    const Point from(a.x + a.width * 0.3, a.y + a.height * 0.3);
    const Point to(a.x + a.width * 0.7, a.y + a.height * 0.7);
    const Modifiers none{};
    const Modifiers shift{true, false, false};
    const Modifiers shiftControl{true, true, false};

    figure.press(from.x(), from.y(), Button::Left, shift);
    figure.move(to.x(), to.y(), shift);
    REQUIRE(figure.scene().band.has_value());
    figure.release(to.x(), to.y(), Button::Left, shift);
    const long long banded = figure.selectionCount(0);
    REQUIRE(banded > 100);
    REQUIRE(figure.zoom().x == 1.0);

    // Shift and a left click, which a band begins as, adds or takes out the
    // point under it.
    const std::optional<Point> dot = figure.pixelAt(c.x[11], c.y[11]);
    REQUIRE(dot.has_value());
    const bool inside =
        dot->x() > from.x() && dot->x() < to.x() && dot->y() > from.y() && dot->y() < to.y();
    figure.press(dot->x(), dot->y(), Button::Left, shift);
    figure.release(dot->x(), dot->y(), Button::Left, shift);
    REQUIRE(figure.selectionCount(0) == banded + (inside ? -1 : 1));

    // With Control too, a band adds to what is selected.
    figure.clearSelection();
    figure.press(a.x + 2.0, a.y + 2.0, Button::Left, shiftControl);
    figure.move(a.x + a.width / 2.0, a.y + a.height - 2.0, shiftControl);
    figure.release(a.x + a.width / 2.0, a.y + a.height - 2.0, Button::Left, shiftControl);
    const long long left = figure.selectionCount(0);
    figure.press(a.x + a.width / 2.0, a.y + 2.0, Button::Left, shiftControl);
    figure.move(a.x + a.width - 2.0, a.y + a.height - 2.0, shiftControl);
    figure.release(a.x + a.width - 2.0, a.y + a.height - 2.0, Button::Left, shiftControl);
    REQUIRE(figure.selectionCount(0) > left);

    // The right button's band zooms, Shift or not, and a plain left drag pans.
    const long long kept = figure.selectionCount(0);
    figure.press(from.x(), from.y(), Button::Right, shift);
    figure.move(to.x(), to.y(), shift);
    figure.release(to.x(), to.y(), Button::Right, shift);
    REQUIRE(figure.zoom().x > 1.0);
    REQUIRE(figure.selectionCount(0) == kept);
    const double before = figure.scene().x.low;
    figure.press(from.x(), from.y(), Button::Left, none);
    figure.move(to.x(), from.y(), none);
    figure.release(to.x(), from.y(), Button::Left, none);
    REQUIRE(figure.scene().x.low < before);
}

TEST_CASE("with point clicks off a click is the host's and the band still selects",
          "[figure][points][gestures]")
{
    Figure figure = figureOf({});
    const Cloud c = cloud(3000, 10);
    addCloud(figure, c);
    FigureSettings settings = figure.settings();
    settings.pointClicks = false;
    figure.setSettings(settings);
    const PaneRect a = figure.scene().area;
    const std::optional<Point> dot = figure.pixelAt(c.x[5], c.y[5]);
    REQUIRE(dot.has_value());
    const Modifiers none{};
    const Modifiers shift{true, false, false};
    figure.press(dot->x(), dot->y(), Button::Left, none);
    figure.release(dot->x(), dot->y(), Button::Left, none);
    REQUIRE(figure.selectionCount(0) == 0);
    REQUIRE(figure.pointAt(dot->x(), dot->y(), 12.0, true).has_value()); // the host's to ask
    figure.press(a.x + 10.0, a.y + 10.0, Button::Right, shift);
    figure.move(a.x + a.width - 10.0, a.y + a.height - 10.0, shift);
    figure.release(a.x + a.width - 10.0, a.y + a.height - 10.0, Button::Right, shift);
    REQUIRE(figure.selectionCount(0) > 1000);
}

TEST_CASE("a double click on a point is the host's, and on nothing fits the view",
          "[figure][points][gestures]")
{
    Figure figure = figureOf({});
    const Cloud c = cloud(400, 12);
    addCloud(figure, c);
    FigureSettings settings = figure.settings();
    settings.doubleClick = DoubleClick::Empty;
    figure.setSettings(settings);
    (void)figure.scene();
    figure.setViewRange(0.3, 0.7, 0.3, 0.7);
    const PaneRect a = figure.scene().area;
    long long inside = -1;
    for (std::size_t i = 0; i < c.x.size() && inside < 0; ++i) {
        inside = c.x[i] > 0.4 && c.x[i] < 0.6 && c.y[i] > 0.4 && c.y[i] < 0.6
                     ? static_cast<long long>(i)
                     : -1;
    }
    REQUIRE(inside >= 0);
    const std::optional<Point> dot = figure.pixelAt(c.x[static_cast<std::size_t>(inside)],
                                                    c.y[static_cast<std::size_t>(inside)]);
    const Modifiers none{};
    figure.press(dot->x(), dot->y(), Button::Left, none);
    figure.release(dot->x(), dot->y(), Button::Left, none);
    REQUIRE(figure.selectionCount(0) == 1);
    figure.doubleClick(dot->x(), dot->y(), Button::Left);
    REQUIRE(figure.zoom().x > 1.0);         // the view stays
    REQUIRE(figure.selectionCount(0) == 1); // ...and so does what the first click chose

    // On nothing it fits, and puts back what its first click changed.
    const std::optional<Picked> empty = [&]() -> std::optional<Picked> {
        for (double x = a.x + 3.0; x < a.x + a.width; x += 7.0) {
            if (!figure.pointAt(x, a.y + 3.0, 12.0, true).has_value()) {
                return Picked{-1, -1, x, a.y + 3.0};
            }
        }
        return std::nullopt;
    }();
    REQUIRE(empty.has_value());
    figure.press(empty->x, empty->y, Button::Left, none);
    figure.release(empty->x, empty->y, Button::Left, none);
    REQUIRE(figure.selectionCount(0) == 0);
    figure.doubleClick(empty->x, empty->y, Button::Left);
    REQUIRE(figure.zoom().x == 1.0);
    REQUIRE(figure.selectionCount(0) == 1);
}

TEST_CASE("a line that is not pickable is drawn last and found by nothing", "[figure][points]")
{
    Figure figure = figureOf({});
    const Cloud c = cloud(2000, 21);
    addCloud(figure, c, "cloud");
    addCloud(figure, cloud(50, 22), "preview");
    LineSettings preview;
    preview.pickable = false;
    figure.setLineSettings(1, preview);
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const Scene first = figure.scene();
    REQUIRE(first.lines.size() == 2);
    REQUIRE(first.lines.back().line == 1); // drawn over the cloud...
    REQUIRE(first.legend.size() == 2);
    REQUIRE(first.legend.front().line == 0); // ...and named in the lines' order

    const PaneRect a = first.area;
    for (double x = a.x + 5.0; x < a.x + a.width; x += 23.0) {
        for (double y = a.y + 5.0; y < a.y + a.height; y += 23.0) {
            const std::optional<Picked> picked = figure.pointAt(x, y, 1e6);
            REQUIRE((picked.has_value() && picked->line == 0));
        }
    }
    for (const PointRef& held : figure.pointsIn(a.x, a.y, a.x + a.width, a.y + a.height)) {
        REQUIRE(held.line == 0);
    }
    const Modifiers shift{true, false, false};
    figure.press(a.x + 1.0, a.y + 1.0, Button::Right, shift);
    figure.move(a.x + a.width - 1.0, a.y + a.height - 1.0, shift);
    figure.release(a.x + a.width - 1.0, a.y + a.height - 1.0, Button::Right, shift);
    REQUIRE(figure.selectionCount(0) > 1000);
    REQUIRE(figure.selectionCount(1) == 0);
    figure.hover(a.x + a.width / 2.0, a.y + a.height / 2.0);
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    REQUIRE(read.reading.line == 0);

    // Alone, it is still not found: a band with Shift is a zoom then.
    LineSettings hidden;
    hidden.visible = false;
    figure.setLineSettings(0, hidden);
    figure.clearSelection();
    REQUIRE_FALSE(figure.pointAt(a.x + a.width / 2.0, a.y + a.height / 2.0, 1e6).has_value());
    figure.press(a.x + 100.0, a.y + 100.0, Button::Right, shift);
    figure.move(a.x + 300.0, a.y + 300.0, shift);
    figure.release(a.x + 300.0, a.y + 300.0, Button::Right, shift);
    REQUIRE(figure.zoom().x > 1.0);

    Figure again = figureOf({});
    addCloud(again, c);
    addCloud(again, cloud(50, 22));
    REQUIRE(again.restore(figure.state()));
    REQUIRE_FALSE(again.lineSettings(1).pickable);
}

TEST_CASE("a line's own markers say more than the figure's", "[figure]")
{
    Figure figure = figureOf({ramp(40, 0.0, 1.0), ramp(2, 10.0, 0.0)});
    const auto marked = [&] {
        const Scene scene = figure.scene();
        return std::pair{!drawnOf(scene, 0).markers.empty(), !drawnOf(scene, 1).markers.empty()};
    };
    REQUIRE(marked() == std::pair{false, false});
    LineSettings bound;
    bound.markers = true;
    figure.setLineSettings(1, bound);
    REQUIRE(marked() == std::pair{false, true});

    FigureSettings settings = figure.settings();
    settings.markers = true;
    figure.setSettings(settings);
    bound.markers = false;
    figure.setLineSettings(1, bound);
    REQUIRE(marked() == std::pair{true, false});
    bound.markers.reset();
    figure.setLineSettings(1, bound);
    REQUIRE(marked() == std::pair{true, true});

    bound.markers = false;
    figure.setLineSettings(1, bound);
    Figure again = figureOf({ramp(40, 0.0, 1.0), ramp(2, 10.0, 0.0)});
    REQUIRE(again.restore(figure.state()));
    REQUIRE(again.lineSettings(1).markers == std::optional<bool>(false));
    REQUIRE_FALSE(again.lineSettings(0).markers.has_value());
}

namespace {

double runLength(const std::vector<Point>& run)
{
    double length = 0.0;
    for (std::size_t i = 1; i < run.size(); ++i) {
        length += std::hypot(run[i].x() - run[i - 1].x(), run[i].y() - run[i - 1].y());
    }
    return length;
}

} // namespace

TEST_CASE("a line is as wide as it says, and dashed or dotted by length on the pane",
          "[figure][dash]")
{
    Figure figure = figureOf({ramp(50, 0.0, 1.0), ramp(50, 10.0, 1.0)});
    LineSettings heavy;
    heavy.width = 3.0;
    heavy.dash = Dash::Dashed;
    figure.setLineSettings(1, heavy);
    const FigureStyle& s = figure.style();
    const Scene scene = figure.scene();
    const DrawnLine& solid = drawnOf(scene, 0);
    const DrawnLine& dashed = drawnOf(scene, 1);
    REQUIRE(solid.width == s.lineWidth);
    REQUIRE(solid.runs.size() == 1);
    REQUIRE(dashed.width == 3.0);
    REQUIRE(dashed.runs.size() > 10);
    REQUIRE(dashed.values.size() == dashed.runs.size()); // cut alike
    double drawn = 0.0;
    for (std::size_t i = 0; i < dashed.runs.size(); ++i) {
        REQUIRE(dashed.values[i].size() == dashed.runs[i].size());
        const double length = runLength(dashed.runs[i]);
        REQUIRE(length <= s.dashLength + 1e-6);
        drawn += length;
    }
    const double whole = runLength(solid.runs.front());
    REQUIRE(drawn ==
            Approx(whole * s.dashLength / (s.dashLength + s.dashGap)).margin(s.dashLength));

    // Dotted: dots as long as the line is wide.
    heavy.dash = Dash::Dotted;
    figure.setLineSettings(1, heavy);
    const Scene dots = figure.scene();
    for (const std::vector<Point>& run : drawnOf(dots, 1).runs) {
        REQUIRE(runLength(run) <= 3.0 + 1e-6);
    }
    REQUIRE(drawnOf(dots, 1).runs.size() > drawnOf(scene, 1).runs.size());

    // Highlighted, it is doubled as a line of the style's width is.
    FigureSettings settings = figure.settings();
    settings.highlighted = 1;
    figure.setSettings(settings);
    REQUIRE(drawnOf(figure.scene(), 1).width == 6.0);

    Figure again = figureOf({ramp(50, 0.0, 1.0), ramp(50, 10.0, 1.0)});
    REQUIRE(again.restore(figure.state()));
    REQUIRE(again.lineSettings(1).width == 3.0);
    REQUIRE(again.lineSettings(1).dash == Dash::Dotted);
}

TEST_CASE("a line dashed in stretches is one line, solid where it is not, and reads as one",
          "[figure][dash]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0)});
    std::vector<std::uint8_t> flags(100, 0);
    for (std::size_t i = 60; i < 100; ++i) {
        flags[i] = 1; // what the model extrapolates
    }
    figure.plot().setLineDashed(0, flags.data(), 100);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    const DrawnLine& line = scene.lines.front();
    REQUIRE(line.runs.size() > 3);
    // The first run is the solid stretch, to element 60 and its first dash.
    const std::optional<Point> at60 = figure.pixelAt(60.0, 60.0);
    REQUIRE(at60.has_value());
    const std::vector<Point>& first = line.runs.front();
    REQUIRE(first.front().x() == Approx(scene.area.x).margin(1.0));
    // ...measured along the line, which climbs.
    const double toSixty = std::hypot(at60->x() - first.front().x(), at60->y() - first.front().y());
    REQUIRE(runLength(first) == Approx(toSixty + figure.style().dashLength).margin(1e-6));
    // Everything after it is dashes.
    for (std::size_t i = 1; i < line.runs.size(); ++i) {
        REQUIRE(runLength(line.runs[i]) <= figure.style().dashLength + 1e-6);
        REQUIRE(line.runs[i].front().x() > at60->x());
    }
    // One line, with one reading, in its dashes as in its solid stretch.
    figure.hover(at60->x() + 100.0, scene.area.y + 10.0);
    REQUIRE(figure.scene().reading.line == 0);

    // A dashed stretch on a line dotted says dotted; none puts it back whole.
    LineSettings dotted;
    dotted.dash = Dash::Dotted;
    figure.setLineSettings(0, dotted);
    const Scene dots = figure.scene();
    REQUIRE(runLength(dots.lines.front().runs.back()) <= figure.style().lineWidth + 1e-6);
    figure.setLineSettings(0, LineSettings{});
    figure.plot().setLineDashed(0, nullptr, 0);
    REQUIRE(figure.scene().lines.front().runs.size() == 1);
    REQUIRE_THROWS(figure.plot().setLineDashed(0, flags.data(), 99));
}

TEST_CASE("a dashed line's swatch is dashes, and a wide line's is as wide", "[figure][dash]")
{
    Figure figure = figureOf({ramp(50, 0.0, 1.0), ramp(50, 10.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const auto swatches = [&] {
        long long boxes = 0;
        double tallest = 0.0;
        const Scene scene = figure.scene();
        for (const Mark& mark : scene.over) {
            if (mark.kind == Mark::Kind::Box && mark.from.y() > scene.legendRect.y &&
                mark.to.y() < scene.legendRect.y + scene.legendRect.height &&
                mark.from.x() > scene.legendRect.x) {
                ++boxes;
                tallest = std::max(tallest, mark.to.y() - mark.from.y());
            }
        }
        return std::pair{boxes, tallest};
    };
    const auto [plain, plainHeight] = swatches();
    REQUIRE(plain == 2);
    REQUIRE(plainHeight == figure.style().accentWidth);
    LineSettings heavy;
    heavy.width = 5.0;
    heavy.dash = Dash::Dashed;
    figure.setLineSettings(1, heavy);
    const auto [cut, cutHeight] = swatches();
    REQUIRE(cut == 3);
    REQUIRE(cutHeight == 5.0);
}

TEST_CASE("a line can have no legend row, and the lines of a group share one", "[figure][legend]")
{
    Figure figure =
        figureOf({ramp(50, 0.0, 1.0), ramp(50, 5.0, 1.0), ramp(50, 9.0, 1.0), ramp(50, 2.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    REQUIRE(figure.scene().legend.size() == 4);
    LineSettings piece;
    piece.legendGroup = "model";
    figure.setLineSettings(1, piece);
    figure.setLineSettings(3, piece);
    LineSettings part;
    part.legend = false;
    figure.setLineSettings(2, part);
    const Scene scene = figure.scene();
    REQUIRE(scene.legend.size() == 2);
    REQUIRE(scene.legend[0].line == 0);
    REQUIRE(scene.legend[0].name == "line 0");
    REQUIRE(scene.legend[1].line == 1);
    REQUIRE(scene.legend[1].name == "model");
    REQUIRE(scene.lines.size() == 4); // drawn all the same
    const std::vector<TextItem> texts = scene.texts();
    REQUIRE(std::count_if(texts.begin(), texts.end(),
                          [](const TextItem& t) { return t.text == "model"; }) == 1);

    Figure again =
        figureOf({ramp(50, 0.0, 1.0), ramp(50, 5.0, 1.0), ramp(50, 9.0, 1.0), ramp(50, 2.0, 1.0)});
    REQUIRE(again.restore(figure.state()));
    REQUIRE(again.lineSettings(3).legendGroup == "model");
    REQUIRE_FALSE(again.lineSettings(2).legend);
}

namespace {

std::size_t laidOut(const Scene& scene)
{
    return static_cast<std::size_t>(
        std::count_if(scene.legend.begin(), scene.legend.end(),
                      [](const LegendEntry& entry) { return entry.textAt.x() > 0.0; }));
}

bool says(const Scene& scene, const std::string& text)
{
    const std::vector<TextItem> texts = scene.texts();
    return std::any_of(texts.begin(), texts.end(),
                       [&](const TextItem& item) { return item.text == text; });
}

} // namespace

TEST_CASE("a legend takes as many rows as fit, or a share of the pane's height, and counts the "
          "rest",
          "[figure][legend]")
{
    std::vector<std::vector<double>> lines;
    for (int i = 0; i < 60; ++i) {
        lines.push_back(ramp(20, i, 1.0));
    }
    Figure figure = figureOf(lines);
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const Scene twelve = figure.scene();
    REQUIRE(laidOut(twelve) == 12);
    REQUIRE(says(twelve, "+48 more"));

    FigureStyle style = figure.style();
    style.legendRows = 0;
    figure.setStyle(style);
    const Scene all = figure.scene();
    const std::size_t fit = laidOut(all);
    REQUIRE(fit > 12);
    REQUIRE(fit < 60);
    REQUIRE(says(all, "+" + std::to_string(60 - fit) + " more"));
    REQUIRE(all.legendRect.height <= all.area.height - 2.0 * style.gapM);

    style.legendHeight = 0.25;
    figure.setStyle(style);
    const Scene quarter = figure.scene();
    REQUIRE(laidOut(quarter) > 0);
    REQUIRE(laidOut(quarter) < fit);
    REQUIRE(quarter.legendRect.height <= quarter.area.height * 0.25);
    REQUIRE(says(quarter, "+" + std::to_string(60 - laidOut(quarter)) + " more"));

    // Lines enough for the room are all named, and nothing is counted.
    Figure few = figureOf({ramp(20, 0, 1), ramp(20, 1, 1), ramp(20, 2, 1)});
    few.setSettings(settings);
    style.legendHeight = 0.0;
    few.setStyle(style);
    REQUIRE(laidOut(few.scene()) == 3);
}

TEST_CASE("a legend may take more of the width, reach over the gutter, and keep a name's units",
          "[figure][legend]")
{
    Figure figure;
    const std::vector<double> values = ramp(20, 0.0, 1.0);
    const std::string name = "run_0001 of the long campaign of the early morning [m]";
    (void)figure.plot().addLine(values.data(), 20, name);
    (void)figure.plot().addLine(values.data(), 20, "run_0002 [m]");
    figure.setSize(400.0, 300.0);
    const Scene plain = figure.scene();
    REQUIRE(plain.legendRect.width <= plain.area.width * 0.5);
    REQUIRE_FALSE(says(plain, name));

    FigureStyle style = figure.style();
    style.legendWidth = 0.75;
    figure.setStyle(style);
    const Scene wider = figure.scene();
    REQUIRE(wider.legendRect.width > plain.legendRect.width);
    REQUIRE(wider.legendRect.width <= wider.area.width * 0.75);

    // Reaching, it takes a share of the figure and moves left over the
    // numbers, and no further than the figure's edge.
    style.legendWidth = 1.0;
    style.legendReach = true;
    figure.setStyle(style);
    const Scene reach = figure.scene();
    REQUIRE(reach.legendRect.width > reach.area.width);
    REQUIRE(reach.legendRect.x < reach.area.x);
    REQUIRE(reach.legendRect.x >= style.gapM);
    REQUIRE(reach.legendRect.x + reach.legendRect.width <=
            reach.area.x + reach.area.width - style.gapM + 1e-9);

    // Cut in the middle, a name keeps its last half, and with it units
    // shorter than that; the units are kept whole up to half the room only
    // when asked. A measure of ten pixels a code point makes the two differ
    // exactly: with a room of 2n code points the middle keeps n - 1 of the
    // end, and units of n are half the room.
    Figure fixed;
    fixed.setMeasure(TextMeasure{
        [](const std::string& text, TextRole) {
            return 10.0 * static_cast<double>(std::count_if(text.begin(), text.end(), [](char c) {
                       return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
                   }));
        },
        [](TextRole) { return 12.0; }});
    fixed.setSize(400.0, 300.0);
    FigureStyle units = fixed.style();
    const std::string probe(80, 'b');
    (void)fixed.plot().addLine(values.data(), 20, probe);
    const auto roomOf = [&] {
        const Scene scene = fixed.scene();
        return scene.legendRect.width - units.gapM * 2.0 - units.legendSwatch - units.gapS;
    };
    if (static_cast<long long>(std::floor(roomOf() / 10.0)) % 2 != 0) {
        units.legendSwatch += 10.0;
        fixed.setStyle(units);
    }
    const auto half = static_cast<std::size_t>(std::floor(roomOf() / 10.0)) / 2;
    const std::string tail = " [" + std::string(half - 3, 'u') + "]";
    fixed.plot().clear();
    (void)fixed.plot().addLine(values.data(), 20, std::string(80, 'b') + tail);
    const auto row = [&] {
        for (const TextItem& item : fixed.scene().texts()) {
            if (item.text.rfind("bbb", 0) == 0) {
                return item.text;
            }
        }
        return std::string();
    };
    const std::string middle = row();
    REQUIRE(middle.find("\xE2\x80\xA6") != std::string::npos);
    REQUIRE(middle.find(tail) == std::string::npos);
    units.legendUnits = true;
    fixed.setStyle(units);
    const std::string kept = row();
    REQUIRE(kept.find("\xE2\x80\xA6") != std::string::npos);
    REQUIRE(kept.size() > tail.size());
    REQUIRE(kept.substr(kept.size() - tail.size()) == tail);
    REQUIRE(says(figure.scene(), "run_0002 [m]"));
    // Units that would take more than half the room are cut with the rest.
    Figure longer;
    (void)longer.plot().addLine(values.data(), 20,
                                "a name [in units of measure far longer than the name itself]");
    longer.setSize(400.0, 300.0);
    longer.setStyle(units);
    const std::vector<TextItem> texts = longer.scene().texts();
    REQUIRE(std::any_of(texts.begin(), texts.end(), [](const TextItem& item) {
        return item.text.rfind("a name", 0) == 0 &&
               item.text.find("\xE2\x80\xA6") != std::string::npos &&
               item.text.find(" [in units") == std::string::npos;
    }));
}

TEST_CASE("a fit takes in what the host asks beside the lines, on every way to it", "[figure][fit]")
{
    Figure figure = figureOf({ramp(101, 0.0, 0.01)}); // 0 to 1 over 0 to 100
    const Scene data = figure.scene();
    REQUIRE(data.x.low == Approx(0.0));
    REQUIRE(data.x.high == Approx(100.0));
    REQUIRE(data.y.high < 1.2);

    FigureSettings settings = figure.settings();
    settings.fitYLow = -1.0;
    settings.fitYHigh = 2.0;
    settings.fitXHigh = 200.0;
    figure.setSettings(settings);
    const Scene bounds = figure.scene();
    REQUIRE(bounds.x.low == Approx(0.0));
    REQUIRE(bounds.x.high >= 200.0);
    REQUIRE(bounds.y.low <= -1.0);
    REQUIRE(bounds.y.high >= 2.0);

    // A zoom, and a double click back to the fit; and resetView alike.
    figure.wheel(bounds.area.x + 100.0, bounds.area.y + 100.0, 480.0, Modifiers{});
    REQUIRE(figure.scene().x.high < bounds.x.high);
    figure.doubleClick(bounds.area.x + 100.0, bounds.area.y + 100.0, Button::Left);
    REQUIRE(figure.scene().x.high == Approx(bounds.x.high));
    REQUIRE(figure.scene().y.low == Approx(bounds.y.low));

    // Saved as null where none, and read back so.
    const std::string state = figure.state();
    REQUIRE(state.find("\"fitXLow\":null") != std::string::npos);
    Figure again = figureOf({ramp(101, 0.0, 0.01)});
    REQUIRE(again.restore(state));
    REQUIRE(std::isnan(again.settings().fitXLow));
    REQUIRE(again.settings().fitXHigh == 200.0);
    REQUIRE(again.scene().y.low == Approx(bounds.y.low));

    // On a logarithmic y, a value it has no place for is none.
    settings.yLog = true;
    figure.setSettings(settings);
    const Scene log = figure.scene();
    REQUIRE(log.y.low > 0.0);
    REQUIRE(log.y.high >= 2.0);

    // None puts the data's fit back.
    settings = FigureSettings{};
    settings.legend = false;
    figure.setSettings(settings);
    REQUIRE(figure.scene().x.high == Approx(100.0));
}

TEST_CASE("a fit of y gives a figure with no line on the common axis an axis of its own",
          "[figure][fit]")
{
    Figure figure = figureOf({ramp(10, 0.0, 1.0)});
    LineSettings own;
    own.ownAxis = true;
    figure.setLineSettings(0, own);
    FigureSettings settings = figure.settings();
    settings.fitYLow = 10.0;
    settings.fitYHigh = 20.0;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.y.low <= 10.0);
    REQUIRE(scene.y.high >= 20.0);
    REQUIRE(scene.y.high < 25.0);
}

TEST_CASE("a line on an index axis of its own is drawn there, whatever the shared axes say",
          "[figure][index]")
{
    // Two runs of a study, each evenly spaced with its own start and step,
    // and of different lengths.
    Figure figure = figureOf({ramp(100, 0.0, 1.0), ramp(50, 0.0, 1.0)});
    Plot& plot = figure.plot();
    plot.setLineIndexAxis(0, 0.0, 0.5);  // 0 to 49.5
    plot.setLineIndexAxis(1, 10.0, 2.0); // 10 to 108
    REQUIRE(plot.xExtent(0).high == 49.5);
    REQUIRE(plot.xExtent(1).low == 10.0);
    REQUIRE(plot.xExtent(1).high == 108.0);
    REQUIRE(plot.drawAxis(1).start == 10.0);
    REQUIRE(plot.drawAxis(1).step == 2.0);
    const Scene scene = figure.scene();
    REQUIRE(scene.x.low == Approx(0.0));
    REQUIRE(scene.x.high == Approx(108.0));

    // The sample under x = 50 on the second run is its twentieth.
    const std::optional<Point> at = figure.pixelAt(50.0, 20.0, 1);
    REQUIRE(at.has_value());
    figure.hover(at->x(), at->y());
    const Reading reading = figure.scene().reading;
    REQUIRE(reading.line == 1);
    REQUIRE(reading.element == 20);
    REQUIRE(reading.x == 50.0);

    // A shared time base is the other lines', not these.
    std::vector<double> time(100);
    for (std::size_t i = 0; i < time.size(); ++i) {
        time[i] = 1000.0 + static_cast<double>(i);
    }
    plot.setTime(time.data(), 100);
    REQUIRE_FALSE(plot.hasTime(1));
    REQUIRE(plot.xExtent(1).high == 108.0);
    // ...until the line is put back on the shared axes.
    plot.setLineTime(1, nullptr, 0);
    REQUIRE(plot.hasTime(1));
    REQUIRE(plot.xExtent(1).low == 1000.0);
    plot.setTime(nullptr, 0);
    REQUIRE(plot.xExtent(1).high == 49.0);

    // On a logarithmic x, its own step says where the first positive is.
    plot.setLineIndexAxis(1, -1.0, 0.25);
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    figure.setSettings(settings);
    REQUIRE(plot.xPositiveMinimum(1) == 0.25);
    REQUIRE_FALSE(figure.scene().lines.empty());

    REQUIRE_THROWS(plot.setLineIndexAxis(1, 0.0, 0.0));
    REQUIRE_THROWS(plot.setLineIndexAxis(1, std::nan(""), 1.0));
}

TEST_CASE("a dense line on an index axis of its own is drawn in bars on its own grid",
          "[figure][index]")
{
    std::vector<double> values(200000);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(static_cast<double>(i) * 0.37) + static_cast<double>(i % 7);
    }
    Figure figure;
    figure.setSize(800.0, 400.0);
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()));
    figure.plot().setLineIndexAxis(0, 5.0, 0.001);
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.x.low == Approx(5.0));
    REQUIRE(scene.x.high == Approx(5.0 + 199999 * 0.001));
    REQUIRE_FALSE(scene.lines.front().bars.empty());
}

namespace {

/// The marks of the data layer, under the lines or over them, of one kind.
std::vector<Mark> dataMarks(const Scene& scene, Mark::Kind kind, bool underLines)
{
    std::vector<Mark> out;
    for (const Mark& mark : underLines ? scene.under : scene.over) {
        if (mark.layer == Mark::Layer::Data && mark.kind == kind) {
            out.push_back(mark);
        }
    }
    return out;
}

/// How far a set of segments reaches across the pane, and down it.
struct Reach
{
    double left = 1e300;
    double right = -1e300;
    double top = 1e300;
    double bottom = -1e300;
};

Reach reachOf(const std::vector<Mark>& segments)
{
    Reach out;
    for (const Mark& mark : segments) {
        for (const Point& at : {mark.from, mark.to}) {
            out.left = std::min(out.left, at.x());
            out.right = std::max(out.right, at.x());
            out.top = std::min(out.top, at.y());
            out.bottom = std::max(out.bottom, at.y());
        }
    }
    return out;
}

Reference ruleAt(Reference::Kind kind, double value)
{
    Reference reference;
    reference.kind = kind;
    reference.x0 = value;
    reference.y0 = value;
    return reference;
}

} // namespace

TEST_CASE("a rule runs across the whole pane at any zoom, and is no line", "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    Reference upper = ruleAt(Reference::Kind::YRule, 0.5);
    upper.label = "upper";
    figure.addReference(upper);

    const Scene whole = figure.scene();
    const PaneRect& a = whole.area;
    const std::vector<Mark> segments = dataMarks(whole, Mark::Kind::Segment, true);
    REQUIRE(segments.size() == 1);
    CHECK(segments.front().clipped);
    const Reach reach = reachOf(segments);
    CHECK(reach.left <= a.x);
    CHECK(reach.right >= a.x + a.width);
    CHECK(reach.top == Approx(reach.bottom));
    CHECK(reach.top == Approx(figure.pixelAt(0.0, 0.5)->y()));
    // No legend row, nothing the pointer finds, nothing the crosshair reads.
    CHECK(whole.legend.size() == 1);
    CHECK_FALSE(figure.pointAt(a.x + 2.0, reach.top).has_value());

    SECTION("a zoom anywhere leaves it across the pane")
    {
        figure.setViewRange(0.9, 0.95, 0.4, 0.6);
        const Scene zoomed = figure.scene();
        const Reach there = reachOf(dataMarks(zoomed, Mark::Kind::Segment, true));
        CHECK(there.left <= zoomed.area.x);
        CHECK(there.right >= zoomed.area.x + zoomed.area.width);
    }

    SECTION("its label stands at its right end, above it and inside the pane")
    {
        const std::vector<Mark> texts = dataMarks(whole, Mark::Kind::Text, true);
        REQUIRE(texts.size() == 1);
        CHECK(texts.front().text.text == "upper");
        CHECK(texts.front().text.at.x() < a.x + a.width);
        CHECK(texts.front().text.at.x() > a.x + a.width / 2.0);
        CHECK(texts.front().text.at.y() < reach.top);
        CHECK(texts.front().text.across == TextItem::Align::End);
    }

    SECTION("a rule out of the window is not drawn, nor its label")
    {
        figure.setViewRange(0.0, 1.0, 0.6, 0.9);
        const Scene away = figure.scene();
        CHECK(dataMarks(away, Mark::Kind::Segment, true).empty());
        CHECK(dataMarks(away, Mark::Kind::Text, true).empty());
    }
}

TEST_CASE("a dashed rule is cut by plotcore, in the pane's pixels", "[figure][reference][dash]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    Reference nominal = ruleAt(Reference::Kind::XRule, 0.5);
    nominal.dash = Dash::Dashed;
    figure.addReference(nominal);
    const Scene scene = figure.scene();
    const std::vector<Mark> dashes = dataMarks(scene, Mark::Kind::Segment, true);
    // The pane is about 440 pixels tall, a dash and a gap ten of them.
    CHECK(dashes.size() > 30);
    for (const Mark& dash : dashes) {
        CHECK(dash.from.x() == Approx(dash.to.x()));
        CHECK(std::abs(dash.to.y() - dash.from.y()) <= FigureStyle{}.dashLength + 1e-9);
    }
}

TEST_CASE("a rule on a logarithmic axis lands where the axis puts its value, and one it has "
          "no place for is not drawn",
          "[figure][reference][log]")
{
    Figure figure = figureOf({ramp(100, 1.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    settings.yLog = true;
    figure.setSettings(settings);
    figure.setViewRange(1.0, 100.0, 1.0, 100.0);
    figure.addReference(ruleAt(Reference::Kind::XRule, 10.0));
    const int below = figure.addReference(ruleAt(Reference::Kind::YRule, -1.0));
    const Scene scene = figure.scene();
    const std::vector<Mark> segments = dataMarks(scene, Mark::Kind::Segment, true);
    REQUIRE(segments.size() == 1);
    CHECK(segments.front().from.x() == Approx(scene.area.x + scene.area.width / 2.0).margin(1e-6));
    REQUIRE(figure.reference(below).has_value());
}

TEST_CASE("y = x is straight on two logarithmic axes and a curve on one", "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 1.0, 1.0)});
    Reference parity;
    parity.kind = Reference::Kind::Slope;
    parity.x0 = 1.0;
    parity.y0 = 1.0;
    parity.slope = 1.0;
    figure.addReference(parity);
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    settings.yLog = true;
    figure.setSettings(settings);
    figure.setViewRange(1.0, 100.0, 1.0, 100.0);
    const Scene both = figure.scene();
    const std::vector<Mark> straight = dataMarks(both, Mark::Kind::Segment, true);
    REQUIRE(straight.size() == 1);
    // Through every point of y = x the axes place.
    const Point from = straight.front().from;
    const Point to = straight.front().to;
    for (const double on : {2.0, 10.0, 50.0}) {
        const Point at = *figure.pixelAt(on, on);
        CHECK((at.y() - from.y()) * (to.x() - from.x()) ==
              Approx((to.y() - from.y()) * (at.x() - from.x())));
    }

    settings.yLog = false;
    figure.setSettings(settings);
    figure.setViewRange(1.0, 100.0, 0.0, 100.0);
    const std::vector<Mark> curve = dataMarks(figure.scene(), Mark::Kind::Segment, true);
    CHECK(curve.size() > 100);
}

TEST_CASE("a box open on one side has no edge there, and a fill inside the pane",
          "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    Reference bounds;
    bounds.kind = Reference::Kind::Box;
    bounds.x0 = -std::numeric_limits<double>::infinity();
    bounds.x1 = 0.5;
    bounds.y0 = 0.25;
    bounds.y1 = 0.75;
    bounds.fill = Rgba::of(0.5, 0.5, 0.5, 0.2);
    bounds.label = "bounds";
    figure.addReference(bounds);
    const Scene scene = figure.scene();
    CHECK(dataMarks(scene, Mark::Kind::Segment, true).size() == 3);
    const std::vector<Mark> fills = dataMarks(scene, Mark::Kind::Box, true);
    REQUIRE(fills.size() == 1);
    CHECK(fills.front().from.x() < scene.area.x);
    CHECK(fills.front().to.x() == Approx(figure.pixelAt(0.5, 0.5)->x()));
    const std::vector<Mark> texts = dataMarks(scene, Mark::Kind::Text, true);
    REQUIRE(texts.size() == 1);
    CHECK(texts.front().text.at.x() > scene.area.x);
    CHECK(texts.front().text.at.y() > fills.front().from.y());
}

TEST_CASE("a reference in the fit is taken in, and one over the lines is painted before the "
          "pane's edge",
          "[figure][reference][fit]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    Reference upper = ruleAt(Reference::Kind::YRule, 5.0);
    const int id = figure.addReference(upper);
    CHECK(figure.scene().y.high < 5.0);
    upper.inFit = true;
    upper.over = true;
    REQUIRE(figure.setReference(id, upper));
    figure.resetView();
    const Scene scene = figure.scene();
    CHECK(scene.y.high >= 5.0);
    REQUIRE_FALSE(scene.over.empty());
    CHECK(scene.over.front().layer == Mark::Layer::Data);
    CHECK(dataMarks(scene, Mark::Kind::Segment, true).empty());
}

TEST_CASE("text in the data's units moves with the data", "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    Reference note;
    note.kind = Reference::Kind::Text;
    note.x0 = 0.25;
    note.y0 = 0.5;
    note.label = "x1";
    note.across = TextItem::Align::Middle;
    figure.addReference(note);
    const Point first = dataMarks(figure.scene(), Mark::Kind::Text, true).front().text.at;
    CHECK(first.x() == Approx(figure.pixelAt(0.25, 0.5)->x()));
    figure.setViewRange(0.2, 0.3, 0.4, 0.6);
    const std::vector<Mark> moved = dataMarks(figure.scene(), Mark::Kind::Text, true);
    REQUIRE(moved.size() == 1);
    CHECK(moved.front().text.at.x() == Approx(figure.pixelAt(0.25, 0.5)->x()));
    CHECK(moved.front().text.across == TextItem::Align::Middle);
}

TEST_CASE("a flipped figure turns a rule with its axis", "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    figure.addReference(ruleAt(Reference::Kind::XRule, 0.5));
    FigureSettings settings = figure.settings();
    settings.flipped = true;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const Reach reach = reachOf(dataMarks(scene, Mark::Kind::Segment, true));
    CHECK(reach.top == Approx(reach.bottom));
    CHECK(reach.left <= scene.area.x);
    CHECK(reach.right >= scene.area.x + scene.area.width);
}

TEST_CASE("removing a reference leaves every other its number", "[figure][reference]")
{
    Figure figure = figureOf({ramp(100, 0.0, 0.01)});
    const int a = figure.addReference(ruleAt(Reference::Kind::XRule, 0.25));
    const int b = figure.addReference(ruleAt(Reference::Kind::XRule, 0.5));
    const int c = figure.addReference(ruleAt(Reference::Kind::XRule, 0.75));
    REQUIRE(figure.removeReference(b));
    CHECK_FALSE(figure.removeReference(b));
    CHECK(figure.referenceIds() == std::vector<int>{a, c});
    CHECK(figure.reference(c)->x0 == 0.75);
    CHECK(dataMarks(figure.scene(), Mark::Kind::Segment, true).size() == 2);
    // A view's state is the view, and a reference is data the host holds.
    CHECK(figure.state().find("0.75") == std::string::npos);
    figure.clearReferences();
    CHECK(figure.referenceIds().empty());
    CHECK(figure.addReference(Reference{}) > c);
}

TEST_CASE("an axis the host names is numbered and ruled at its values and nowhere else",
          "[figure][ticks]")
{
    Figure figure = figureOf({ramp(4, 0.0, 1.0)});
    FigureSettings settings = figure.settings();
    settings.grid = GridMode::Dense;
    figure.setSettings(settings);
    const Scene own = figure.scene();
    REQUIRE(own.xAxis.ticks.values.size() > 4);

    figure.setTicks(FigureAxis::X, {0.0, 1.0, 2.0, 3.0}, {"mass", "speed", "drag", "cost"});
    const Scene named = figure.scene();
    CHECK(named.xAxis.ticks.values == std::vector<double>{0.0, 1.0, 2.0, 3.0});
    REQUIRE(named.xAxis.ticks.texts.size() == 4);
    CHECK(named.xAxis.ticks.texts[2].text == "drag");
    CHECK(named.xAxis.grid.size() == 4);
    CHECK(named.xAxis.minor.empty());
    const std::vector<TextItem> texts = named.texts();
    CHECK(std::count_if(texts.begin(), texts.end(),
                        [](const TextItem& t) { return t.text == "cost"; }) == 1);
    // y is its own still.
    CHECK(named.yAxis.ticks.texts.size() == own.yAxis.ticks.texts.size());

    SECTION("a zoom numbers only what it shows")
    {
        figure.setViewRange(0.5, 2.5, 0.0, 3.0);
        const Scene zoomed = figure.scene();
        CHECK(zoomed.xAxis.ticks.values == std::vector<double>{1.0, 2.0});
    }

    SECTION("no values put the axis's own numbers back")
    {
        figure.setTicks(FigureAxis::X, {}, {});
        CHECK(figure.scene().xAxis.ticks.values == own.xAxis.ticks.values);
    }

    SECTION("a label is owed to every value")
    {
        CHECK_THROWS_AS(figure.setTicks(FigureAxis::Y, {1.0, 2.0}, {"one"}), std::invalid_argument);
        CHECK_THROWS_AS(figure.setTicks(FigureAxis::Y, {NAN}, {"nan"}), std::invalid_argument);
    }

    SECTION("with no grid there are no rules, and the numbers stay")
    {
        settings.grid = GridMode::None;
        figure.setSettings(settings);
        const Scene bare = figure.scene();
        CHECK(bare.xAxis.grid.empty());
        CHECK(bare.xAxis.ticks.values.size() == 4);
    }
}

TEST_CASE("a selection marked rather than dimmed takes nothing from the cloud and squares what "
          "it holds",
          "[points][selection]")
{
    Figure figure = scatterOf(cloud(1000, 71));
    const std::vector<long long> chosen{3, 500, 999};
    figure.setSelection(0, chosen);
    FigureSettings settings = figure.settings();
    settings.selectionStyle = SelectionStyle::Mark;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    // Nothing is dimmed: every point at the scatter's own strength.
    for (std::size_t i = 0; i < dots.markers.size(); ++i) {
        const double alpha =
            dots.markerColours.empty() ? dots.colour.alpha : dots.markerColours[i].alpha;
        CHECK(alpha == Approx(1.0));
    }
    // A square round each selected point drawn, centred on it, over the lines.
    const std::vector<Mark> squares = dataMarks(scene, Mark::Kind::Box, false);
    REQUIRE(squares.size() == chosen.size());
    for (const long long element : chosen) {
        const auto it = std::find(dots.markerElements.begin(), dots.markerElements.end(),
                                  static_cast<std::uint32_t>(element));
        REQUIRE(it != dots.markerElements.end());
        const Point at = dots.markers[static_cast<std::size_t>(it - dots.markerElements.begin())];
        CHECK(std::count_if(squares.begin(), squares.end(), [&](const Mark& m) {
                  return std::abs((m.from.x() + m.to.x()) / 2.0 - at.x()) < 1e-9 &&
                         std::abs((m.from.y() + m.to.y()) / 2.0 - at.y()) < 1e-9 &&
                         m.to.x() - m.from.x() > 2.0 * dots.markerRadius && m.fill.alpha == 0.0;
              }) == 1);
    }
    // Dimmed as ever, there are none.
    settings.selectionStyle = SelectionStyle::Dim;
    figure.setSettings(settings);
    CHECK(dataMarks(figure.scene(), Mark::Kind::Box, false).empty());
    // A selected crowd is a field of squares, not one a point: never more
    // than the pane holds side by side.
    std::vector<long long> all(1000);
    std::iota(all.begin(), all.end(), 0);
    figure.setSelection(0, all);
    settings.selectionStyle = SelectionStyle::Mark;
    figure.setSettings(settings);
    const Scene crowd = figure.scene();
    const std::size_t many = dataMarks(crowd, Mark::Kind::Box, false).size();
    CHECK(many > 10);
    CHECK(many < crowd.lines.front().markers.size());
}

TEST_CASE("a focus rings its element over everything and neither dims nor selects",
          "[points][selection]")
{
    Figure figure = scatterOf(cloud(1000, 71));
    const Cloud c = cloud(1000, 71);
    const std::vector<double> wave{0.2, 0.9, 0.4, 0.6, 0.3};
    (void)figure.plot().addLine(wave.data(), static_cast<long long>(wave.size()), "wave");
    FigureSettings settings = figure.settings();
    settings.focusLine = 0;
    settings.focusElement = 500;
    figure.setSettings(settings);
    Scene scene = figure.scene();
    std::vector<Mark> rings = dataMarks(scene, Mark::Kind::Circle, false);
    REQUIRE(rings.size() == 1);
    const std::optional<Point> at = figure.pixelAt(c.x[500], c.y[500]);
    REQUIRE(at.has_value());
    CHECK(rings.front().from.x() == Approx(at->x()));
    CHECK(rings.front().from.y() == Approx(at->y()));
    CHECK(rings.front().radius > scene.lines.front().markerRadius);
    CHECK(figure.selectionCount(0) == 0);
    for (const Rgba& colour : scene.lines.front().markerColours) {
        CHECK(colour.alpha == Approx(1.0));
    }
    // On a line it rings the element's sample.
    settings.focusLine = 1;
    settings.focusElement = 1;
    figure.setSettings(settings);
    rings = dataMarks(figure.scene(), Mark::Kind::Circle, false);
    REQUIRE(rings.size() == 1);
    const std::optional<Point> sample = figure.pixelAt(1.0, 0.9);
    REQUIRE(sample.has_value());
    CHECK(rings.front().from.x() == Approx(sample->x()));
    CHECK(rings.front().from.y() == Approx(sample->y()));
    // An element the line does not have, or a line taken away, rings nothing.
    settings.focusElement = 5;
    figure.setSettings(settings);
    CHECK(dataMarks(figure.scene(), Mark::Kind::Circle, false).empty());
    settings.focusElement = 1;
    figure.setSettings(settings);
    figure.removeLine(1);
    CHECK(figure.settings().focusLine == -1);
    CHECK(dataMarks(figure.scene(), Mark::Kind::Circle, false).empty());
}

TEST_CASE("an emphasised line is drawn last, wide and whole, and dims nothing else",
          "[figure][highlight]")
{
    Figure figure = figureOf({{0.0, 1.0, 0.0, 1.0}, {1.0, 0.0, 1.0, 0.0}, {0.5, 0.5, 0.5, 0.5}});
    const Scene before = figure.scene();
    REQUIRE(before.lines.size() == 3);
    LineSettings own = figure.lineSettings(0);
    own.emphasised = true;
    figure.setLineSettings(0, own);
    const Scene after = figure.scene();
    REQUIRE(after.lines.size() == 3);
    CHECK(after.lines.back().line == 0);
    CHECK(after.lines.back().width == Approx(figure.style().accentWidth));
    CHECK(after.lines.back().colour.alpha == Approx(1.0));
    for (std::size_t k = 0; k < 2; ++k) {
        const DrawnLine& other = after.lines[k];
        const auto was = std::find_if(before.lines.begin(), before.lines.end(),
                                      [&](const DrawnLine& l) { return l.line == other.line; });
        REQUIRE(was != before.lines.end());
        CHECK(other.width == Approx(was->width));
        CHECK(other.colour.alpha == Approx(was->colour.alpha));
    }
    // The legend keeps the lines' order.
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    const Scene listed = figure.scene();
    REQUIRE(listed.legend.size() == 3);
    CHECK(listed.legend.front().line == 0);
}

TEST_CASE("a front line is drawn last at its own width, and a held line is not folded again",
          "[figure][highlight]")
{
    Figure figure = figureOf({{0.0, 1.0, 0.0, 1.0}, {1.0, 0.0, 1.0, 0.0}});
    const Scene before = figure.scene();
    REQUIRE(before.lines.size() == 2);
    const double width = before.lines.front().width;
    const std::uint64_t stamp1 = before.lines.back().stamp;
    REQUIRE(stamp1 != 0);

    LineSettings own = figure.lineSettings(0);
    own.front = true;
    own.casing = Rgba::of(1.0, 1.0, 1.0);
    own.casingWidth = 0.75;
    figure.setLineSettings(0, own);
    const Scene after = figure.scene();
    REQUIRE(after.lines.size() == 3);
    CHECK(after.lines.back().line == 0);
    CHECK_FALSE(after.lines.back().casing);
    CHECK(after.lines.back().width == Approx(width));
    CHECK(after.lines[after.lines.size() - 2].casing);
    const auto held = std::find_if(after.lines.begin(), after.lines.end(),
                                   [](const DrawnLine& line) { return line.line == 1; });
    REQUIRE(held != after.lines.end());
    CHECK(held->stamp == stamp1);
    CHECK(held->triangles == before.lines.back().triangles);

    own.front = false;
    own.casingWidth = 0.0;
    figure.setLineSettings(0, own);
    const Scene again = figure.scene();
    REQUIRE(again.lines.size() == 2);
    CHECK(again.lines.front().line == 0);
    CHECK(again.lines.back().line == 1);
}

TEST_CASE("highlighting or adding a line folds only the lines that changed", "[figure][generation]")
{
    const std::vector<double> first = walk(40000);
    const std::vector<double> second = walk(40000, 13);
    Plot plot;
    plot.addLine(first.data(), static_cast<long long>(first.size()), "line 0");
    plot.addLine(second.data(), static_cast<long long>(second.size()), "line 1");
    CountingSource source(plot);
    source.tell = true;
    Figure figure = figureOver(source);
    (void)figure.scene();
    REQUIRE(source.draws == 2);

    LineSettings own = figure.lineSettings(0);
    own.front = true;
    own.casing = Rgba::of(1.0, 1.0, 1.0);
    own.casingWidth = 0.75;
    figure.setLineSettings(0, own);
    source.drawn.clear();
    (void)figure.scene();
    CHECK(source.drawn == std::vector<int>{0});

    const std::vector<double> third = walk(1000, 7);
    plot.addLine(third.data(), static_cast<long long>(third.size()), "line 2");
    source.drawn.clear();
    (void)figure.scene();
    CHECK(std::find(source.drawn.begin(), source.drawn.end(), 2) != source.drawn.end());
}

TEST_CASE("a focus on a line held coarser than its elements and with no reader rings nothing",
          "[figure][selection]")
{
    Plot plot;
    plot.setBudgetBytes(1 << 20);
    std::vector<double> line(1000000);
    for (std::size_t i = 0; i < line.size(); ++i) {
        line[i] = std::sin(static_cast<double>(i) * 1e-3);
    }
    const int index = plot.addLine(line.data(), static_cast<long long>(line.size()), "long");
    CHECK_FALSE(plot.sampleAt(index, 1234).has_value());
    plot.setLineReader(index, [&](long long first, long long count, double* out) {
        std::copy_n(line.begin() + first, count, out);
        return true;
    });
    const std::optional<Point> read = plot.sampleAt(index, 1234);
    REQUIRE(read.has_value());
    CHECK(read->x() == Approx(1234.0));
    CHECK(read->y() == Approx(line[1234]));
}

TEST_CASE("a scatter's marker reaches the host, and its swatch is that marker", "[points][marker]")
{
    Figure figure = scatterOf(cloud(500, 81));
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    LineSettings own = figure.lineSettings(0);
    own.marker = MarkerShape::Diamond;
    own.markerFilled = false;
    own.markerSize = 10.0;
    figure.setLineSettings(0, own);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    CHECK(dots.markerShape == MarkerShape::Diamond);
    CHECK_FALSE(dots.markerFilled);
    CHECK(dots.markerRadius == Approx(5.0));
    CHECK(dots.markerEdge == Approx(markerEdgeFor(5.0, figure.style().accentWidth)));
    REQUIRE(scene.legend.size() == 1);
    CHECK(scene.legend.front().marker == MarkerShape::Diamond);
    CHECK_FALSE(scene.legend.front().markerFilled);
    const auto swatch = std::find_if(scene.over.begin(), scene.over.end(),
                                     [](const Mark& m) { return m.kind == Mark::Kind::Marker; });
    REQUIRE(swatch != scene.over.end());
    CHECK(swatch->shape == MarkerShape::Diamond);
    CHECK(swatch->fill.alpha == 0.0);
    CHECK(swatch->stroke.alpha > 0.0);
    CHECK(swatch->width > 0.0);
    // Its size is the legend's, whatever the markers' is.
    CHECK(swatch->radius == Approx((figure.style().markerSize + figure.style().accentWidth) / 2.0));

    // A filled circle's swatch is the dot it always was.
    figure.setLineSettings(0, LineSettings{});
    const Scene plain = figure.scene();
    CHECK(std::none_of(plain.over.begin(), plain.over.end(),
                       [](const Mark& m) { return m.kind == Mark::Kind::Marker; }));
}

TEST_CASE("a scatter coloured by value has its swatch in ink, its shape saying what it is",
          "[points][marker]")
{
    const Cloud c = cloud(500, 82);
    Figure figure = scatterOf(c);
    FigureSettings settings = figure.settings();
    settings.legend = true;
    figure.setSettings(settings);
    figure.plot().setPointValues(0, c.x.data(), static_cast<long long>(c.x.size()));
    const Scene scene = figure.scene();
    REQUIRE(scene.legend.size() == 1);
    const Rgba ink = scene.chrome.ink;
    CHECK(scene.legend.front().colour.red == ink.red);
    CHECK(scene.legend.front().colour.green == ink.green);
    CHECK(scene.legend.front().colour.blue == ink.blue);
}

TEST_CASE("a dense scatter keeps its shape when it is drawn as an image", "[points][marker]")
{
    const Cloud c = cloud(3000, 83);
    Figure figure = scatterOf(c);
    LineSettings own = figure.lineSettings(0);
    own.marker = MarkerShape::Cross;
    figure.setLineSettings(0, own);
    const Scene marked = figure.scene();
    const DrawnLine& dots = marked.lines.front();
    REQUIRE_FALSE(dots.markers.empty());
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Image;
    figure.setSettings(settings);
    const Scene pictured = figure.scene();
    REQUIRE(pictured.lines.front().image.has_value());
    const PaneImage& image = *pictured.lines.front().image;
    // The markers painted by hand where the scene put them are the image.
    std::vector<Point> centres;
    for (const Point& at : dots.markers) {
        centres.emplace_back(at.x() - image.at.x, at.y() - image.at.y);
    }
    std::vector<std::uint8_t> reference;
    const Marker marker{dots.markerShape, dots.markerFilled, dots.markerRadius, dots.markerEdge};
    paintMarkers(centres, std::vector<Rgba>{dots.colour}, marker, image.width, image.height,
                 reference);
    long long covered = 0;
    long long off = 0;
    for (std::size_t p = 3; p < reference.size(); p += 4) {
        if (reference[p] == 0 && image.rgba[p] == 0) {
            continue;
        }
        ++covered;
        off += std::abs(int{reference[p]} - int{image.rgba[p]}) > 32 ? 1 : 0;
    }
    CAPTURE(covered, off);
    CHECK(covered > 5000);
    CHECK(off == 0);
}

namespace {

/// The labels a scene drew beside points, as text marks of the data layer.
std::vector<Mark> pointLabelsOf(const Scene& scene)
{
    std::vector<Mark> out;
    for (const Mark& mark : scene.over) {
        if (mark.layer == Mark::Layer::Data && mark.kind == Mark::Kind::Text &&
            mark.text.role == TextRole::Note) {
            out.push_back(mark);
        }
    }
    return out;
}

/// A measure of six pixels a character and lines ten high, so a test knows
/// how wide each label is.
TextMeasure evenMeasure()
{
    return TextMeasure{
        [](const std::string& text, TextRole) { return 6.0 * static_cast<double>(text.size()); },
        [](TextRole) { return 10.0; }};
}

} // namespace

TEST_CASE("a low plot's numbers are as close as its digits are tall, and no closer", "[axes]")
{
    std::vector<double> values(500);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = 9.0 + 21.5 * static_cast<double>(i) / 499.0;
    }
    Figure figure;
    (void)figure.plot().addLine(values.data(), values.size(), "altitude");
    const auto apart = [&](double digit, double height) {
        TextMeasure measure = evenMeasure();
        measure.digits = [digit](TextRole) { return digit; };
        figure.setMeasure(measure);
        figure.setSize(800.0, height);
        const Scene scene = figure.scene();
        std::vector<double> ys;
        for (const TextItem& item : scene.texts()) {
            if (item.role == TextRole::Tick && item.at.x() < scene.area.x) {
                ys.push_back(item.at.y());
            }
        }
        std::sort(ys.begin(), ys.end());
        double least = 1e9;
        for (std::size_t i = 1; i < ys.size(); ++i) {
            least = std::min(least, ys[i] - ys[i - 1]);
        }
        INFO(digit << " px digits, " << height << " px high: " << ys.size() << " numbers");
        // Half a pixel at each: they are where pixels are.
        CHECK(least >= digit * 1.25 - 1.0);
        return ys.size();
    };
    CHECK(apart(8.0, 84.0) >= 4);
    CHECK(apart(4.0, 60.0) > apart(8.0, 60.0));
    CHECK(apart(16.0, 84.0) < apart(8.0, 84.0));
    // With room for all there are as many whatever they are like.
    CHECK(apart(4.0, 600.0) == apart(16.0, 600.0));
}

TEST_CASE("a scatter's labels are drawn beside its points, and move with them", "[points][labels]")
{
    // Nine points far apart: every one labelled.
    Figure figure;
    const std::vector<double> x{0, 1, 2, 0, 1, 2, 0, 1, 2};
    const std::vector<double> y{0, 0, 0, 1, 1, 1, 2, 2, 2};
    (void)figure.plot().addPoints(x.data(), y.data(), 9, "runs");
    figure.setSize(800.0, 500.0);
    figure.setMeasure(evenMeasure());
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    std::vector<std::string> names;
    for (int i = 0; i < 9; ++i) {
        names.push_back("run " + std::to_string(i));
    }
    names[4].clear(); // a point with no label
    figure.plot().setPointLabels(0, names);
    const Scene scene = figure.scene();
    const DrawnLine& dots = scene.lines.front();
    const std::vector<Mark> labels = pointLabelsOf(scene);
    REQUIRE(labels.size() == 8);
    for (const Mark& label : labels) {
        const auto it = std::find_if(dots.markers.begin(), dots.markers.end(), [&](const Point& p) {
            return std::abs(p.y() - label.from.y()) < 1e-9 && label.from.x() > p.x() &&
                   label.from.x() < p.x() + dots.markerRadius + figure.style().gapXS + 1e-9;
        });
        CHECK(it != dots.markers.end());
        CHECK(label.clipped);
        CHECK(label.text.text.rfind("run ", 0) == 0);
    }
    // A pan moves them with their points.
    figure.setViewRange(-1.0, 2.5, -0.5, 2.5);
    const Scene moved = figure.scene();
    const std::vector<Mark> panned = pointLabelsOf(moved);
    const DrawnLine& still = moved.lines.front();
    long long shown = 0;
    for (std::size_t k = 0; k < still.markers.size(); ++k) {
        const Point& p = still.markers[k];
        shown += still.markerElements[k] != 4 && p.x() >= moved.area.x &&
                         p.x() <= moved.area.x + moved.area.width
                     ? 1
                     : 0;
    }
    CHECK(shown >= 4);
    CHECK(static_cast<long long>(panned.size()) == shown);
    CHECK(panned.front().from.x() != labels.front().from.x());
    // Off, there are none; cleared, none either.
    settings.pointLabels = false;
    figure.setSettings(settings);
    CHECK(pointLabelsOf(figure.scene()).empty());
    settings.pointLabels = true;
    figure.setSettings(settings);
    figure.plot().setPointLabels(0, {});
    CHECK(pointLabelsOf(figure.scene()).empty());
    CHECK_THROWS_AS(figure.plot().setPointLabels(0, {"one"}), std::invalid_argument);
}

TEST_CASE("labels that would overlap one drawn before them are left out, the top point's kept",
          "[points][labels]")
{
    const Cloud c = cloud(20000, 91);
    Figure figure = scatterOf(c);
    figure.setMeasure(evenMeasure());
    std::vector<std::string> names;
    for (std::size_t i = 0; i < c.x.size(); ++i) {
        names.push_back("#" + std::to_string(i));
    }
    figure.plot().setPointLabels(0, names);
    figure.setSelection(0, std::vector<long long>{12345});
    const Scene scene = figure.scene();
    const std::vector<Mark> labels = pointLabelsOf(scene);
    CHECK(labels.size() > 20);
    CHECK(static_cast<int>(labels.size()) <= kMaxPointLabels);
    // No two overlap.
    for (std::size_t i = 0; i < labels.size(); ++i) {
        for (std::size_t j = i + 1; j < labels.size(); ++j) {
            const Mark& a = labels[i];
            const Mark& b = labels[j];
            const double aw = 6.0 * static_cast<double>(a.text.text.size());
            const double bw = 6.0 * static_cast<double>(b.text.text.size());
            const bool apart = a.from.x() + aw <= b.from.x() || b.from.x() + bw <= a.from.x() ||
                               std::abs(a.from.y() - b.from.y()) >= 10.0;
            CHECK(apart);
        }
    }
    // The selected point is drawn on top, and so is its label: the first.
    CHECK(labels.front().text.text == "#12345");
}

// --- paths --------------------------------------------------------------------------

namespace {

/// A figure of one path through `x` and `y`, with no legend.
Figure pathOf(const std::vector<double>& x, const std::vector<double>& y, double width = 800.0,
              double height = 500.0)
{
    Figure figure;
    figure.plot().addPath(x.data(), y.data(), static_cast<long long>(x.size()), "contour");
    figure.setSize(width, height);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    settings.markers = false;
    figure.setSettings(settings);
    return figure;
}

} // namespace

TEST_CASE("a path is drawn in the order given, turning back and closing on itself",
          "[path][figure]")
{
    // A square walked round and back to its start, then out and back again.
    const std::vector<double> x{0.0, 4.0, 4.0, 0.0, 0.0, 2.0, 0.5};
    const std::vector<double> y{0.0, 0.0, 4.0, 4.0, 0.0, 2.0, 2.0};
    Figure figure = pathOf(x, y);
    SceneRequest request;
    request.geometry.values = true;
    const Scene scene = figure.scene(request);
    REQUIRE(scene.lines.size() == 1);
    const DrawnLine& path = scene.lines.front();
    CHECK(path.kind == LineKind::Path);
    REQUIRE(path.runs.size() == 1);
    REQUIRE(path.runs.front().size() == x.size());
    // Point for point as given, the closing point where the first was.
    CHECK(path.runs.front()[4].x() == Approx(path.runs.front()[0].x()));
    CHECK(path.runs.front()[4].y() == Approx(path.runs.front()[0].y()));
    CHECK(path.runs.front()[6].x() < path.runs.front()[5].x());
    REQUIRE(path.values.size() == 1);
    for (std::size_t i = 0; i < x.size(); ++i) {
        CHECK(path.values.front()[i].x() == Approx(x[i]).margin(1e-9));
        CHECK(path.values.front()[i].y() == Approx(y[i]).margin(1e-9));
    }
    CHECK_FALSE(path.triangles.empty());
    // What the axes run over is what its points span.
    CHECK(figure.plot().xExtent(0).low == 0.0);
    CHECK(figure.plot().xExtent(0).high == 4.0);
    CHECK(figure.plot().extent(0).maximum == 4.0);
    CHECK(figure.plot().length(0) == 7);
}

TEST_CASE("a NaN breaks a path, and a path that leaves the pane is cut where it leaves",
          "[path][figure]")
{
    std::vector<double> x;
    std::vector<double> y;
    for (int i = 0; i <= 40; ++i) {
        x.push_back(i);
        y.push_back(i % 2 == 0 ? 0.0 : 1.0);
    }
    y[20] = std::nan("");
    Figure figure = pathOf(x, y);
    CHECK(figure.scene().lines.front().runs.size() == 2);
    // Looking at the middle: what is drawn reaches a little past the pane and
    // no further, in runs cut at each edge.
    figure.setViewRange(5.0, 15.0, -0.5, 1.5);
    const Scene close = figure.scene();
    const DrawnLine& path = close.lines.front();
    REQUIRE_FALSE(path.runs.empty());
    for (const std::vector<Point>& run : path.runs) {
        for (const Point& at : run) {
            CHECK(at.x() >= close.area.x - 8.0 - 1e-9);
            CHECK(at.x() <= close.area.x + close.area.width + 8.0 + 1e-9);
        }
    }
    // Flipped, the same path runs up the pane.
    FigureSettings settings = figure.settings();
    settings.flipped = true;
    figure.setSettings(settings);
    figure.resetView();
    const Scene up = figure.scene();
    const std::vector<Point>& first = up.lines.front().runs.front();
    CHECK(first.back().y() < first.front().y());
}

TEST_CASE("a path is thinned within half a device pixel, and marks its points only while none is "
          "left out",
          "[path][figure]")
{
    // A hundred thousand points round a circle: far more than the pane can
    // tell apart.
    const int n = 100000;
    std::vector<double> x(n);
    std::vector<double> y(n);
    for (int i = 0; i < n; ++i) {
        const double t = 2.0 * std::numbers::pi * i / (n - 1);
        x[static_cast<std::size_t>(i)] = std::cos(t);
        y[static_cast<std::size_t>(i)] = std::sin(t);
    }
    Figure dense = pathOf(x, y);
    FigureSettings settings = dense.settings();
    settings.markers = true;
    dense.setSettings(settings);
    const Scene drawn = dense.scene();
    const DrawnLine& circle = drawn.lines.front();
    REQUIRE(circle.runs.size() == 1);
    CHECK(circle.runs.front().size() < 4000);
    CHECK(circle.runs.front().size() > 200);
    CHECK(circle.markers.empty());
    // A few points far apart: each drawn, and each marked.
    Figure sparse = pathOf({0.0, 1.0, 2.0, 1.0}, {0.0, 1.0, 0.0, -1.0});
    sparse.setSettings(settings);
    const Scene thin = sparse.scene();
    const DrawnLine& few = thin.lines.front();
    CHECK(few.runs.front().size() == 4);
    CHECK(few.markers.size() == 4);
}

TEST_CASE("a path is picked by its segments, read at the nearer end, and named in the readout",
          "[path][figure]")
{
    Figure figure = pathOf({0.0, 10.0, 10.0}, {0.0, 0.0, 10.0});
    const Scene scene = figure.scene();
    const std::vector<Point>& run = scene.lines.front().runs.front();
    // Two thirds of the way along the first segment, a few pixels off it: far
    // from either end, and on the path all the same.
    const Point a = run[0];
    const Point b = run[1];
    const double px = a.x() + (b.x() - a.x()) * 0.66;
    const double py = a.y() - 3.0;
    const std::optional<Picked> picked = figure.pointAt(px, py);
    REQUIRE(picked.has_value());
    CHECK(picked->line == 0);
    CHECK(picked->element == 1);
    CHECK(picked->x == 10.0);
    CHECK(picked->y == 0.0);
    CHECK_FALSE(figure.pointAt(px, py - 40.0).has_value());
    figure.hover(px, py);
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.line == 0);
    CHECK(read.reading.element == 1);
    bool named = false;
    for (const TextItem& text : read.texts()) {
        named = named || text.text.starts_with("contour   x ");
    }
    CHECK(named);
}

TEST_CASE("a path fits y over a window of x, takes a dash, and keeps its x its own",
          "[path][figure]")
{
    Figure figure = pathOf({0.0, 1.0, 2.0, 3.0, 4.0}, {5.0, -5.0, 1.0, 2.0, 3.0});
    figure.setXView(1.5, 4.5);
    const Scene fitted = figure.scene();
    CHECK(fitted.y.low > -5.0);
    CHECK(fitted.y.low < 1.0);
    CHECK(fitted.y.high > 3.0);
    CHECK(fitted.y.high < 5.0);
    figure.resetView();
    const std::size_t solid = figure.scene().lines.front().runs.size();
    LineSettings own = figure.lineSettings(0);
    own.dash = Dash::Dashed;
    figure.setLineSettings(0, own);
    CHECK(figure.scene().lines.front().runs.size() > solid + 10);
    const double t[] = {0.0, 1.0, 2.0, 3.0, 4.0};
    CHECK_THROWS_AS(figure.plot().setLineTime(0, t, 5), std::logic_error);
    CHECK_THROWS_AS(figure.plot().setLineIndexAxis(0, 0.0, 1.0), std::logic_error);
    const std::uint8_t flags[] = {1, 1, 0, 0, 0};
    CHECK_THROWS_AS(figure.plot().setLineDashed(0, flags, 5), std::logic_error);
    CHECK_THROWS_AS(figure.plot().setLineReader(0, LineReader{}), std::logic_error);
    CHECK(figure.plot().sampleAt(0, 2) == std::optional<Point>(Point(2.0, 1.0)));
}

// --- bins ---------------------------------------------------------------------------

namespace {

/// A figure of one histogram, with no legend.
Figure binsOf(const std::vector<double>& edges, const std::vector<double>& counts)
{
    Figure figure;
    figure.plot().addBins(edges.data(), counts.data(), static_cast<long long>(counts.size()),
                          "histogram");
    figure.setSize(800.0, 500.0);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    figure.setSettings(settings);
    return figure;
}

/// The bars of a histogram's area: two triangles each, the first's corners
/// its top left, top right and bottom right.
std::vector<PaneRect> barsOf(const DrawnLine& line)
{
    std::vector<PaneRect> bars;
    for (std::size_t i = 0; i + 5 < line.area.size(); i += 6) {
        const Point& topLeft = line.area[i];
        const Point& bottomRight = line.area[i + 2];
        bars.push_back(PaneRect{topLeft.x(), topLeft.y(), bottomRight.x() - topLeft.x(),
                                bottomRight.y() - topLeft.y()});
    }
    return bars;
}

} // namespace

TEST_CASE("bins are drawn as filled bars from zero, each stretch one ring and its outline",
          "[bins][figure]")
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    Figure figure = binsOf({0.0, 1.0, 2.0, 3.0, 4.0, 5.0}, {1.0, 3.0, nan, 2.0, 2.0});
    CHECK(figure.plot().kind(0) == LineKind::Bins);
    // Zero is part of what it spans: its bars rise from it.
    CHECK(figure.plot().extent(0).minimum == 0.0);
    CHECK(figure.plot().extent(0).maximum == 3.0);
    CHECK(figure.plot().xExtent(0).low == 0.0);
    CHECK(figure.plot().xExtent(0).high == 5.0);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    const DrawnLine& bins = scene.lines.front();
    CHECK(bins.kind == LineKind::Bins);
    CHECK(bins.fill.alpha == Approx(bins.colour.alpha * FigureStyle{}.binFill));
    // Four bars, two stretches either side of the bin with no count.
    const std::vector<PaneRect> bars = barsOf(bins);
    REQUIRE(bars.size() == 4);
    REQUIRE(bins.rings.size() == 2);
    REQUIRE(bins.runs.size() == 2);
    // Every bar stands on zero; the second is three times the first.
    const double zero = bars[0].y + bars[0].height;
    for (const PaneRect& bar : bars) {
        CHECK(bar.y + bar.height == Approx(zero));
    }
    CHECK(bars[1].height == Approx(bars[0].height * 3.0));
    // The two bins of one count are one edge along the top: a ring of four
    // corners, and its outline closed on itself.
    CHECK(bins.rings[1].size() == 4);
    CHECK(bins.runs[1].size() == 5);
    CHECK(bins.runs[1].front().x() == bins.runs[1].back().x());
    REQUIRE(bins.ringValues.size() == 2);
    CHECK(bins.ringValues[0].front().x() == Approx(0.0).margin(1e-9));
}

TEST_CASE("bins narrower than a device pixel are merged, and the tallest is never lost",
          "[bins][figure]")
{
    const int n = 100000;
    std::vector<double> edges(n + 1);
    std::vector<double> counts(n);
    for (int i = 0; i <= n; ++i) {
        edges[static_cast<std::size_t>(i)] = i;
    }
    for (int i = 0; i < n; ++i) {
        counts[static_cast<std::size_t>(i)] = (i * 7919) % 100;
    }
    counts[54321] = 1000.0;
    Figure figure = binsOf(edges, counts);
    const Scene scene = figure.scene();
    const DrawnLine& bins = scene.lines.front();
    const std::vector<PaneRect> bars = barsOf(bins);
    CHECK(bars.size() <= static_cast<std::size_t>(scene.area.width) + 2);
    // Each a little over a pixel: merging stops past one.
    CHECK(static_cast<double>(bars.size()) >= scene.area.width * 0.99);
    double highest = std::numeric_limits<double>::infinity();
    for (const PaneRect& bar : bars) {
        highest = std::min(highest, bar.y);
    }
    const Point top = figure.pixelAt(0.0, 1000.0).value();
    CHECK(highest == Approx(top.y()).margin(1e-6));
}

TEST_CASE("on a logarithmic x bins span their edges as the axis places them, and on a "
          "logarithmic y they rise from below the pane",
          "[bins][figure]")
{
    Figure figure = binsOf({-1.0, 0.1, 1.0, 10.0, 100.0}, {5.0, 1.0, 10.0, 100.0});
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    figure.setSettings(settings);
    figure.resetView();
    const Scene across = figure.scene();
    // The bin from -1 has no place on the axis; the three after it, a decade
    // each, are as wide as each other.
    std::vector<PaneRect> bars = barsOf(across.lines.front());
    REQUIRE(bars.size() == 3);
    CHECK(bars[1].width == Approx(bars[0].width).epsilon(1e-6));
    CHECK(bars[2].width == Approx(bars[0].width).epsilon(1e-6));
    settings.yLog = true;
    figure.setSettings(settings);
    figure.resetView();
    const Scene up = figure.scene();
    bars = barsOf(up.lines.front());
    REQUIRE(bars.size() == 3);
    for (const PaneRect& bar : bars) {
        CHECK(bar.y + bar.height > up.area.y + up.area.height);
    }
}

TEST_CASE("a bin is read as its edges and its count, and a window of x fits y to the bins in it "
          "and to zero",
          "[bins][figure]")
{
    Figure figure = binsOf({0.0, 1.0, 2.0, 3.0, 4.0}, {4.0, 8.0, 6.0, 2.0});
    (void)figure.scene();
    const Point inside = figure.pixelAt(1.5, 3.0).value();
    figure.hover(inside.x(), inside.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.element == 1);
    CHECK(read.reading.y == 8.0);
    CHECK(read.reading.xText == "1\xE2\x80\x93"
                                "2");
    CHECK(read.reading.yText == "8");
    const std::optional<Picked> picked = figure.pointAt(inside.x(), figure.pixelAt(1.5, 8.0)->y());
    REQUIRE(picked.has_value());
    CHECK(picked->element == 1);
    figure.leave();
    figure.setXView(2.5, 3.5);
    const Scene fitted = figure.scene();
    CHECK(fitted.y.low <= 0.0);
    CHECK(fitted.y.high >= 6.0);
    CHECK(fitted.y.high < 8.0);
    const double edges[] = {0.0, 2.0, 1.0};
    const double counts[] = {1.0, 1.0};
    CHECK_THROWS_AS(figure.plot().addBins(edges, counts, 2), std::invalid_argument);
}

// --- bands --------------------------------------------------------------------------

namespace {

/// A figure of one band between `low` and `high`, with no legend.
Figure bandOf(const std::vector<double>& low, const std::vector<double>& high)
{
    Figure figure;
    figure.plot().addBand(low.data(), high.data(), static_cast<long long>(low.size()), "spread");
    figure.setSize(800.0, 500.0);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    figure.setSettings(settings);
    return figure;
}

/// The highest a ring of an area reaches on the pane, and the lowest.
Span ringSpan(const DrawnLine& line)
{
    Span span{std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (const std::vector<Point>& ring : line.rings) {
        for (const Point& at : ring) {
            span.low = std::min(span.low, at.y());
            span.high = std::max(span.high, at.y());
        }
    }
    return span;
}

} // namespace

TEST_CASE("a band is the area between its two curves, broken where either is NaN", "[band][figure]")
{
    std::vector<double> low(200);
    std::vector<double> high(200);
    for (std::size_t i = 0; i < low.size(); ++i) {
        low[i] = std::sin(static_cast<double>(i) * 0.05);
        high[i] = low[i] + 1.0;
    }
    high[100] = std::numeric_limits<double>::quiet_NaN();
    Figure figure = bandOf(low, high);
    CHECK(figure.plot().kind(0) == LineKind::Band);
    CHECK(figure.plot().extent(0).minimum == Approx(-1.0).margin(1e-3));
    CHECK(figure.plot().extent(0).maximum == Approx(2.0).margin(1e-3));
    CHECK(figure.plot().xExtent(0).high == 199.0);
    const Scene scene = figure.scene();
    const DrawnLine& band = scene.lines.front();
    CHECK(band.kind == LineKind::Band);
    CHECK(band.fill.alpha == Approx(band.colour.alpha * FigureStyle{}.bandFill));
    // Drawn as an area alone, in two pieces either side of the NaN.
    CHECK(band.runs.empty());
    CHECK(band.triangles.empty());
    REQUIRE(band.rings.size() == 2);
    CHECK_FALSE(band.area.empty());
    double top = -std::numeric_limits<double>::infinity();
    for (const std::vector<Point>& ring : band.ringValues) {
        for (const Point& at : ring) {
            top = std::max(top, at.y());
        }
    }
    CHECK(top == Approx(2.0).margin(1e-3));
    // A host that fills nothing is handed both curves, as lines.
    SceneRequest request;
    request.geometry.areas = false;
    const Scene bare = figure.scene(request);
    CHECK(bare.lines.front().rings.empty());
    CHECK(bare.lines.front().runs.size() == 4);
}

TEST_CASE("a dense band is folded into the pane's columns, and a spike one sample wide stays",
          "[band][figure]")
{
    const std::size_t n = 1000000;
    std::vector<double> low(n);
    std::vector<double> high(n);
    for (std::size_t i = 0; i < n; ++i) {
        low[i] = std::sin(static_cast<double>(i) * 1e-4);
        high[i] = low[i] + 0.5;
    }
    high[777777] = 10.0;
    Figure figure = bandOf(low, high);
    const Scene scene = figure.scene();
    const DrawnLine& band = scene.lines.front();
    REQUIRE(band.rings.size() == 1);
    // A station a column along each curve, and a few past the ends.
    CHECK(band.rings.front().size() <= 2 * static_cast<std::size_t>(scene.area.width) + 8);
    const Point spike = figure.pixelAt(777777.0, 10.0).value();
    CHECK(ringSpan(band).low == Approx(spike.y()).margin(0.5));
}

TEST_CASE("a band is read as its two curves at the pointer, and a window of x fits y to them",
          "[band][figure]")
{
    std::vector<double> low(101);
    std::vector<double> high(101);
    for (std::size_t i = 0; i < low.size(); ++i) {
        low[i] = static_cast<double>(i) / 10.0;
        high[i] = low[i] + 2.0;
    }
    Figure figure = bandOf(low, high);
    (void)figure.scene();
    const Point inside = figure.pixelAt(40.0, 5.0).value();
    figure.hover(inside.x(), inside.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.element == 40);
    CHECK(read.reading.x == 40.0);
    CHECK(read.reading.yText == "4\xE2\x80\x93"
                                "6");
    figure.leave();
    figure.setXView(10.0, 20.0);
    const Scene fitted = figure.scene();
    CHECK(fitted.y.low <= 1.0);
    CHECK(fitted.y.low > 0.0);
    CHECK(fitted.y.high >= 4.0);
    CHECK(fitted.y.high < 5.0);
}

TEST_CASE("a band runs along a line's x: its own time, and a time that doubles back",
          "[band][figure]")
{
    std::vector<double> low{0.0, 1.0, 0.0, 1.0};
    std::vector<double> high{2.0, 3.0, 2.0, 3.0};
    Figure figure = bandOf(low, high);
    const double time[] = {10.0, 20.0, 40.0, 80.0};
    figure.plot().setLineTime(0, time, 4);
    figure.resetView();
    CHECK(figure.plot().xExtent(0).low == 10.0);
    CHECK(figure.plot().xExtent(0).high == 80.0);
    const Scene timed = figure.scene();
    REQUIRE(timed.lines.front().ringValues.size() == 1);
    CHECK(timed.lines.front().ringValues.front().front().x() == Approx(10.0));
    const double back[] = {10.0, 30.0, 20.0, 40.0};
    figure.plot().setLineTime(0, back, 4);
    const Scene doubled = figure.scene();
    REQUIRE(doubled.lines.front().ringValues.size() == 1);
    CHECK(doubled.lines.front().ringValues.front().size() == 8);
    CHECK_THROWS_AS(figure.plot().setLineReader(0, LineReader{}), std::logic_error);
    CHECK(figure.plot().sampleAt(0, 1) == std::optional<Point>(Point(30.0, 2.0)));
}

// --- maps ---------------------------------------------------------------------------

namespace {

/// A figure of one map of `nx` by `ny` nodes, x from 0 by 1 and y from 0 by
/// 2, the value at (i, j) being i + 10 j, with no legend.
Figure mapOf(int nx, int ny)
{
    std::vector<double> xs(static_cast<std::size_t>(nx));
    std::vector<double> ys(static_cast<std::size_t>(ny));
    std::vector<double> values;
    for (int i = 0; i < nx; ++i) {
        xs[static_cast<std::size_t>(i)] = i;
    }
    for (int j = 0; j < ny; ++j) {
        ys[static_cast<std::size_t>(j)] = 2.0 * j;
        for (int i = 0; i < nx; ++i) {
            values.push_back(i + 10.0 * j);
        }
    }
    Figure figure;
    figure.plot().addGrid(xs.data(), nx, ys.data(), ny, values.data(), "map");
    figure.setSize(800.0, 500.0);
    FigureSettings settings = figure.settings();
    settings.legend = false;
    figure.setSettings(settings);
    return figure;
}

/// The four bytes of `image` at the pane point `at`, or none off it.
std::optional<std::array<int, 4>> pixelOf(const PaneImage& image, Point at, double ratio = 1.0)
{
    const auto c = static_cast<long long>(std::floor((at.x() - image.at.x) * ratio));
    const auto r = static_cast<long long>(std::floor((at.y() - image.at.y) * ratio));
    if (c < 0 || r < 0 || c >= image.width || r >= image.height) {
        return std::nullopt;
    }
    const std::size_t k = (static_cast<std::size_t>(r) * static_cast<std::size_t>(image.width) +
                           static_cast<std::size_t>(c)) *
                          4;
    return std::array<int, 4>{image.rgba[k], image.rgba[k + 1], image.rgba[k + 2],
                              image.rgba[k + 3]};
}

/// What `colour` is as premultiplied bytes.
std::array<int, 4> bytesOf(const Rgba& colour)
{
    const auto byte = [](double value) { return static_cast<int>(std::lround(value * 255.0)); };
    return {byte(colour.red * colour.alpha), byte(colour.green * colour.alpha),
            byte(colour.blue * colour.alpha), byte(colour.alpha)};
}

} // namespace

// --- envelopes ----------------------------------------------------------------------

namespace {

/// The least and greatest of a stroke through (`xs`, `vs`) over [`left`,
/// `right`), as a fold has it: its vertices there and the one after them,
/// where the stroke out of them ends, and where it crosses either end --
/// worked out by walking every vertex, which the envelope does not.
struct Stroked
{
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    double sum = 0.0;
    int inside = 0;
    double middle = std::numeric_limits<double>::quiet_NaN();
};

double crossing(const std::vector<double>& xs, const std::vector<double>& vs, double at,
                bool logarithmic)
{
    // Straight on the pane, which on a logarithmic axis is in log x.
    const auto along = [&](double x) { return logarithmic ? std::log(x) : x; };
    for (std::size_t i = 1; i < xs.size(); ++i) {
        if (xs[i - 1] < at && at <= xs[i]) {
            const double t = std::clamp(
                (along(at) - along(xs[i - 1])) / (along(xs[i]) - along(xs[i - 1])), 0.0, 1.0);
            return vs[i - 1] + t * (vs[i] - vs[i - 1]);
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

Stroked strokeOver(const std::vector<double>& xs, const std::vector<double>& vs, double left,
                   double right, bool logarithmic)
{
    Stroked out;
    const auto take = [&](double v) {
        if (std::isfinite(v)) {
            out.low = std::min(out.low, v);
            out.high = std::max(out.high, v);
        }
    };
    std::size_t after = xs.size();
    for (std::size_t i = 0; i < xs.size(); ++i) {
        if (xs[i] >= left && xs[i] < right) {
            take(vs[i]);
            out.sum += vs[i];
            ++out.inside;
            after = i + 1;
        }
    }
    if (out.inside > 0 && after < xs.size()) {
        take(vs[after]);
    }
    take(crossing(xs, vs, left, logarithmic));
    take(crossing(xs, vs, right, logarithmic));
    out.middle =
        crossing(xs, vs, logarithmic ? std::sqrt(left * right) : (left + right) / 2.0, logarithmic);
    return out;
}

/// Three lines on three x: the index axis, an index axis of its own, and an
/// uneven time of its own.
struct Members
{
    std::vector<std::vector<double>> xs;
    std::vector<std::vector<double>> vs;
};

Members membersOf(Plot& plot)
{
    Members members;
    const int lengths[] = {5000, 9000, 4000};
    for (int m = 0; m < 3; ++m) {
        std::vector<double> xs(static_cast<std::size_t>(lengths[m]));
        std::vector<double> vs(xs.size());
        double at = 3.0;
        for (std::size_t i = 0; i < xs.size(); ++i) {
            const double k = static_cast<double>(i);
            xs[i] = m == 0 ? k : m == 1 ? 100.0 + 0.37 * k : at;
            at += 0.5 + 0.75 * std::abs(std::sin(k * 0.3));
            vs[i] = std::sin(k * (0.01 + 0.004 * m)) * (1.0 + m) + 0.2 * std::cos(k * 1.7);
        }
        plot.addLine(vs.data(), static_cast<long long>(vs.size()), "member");
        if (m == 1) {
            plot.setLineIndexAxis(m, 100.0, 0.37);
        }
        if (m == 2) {
            plot.setLineTime(m, xs.data(), static_cast<long long>(xs.size()));
        }
        members.xs.push_back(std::move(xs));
        members.vs.push_back(std::move(vs));
    }
    return members;
}

} // namespace

TEST_CASE("an envelope is the least and greatest its lines' strokes have in each column, and "
          "their mean",
          "[envelope]")
{
    Plot plot;
    const Members members = membersOf(plot);
    const long long held = plot.heldDoubles();
    const int lines[] = {0, 1, 2};
    const int envelope = plot.addEnvelope(lines, "spread", true);
    CHECK(plot.kind(envelope) == LineKind::Band);
    CHECK(plot.envelopeOf(envelope) == std::vector<int>{0, 1, 2});
    CHECK(plot.heldDoubles() == held);
    CHECK(plot.xExtent(envelope).low == 0.0);
    CHECK(plot.xExtent(envelope).high ==
          std::max({members.xs[0].back(), members.xs[1].back(), members.xs[2].back()}));
    CHECK(plot.length(envelope) == 9000);

    // Wide, where a column holds dozens of a member's samples; narrow, where
    // most hold none and the strokes crossing them are what there is.
    struct View
    {
        double low;
        double high;
        bool logarithmic;
    };
    for (const View view : {View{50.0, 3500.0, false}, View{1000.0, 1012.0, false},
                            View{50.0, 3500.0, true}, View{1000.0, 1012.0, true}}) {
        const auto [low, high, logarithmic] = view;
        plot.setView(low, high, logarithmic);
        const std::optional<ColumnGrid> grid = columnGridFor(low, high, logarithmic, 10.0, 800.0);
        REQUIRE(grid.has_value());
        const std::vector<BandStation> stations = plot.drawBand(envelope, *grid);
        REQUIRE(stations.size() == static_cast<std::size_t>(grid->count) + 2);
        long long wrong = 0;
        long long meanWrong = 0;
        long long meaned = 0;
        for (int k = 0; k < grid->count; ++k) {
            const BandStation& station = stations[static_cast<std::size_t>(k) + 1];
            const double left = grid->edge(grid->first + k);
            const double right = grid->edge(grid->first + k + 1);
            double least = std::numeric_limits<double>::infinity();
            double most = -least;
            double sum = 0.0;
            int count = 0;
            for (std::size_t m = 0; m < 3; ++m) {
                const Stroked own =
                    strokeOver(members.xs[m], members.vs[m], left, right, logarithmic);
                least = std::min(least, own.low);
                most = std::max(most, own.high);
                const double mean = own.inside > 0 ? own.sum / own.inside : own.middle;
                if (std::isfinite(mean)) {
                    sum += mean;
                    ++count;
                }
            }
            if (least <= most) {
                wrong += station.low == Approx(least).margin(1e-12) &&
                                 station.high == Approx(most).margin(1e-12)
                             ? 0
                             : 1;
            }
            else {
                wrong += std::isnan(station.low) && std::isnan(station.high) ? 0 : 1;
            }
            if (count > 0) {
                ++meaned;
                meanWrong += station.mean == Approx(sum / count).margin(1e-12) ? 0 : 1;
            }
        }
        CHECK(wrong == 0);
        CHECK(meaned == grid->count);
        CHECK(meanWrong == 0);
        // Its ends reach the grid's outer edges.
        CHECK(stations.front().x == grid->edge(grid->first));
        CHECK(stations.back().x == grid->edge(grid->first + grid->count));
    }
}

TEST_CASE("an envelope is drawn as a band with its mean through it, read as both, and leaves "
          "a line that goes",
          "[envelope][figure]")
{
    Figure figure;
    figure.setSize(800.0, 500.0);
    (void)membersOf(figure.plot());
    const int lines[] = {0, 1, 2};
    const int envelope = figure.plot().addEnvelope(lines, "spread", true);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 4);
    const DrawnLine& band = scene.lines.back();
    CHECK(band.kind == LineKind::Band);
    CHECK_FALSE(band.area.empty());
    CHECK_FALSE(band.rings.empty());
    CHECK(band.runs.size() == 1); // the mean
    // The fit is the members': the envelope adds nothing to it.
    const Scene alone = [&] {
        Figure without;
        without.setSize(800.0, 500.0);
        (void)membersOf(without.plot());
        return without.scene();
    }();
    CHECK(scene.x.low == alone.x.low);
    CHECK(scene.x.high == alone.x.high);
    CHECK(scene.y.low == alone.y.low);
    CHECK(scene.y.high == alone.y.high);

    // Read as its two curves and its mean, where only it is under the pointer.
    LineSettings hidden;
    hidden.visible = false;
    for (const int line : lines) {
        figure.setLineSettings(line, hidden);
    }
    (void)figure.scene();
    const Point inside = figure.pixelAt(2000.0, 0.0).value();
    figure.hover(inside.x(), inside.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.line == envelope);
    CHECK(read.reading.yText.find("\xE2\x80\x93") != std::string::npos);
    CHECK(read.reading.yText.find(" (mean ") != std::string::npos);

    // Without its mean, a band alone; without its lines, nothing.
    const int bare = figure.plot().addEnvelope(lines, "bare", false);
    figure.leave();
    const Scene two = figure.scene();
    CHECK(two.lines.back().runs.empty());
    CHECK_FALSE(two.lines.back().area.empty());
    figure.removeLine(1);
    CHECK(figure.plot().envelopeOf(envelope - 1) == std::vector<int>{0, 1});
    CHECK(figure.plot().envelopeOf(bare - 1) == std::vector<int>{0, 1});
    CHECK_THROWS_AS(figure.plot().setLineTime(envelope - 1, nullptr, 0), std::logic_error);
    const int points = figure.plot().addPoints(std::vector<double>{1.0}.data(),
                                               std::vector<double>{1.0}.data(), 1, "p");
    const int withPoints[] = {0, points};
    CHECK_THROWS_AS(figure.plot().addEnvelope(withPoints), std::logic_error);
}

TEST_CASE("a map is an image of tiles round its nodes, coloured through the colour axis",
          "[grid][figure]")
{
    Figure figure = mapOf(4, 3);
    CHECK(figure.plot().kind(0) == LineKind::Grid);
    CHECK(figure.plot().length(0) == 12);
    // It spans its nodes, and its outer tiles reach half a step past them.
    const Scene scene = figure.scene();
    CHECK(scene.x.low == 0.0);
    CHECK(scene.x.high == 3.0);
    CHECK(scene.y.low <= 0.0);
    CHECK(scene.y.high >= 4.0);
    const DrawnLine& map = scene.lines.front();
    CHECK(map.kind == LineKind::Grid);
    REQUIRE(map.image.has_value());
    CHECK(map.runs.empty());
    CHECK(map.markers.empty());
    // The colour axis runs over the values, 0 to 23, and its bar is drawn.
    REQUIRE(scene.colourAxis.has_value());
    CHECK(scene.colourAxis->window.low == 0.0);
    CHECK(scene.colourAxis->window.high == 23.0);
    const std::vector<Rgba> viridis = ramp("viridis").value();
    const auto at = [&](double x, double y) {
        return pixelOf(*map.image, figure.pixelAt(x, y).value());
    };
    // The nodes on the pane's corners are on its edge: their tiles are read
    // just inside it.
    CHECK(at(0.2, 0.2) == bytesOf(rampColor(viridis, 0.0)));
    CHECK(at(2.8, 3.8) == bytesOf(rampColor(viridis, 1.0)));
    // Each tile is one colour to its edge, half way to the next node.
    CHECK(at(1.45, 2.9) == bytesOf(rampColor(viridis, 11.0 / 23.0)));
    CHECK(at(1.55, 3.1) == bytesOf(rampColor(viridis, 22.0 / 23.0)));
    // Nothing past the outer tiles, which reach half a step past the nodes.
    FigureSettings wider = figure.settings();
    wider.fitXLow = -1.0;
    wider.fitXHigh = 4.0;
    wider.fitYLow = -2.0;
    wider.fitYHigh = 6.0;
    figure.setSettings(wider);
    figure.resetView();
    const Scene wide = figure.scene();
    const auto past = pixelOf(*wide.lines.front().image, figure.pixelAt(-0.7, 0.0).value());
    CHECK((!past.has_value() || (*past)[3] == 0));
    CHECK(pixelOf(*wide.lines.front().image, figure.pixelAt(-0.3, 0.0).value()) ==
          bytesOf(rampColor(viridis, 0.0)));
    // A host that asks for no images is handed nothing of it.
    SceneRequest request;
    request.geometry.images = false;
    CHECK_FALSE(figure.scene(request).lines.front().image.has_value());
}

TEST_CASE("a map's NaN is not drawn, or drawn in colourMissing", "[grid][figure]")
{
    const double xs[] = {0.0, 1.0};
    const double ys[] = {0.0, 1.0};
    const double values[] = {1.0, std::numeric_limits<double>::quiet_NaN(), 2.0, 3.0};
    Figure figure;
    figure.plot().addGrid(xs, 2, ys, 2, values, "holes");
    figure.setSize(800.0, 500.0);
    const auto hole = [&] {
        const Scene scene = figure.scene();
        return pixelOf(*scene.lines.front().image, figure.pixelAt(0.8, 0.2).value()).value();
    };
    CHECK(hole() == std::array<int, 4>{0, 0, 0, 0});
    FigureSettings settings = figure.settings();
    settings.colourMissing = Rgba::of(1.0, 0.0, 0.0, 1.0);
    figure.setSettings(settings);
    CHECK(hole() == std::array<int, 4>{255, 0, 0, 255});
}

TEST_CASE("on a logarithmic axis a map's tiles meet at the nodes' geometric means",
          "[grid][figure]")
{
    const double xs[] = {-1.0, 1.0, 10.0, 100.0};
    const double ys[] = {0.0, 1.0};
    const double values[] = {0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};
    Figure figure;
    figure.plot().addGrid(xs, 4, ys, 2, values, "logarithmic");
    figure.setSize(800.0, 500.0);
    FigureSettings settings = figure.settings();
    settings.xLog = true;
    settings.xLogBase = 10.0;
    figure.setSettings(settings);
    figure.resetView();
    const Scene scene = figure.scene();
    CHECK(scene.x.low == Approx(1.0));
    CHECK(scene.x.high == Approx(100.0));
    // The node at or below zero has no tile there; the one at 10 is as wide as
    // the one at 100 on the pane.
    const Point one = figure.pixelAt(1.0, 0.0).value();
    const Point ten = figure.pixelAt(10.0, 0.0).value();
    const Point hundred = figure.pixelAt(100.0, 0.0).value();
    CHECK(ten.x() - one.x() == Approx(hundred.x() - ten.x()));
    // Each tile ends half way, on the pane, to the next node.
    const DrawnLine& map = scene.lines.front();
    REQUIRE(map.image.has_value());
    const Point justBefore = figure.pixelAt(std::sqrt(10.0), 0.0).value();
    const auto colourAt = [&](double dx) {
        return pixelOf(*map.image, Point(justBefore.x() + dx, justBefore.y())).value();
    };
    CHECK(colourAt(-1.0) != colourAt(1.0));
    CHECK(colourAt(-1.0) == colourAt(-20.0));
    CHECK(colourAt(1.0) == colourAt(20.0));
    figure.hover(ten.x(), ten.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.element == 2);
    CHECK(read.reading.value == 2.0);
}

TEST_CASE("a map is read as the value under the pointer, and a line over it where nearer",
          "[grid][figure]")
{
    Figure figure = mapOf(4, 3);
    const double lineY[] = {5.0, 5.0, 5.0, 5.0};
    figure.plot().addLine(lineY, 4, "over");
    figure.resetView();
    (void)figure.scene();
    const Point tile = figure.pixelAt(2.2, 2.3).value();
    figure.hover(tile.x(), tile.y());
    const Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.line == 0);
    CHECK(read.reading.element == 1 * 4 + 2);
    CHECK(read.reading.x == 2.0);
    CHECK(read.reading.y == 2.0);
    CHECK(read.reading.value == 12.0);
    CHECK_FALSE(read.reading.valueText.empty());
    // Near the line over the map, the line is read.
    const Point near = figure.pixelAt(2.0, 5.0).value();
    figure.hover(near.x(), near.y() + 4.0);
    CHECK(figure.scene().reading.line == 1);
    // A window of x fits y to every row of tiles.
    figure.leave();
    figure.setXView(1.0, 2.0);
    const Scene fitted = figure.scene();
    CHECK(fitted.y.low <= 0.0);
    CHECK(fitted.y.high >= 4.0);
    CHECK(figure.plot().sampleAt(0, 6) == std::optional<Point>(Point(2.0, 2.0)));
}

TEST_CASE("a finer map replaces a coarser one in place, and a mask veils or hatches its tiles",
          "[grid][figure]")
{
    Figure figure = mapOf(4, 3);
    LineSettings own = figure.lineSettings(0);
    own.width = 3.0;
    figure.setLineSettings(0, own);
    std::vector<std::uint8_t> mask(12, 0);
    mask[0] = 1;
    const Rgba grey = Rgba::of(0.5, 0.5, 0.5, 1.0);
    figure.plot().setGridMask(0, mask.data(), 12, grey, false);
    (void)figure.scene();
    const Point corner = figure.pixelAt(0.2, 0.2).value();
    const auto first = [&](const Scene& scene) {
        return pixelOf(*scene.lines.front().image, corner).value();
    };
    CHECK(first(figure.scene()) == bytesOf(grey));
    CHECK_THROWS_AS(figure.plot().setGridMask(0, mask.data(), 5, grey), std::invalid_argument);
    // Hatched: stripes in the mask's colour across the tile, and the tile's
    // own colour between them.
    figure.plot().setGridMask(0, mask.data(), 12, grey, true);
    const Scene hatched = figure.scene();
    const PaneImage& image = *hatched.lines.front().image;
    int striped = 0;
    int bare = 0;
    for (int dx = -6; dx <= 6; ++dx) {
        const std::array<int, 4> p = pixelOf(image, Point(corner.x() + dx, corner.y())).value();
        striped += p == bytesOf(grey) ? 1 : 0;
        bare += p == bytesOf(rampColor(ramp("viridis").value(), 0.0)) ? 1 : 0;
    }
    CHECK(striped >= 2);
    CHECK(bare >= 6);
    // Over the same nodes' span, the view and the settings stay, and the mask
    // that no longer fits goes.
    figure.setViewRange(0.5, 2.5, 0.5, 3.5);
    std::vector<double> xs(8);
    std::vector<double> ys(6);
    std::vector<double> values(48, 1.0);
    for (std::size_t i = 0; i < xs.size(); ++i) {
        xs[i] = static_cast<double>(i) * 3.0 / 7.0;
    }
    for (std::size_t j = 0; j < ys.size(); ++j) {
        ys[j] = static_cast<double>(j) * 4.0 / 5.0;
    }
    xs.back() = 3.0;
    ys.back() = 4.0;
    figure.plot().setGrid(0, xs.data(), 8, ys.data(), 6, values.data());
    const Scene finer = figure.scene();
    CHECK(finer.x.low == 0.5);
    CHECK(finer.x.high == 2.5);
    CHECK(figure.plot().length(0) == 48);
    CHECK(figure.plot().name(0) == "map");
    CHECK(figure.lineSettings(0).width == 3.0);
    CHECK(figure.plot().drawGrid(0)->mask.empty());
    CHECK_THROWS_AS(figure.plot().setGrid(0, xs.data(), 8, ys.data(), 6, nullptr),
                    std::invalid_argument);
    const double back[] = {1.0, 0.0};
    CHECK_THROWS_AS(figure.plot().setGrid(0, back, 2, ys.data(), 1, values.data()),
                    std::invalid_argument);
    CHECK_THROWS_AS(figure.plot().setLineTime(0, xs.data(), 8), std::logic_error);
}

TEST_CASE("a map on a flipped pane is turned with it", "[grid][figure]")
{
    Figure figure = mapOf(4, 3);
    FigureSettings settings = figure.settings();
    settings.flipped = true;
    figure.setSettings(settings);
    figure.resetView();
    const Scene scene = figure.scene();
    const DrawnLine& map = scene.lines.front();
    REQUIRE(map.image.has_value());
    const std::vector<Rgba> viridis = ramp("viridis").value();
    const auto at = [&](double x, double y) {
        return pixelOf(*map.image, figure.pixelAt(x, y).value());
    };
    CHECK(at(0.2, 0.2) == bytesOf(rampColor(viridis, 0.0)));
    CHECK(at(2.8, 0.2) == bytesOf(rampColor(viridis, 3.0 / 23.0)));
    CHECK(at(0.2, 3.8) == bytesOf(rampColor(viridis, 20.0 / 23.0)));
    // Its tiles' x runs down the pane.
    CHECK(figure.pixelAt(3.0, 0.0)->y() < figure.pixelAt(0.0, 0.0)->y());
    const Point tile = figure.pixelAt(1.0, 4.0).value();
    figure.hover(tile.x(), tile.y());
    CHECK(figure.scene().reading.value == 21.0);
}

TEST_CASE("a figure's generation stays put while nothing changes, and moves with what does",
          "[generation]")
{
    const std::vector<double> values = walk(20000);
    Figure figure;
    figure.setSize(800.0, 400.0);
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "walk");
    (void)figure.scene();
    const auto still = [&]() {
        const std::uint64_t all = figure.generation();
        const std::uint64_t lines = figure.linesGeneration();
        return std::pair{all, lines};
    };
    auto [all, lines] = still();
    // A scene, a size handed over again and a question are not changes.
    (void)figure.scene();
    figure.setSize(800.0, 400.0);
    (void)figure.zoom();
    (void)figure.pointAt(400.0, 200.0);
    (void)figure.dataAt(400.0, 200.0);
    REQUIRE(still() == std::pair{all, lines});

    // The pointer moves the scene and not its lines.
    figure.hover(300.0, 200.0);
    auto [hovered, hoveredLines] = still();
    CHECK(hovered != all);
    CHECK(hoveredLines == lines);
    figure.hover(300.0, 200.0);
    CHECK(still() == std::pair{hovered, hoveredLines});
    figure.leave();
    CHECK(figure.generation() != hovered);
    CHECK(figure.linesGeneration() == lines);

    // Everything else moves both.
    const auto moves = [&](const char* what, auto change) {
        INFO(what);
        const auto [before, beforeLines] = still();
        change();
        const auto [after, afterLines] = still();
        CHECK(after != before);
        CHECK(afterLines != beforeLines);
    };
    moves("a size", [&] { figure.setSize(700.0, 400.0); });
    moves("a setting", [&] {
        FigureSettings settings = figure.settings();
        settings.markers = !settings.markers;
        figure.setSettings(settings);
    });
    moves("a line's setting", [&] {
        LineSettings own = figure.lineSettings(0);
        own.width = 3.0;
        figure.setLineSettings(0, own);
    });
    moves("a style", [&] {
        FigureStyle style = figure.style();
        style.lineWidth = 2.0;
        figure.setStyle(style);
    });
    moves("a view", [&] { figure.setViewRange(100.0, 900.0, -5.0, 5.0); });
    moves("a wheel", [&] { figure.wheel(300.0, 200.0, 120.0, Modifiers{}); });
    moves("a reference", [&] { (void)figure.addReference(ruleAt(Reference::Kind::YRule, 0.5)); });
    moves("a line added", [&] { (void)figure.plot().addLine(values.data(), 100, "short"); });
    moves("a line renamed", [&] { figure.plot().setName(1, "shorter"); });
    moves("a line removed", [&] { figure.removeLine(1); });
}

TEST_CASE("a source that cannot say what its lines are at has them drawn every frame",
          "[generation]")
{
    const std::vector<double> values = walk(5000);
    Plot plot;
    (void)plot.addLine(values.data(), static_cast<long long>(values.size()));
    CountingSource source(plot);
    Figure figure = figureOver(source);
    const Scene first = figure.scene();
    SceneRequest request;
    request.linesHeld = first.linesGeneration;
    const Scene second = figure.scene(request);
    CHECK_FALSE(second.linesLeftOut);
    CHECK(second.lines.size() == 1);
    CHECK(figure.linesDrawn() == 2);
    CHECK(figure.linesGeneration() != figure.linesGeneration());
}

TEST_CASE("a scene leaves out the lines the host holds, and lays out the rest as it would with "
          "them",
          "[generation]")
{
    const std::vector<double> values = walk(200000);
    Figure figure;
    figure.setSize(800.0, 400.0);
    (void)figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "walk");
    const std::vector<double> points = walk(2000, 13);
    std::vector<double> xs(points.size());
    for (std::size_t i = 0; i < xs.size(); ++i) {
        xs[i] = static_cast<double>(i) * 100.0;
    }
    (void)figure.plot().addPoints(xs.data(), points.data(), static_cast<long long>(xs.size()),
                                  "cloud");
    const Scene full = figure.scene();
    REQUIRE(full.lines.size() == 2);
    REQUIRE_FALSE(full.linesLeftOut);
    REQUIRE(figure.linesDrawn() == 1);

    SceneRequest held;
    held.linesHeld = full.linesGeneration;
    const auto same = [](const Scene& a, const Scene& b) {
        CHECK(a.under.size() == b.under.size());
        CHECK(a.over.size() == b.over.size());
        const std::vector<TextItem> at = a.texts();
        const std::vector<TextItem> bt = b.texts();
        REQUIRE(at.size() == bt.size());
        for (std::size_t i = 0; i < at.size(); ++i) {
            CHECK(at[i].text == bt[i].text);
            CHECK(at[i].at == bt[i].at);
        }
        REQUIRE(a.legend.size() == b.legend.size());
        for (std::size_t i = 0; i < a.legend.size(); ++i) {
            CHECK(a.legend[i].name == b.legend[i].name);
            CHECK(a.legend[i].colour == b.legend[i].colour);
        }
        CHECK(a.reading.valid == b.reading.valid);
        CHECK(a.reading.line == b.reading.line);
        CHECK(a.reading.element == b.reading.element);
        CHECK(a.reading.at == b.reading.at);
        CHECK(a.reading.xText == b.reading.xText);
    };

    // Nothing changed: the lines left out, the rest as it was.
    const Scene still = figure.scene(held);
    CHECK(still.linesLeftOut);
    CHECK(still.lines.empty());
    CHECK(still.linesGeneration == full.linesGeneration);
    same(still, full);

    // The pointer moved: read off the lines held, as it is off the lines
    // drawn -- on the walk and on the cloud.
    for (const auto& [px, py] :
         std::vector<std::pair<double, double>>{{300.0, 200.0}, {500.0, 120.0}, {650.0, 300.0}}) {
        INFO("at " << px << ", " << py);
        figure.hover(px, py);
        const Scene readHeld = figure.scene(held);
        CHECK(readHeld.linesLeftOut);
        CHECK(readHeld.reading.valid);
        const long long drawn = figure.linesDrawn();
        const Scene readDrawn = figure.scene();
        CHECK(figure.linesDrawn() == drawn + 1);
        same(readHeld, readDrawn);
        held.linesHeld = readDrawn.linesGeneration;
    }
    figure.leave();

    // Asked for other forms, for a picture, or after a change: drawn. The
    // other forms are then what is held, so the first forms are drawn once
    // more before they are left out again; a picture holds nothing.
    SceneRequest otherForms = held;
    otherForms.geometry.strips = true;
    CHECK_FALSE(figure.scene(otherForms).linesLeftOut);
    CHECK_FALSE(figure.scene(held).linesLeftOut);
    SceneRequest picture = held;
    picture.picture = true;
    CHECK_FALSE(figure.scene(picture).linesLeftOut);
    CHECK(figure.scene(held).linesLeftOut);
    FigureSettings settings = figure.settings();
    settings.markers = !settings.markers;
    figure.setSettings(settings);
    const Scene changed = figure.scene(held);
    CHECK_FALSE(changed.linesLeftOut);
    CHECK(changed.lines.size() == 2);
    CHECK(changed.linesGeneration != held.linesHeld);
}

TEST_CASE("a line of steps holds each sample to the next one's x")
{
    const std::vector<double> values{1.0, 3.0, 2.0, 2.0, std::nan(""), 4.0, 1.0};
    plotcore::Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "steps");
    plotcore::FigureSettings settings = figure.settings();
    settings.markers = true;
    figure.setSettings(settings);
    const plotcore::Scene straight = figure.scene();
    CHECK(figure.state().find("\"steps\"") == std::string::npos);
    plotcore::LineSettings line = figure.lineSettings(0);
    line.steps = true;
    figure.setLineSettings(0, line);
    const plotcore::Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    const plotcore::DrawnLine& drawn = scene.lines[0];
    // Two runs, the gap between them; level and then upright, all along.
    REQUIRE(drawn.runs.size() == 2);
    // 1, corner, 3, corner, 2, 2, and held to the missing one.
    CHECK(drawn.runs[0].size() == 7);
    CHECK(std::abs(drawn.values[0].back().x() - 4.0) < 1e-9);
    CHECK(std::abs(drawn.values[0].back().y() - 2.0) < 1e-9);
    CHECK(drawn.runs[1].size() == 3);
    for (const auto& run : drawn.runs) {
        for (std::size_t i = 0; i + 1 < run.size(); ++i) {
            CHECK((run[i].x() == run[i + 1].x() || run[i].y() == run[i + 1].y()));
        }
    }
    // The first corner is at the second sample's x and the first one's value.
    REQUIRE(drawn.values.size() == 2);
    CHECK(std::abs(drawn.values[0][1].x() - 1.0) < 1e-9);
    CHECK(std::abs(drawn.values[0][1].y() - 1.0) < 1e-9);
    // The markers are the samples', and so is the picking: the corner is no
    // sample.
    CHECK(drawn.markers.size() == straight.lines[0].markers.size());
    const std::optional<plotcore::Point> corner = figure.pixelAt(1.0, 1.0, 0);
    REQUIRE(corner.has_value());
    CHECK(figure.lineAt(corner->x(), corner->y(), 5.0) == -1);
    figure.hover(corner->x() + 3.0, corner->y());
    const plotcore::Scene read = figure.scene();
    REQUIRE(read.reading.valid);
    CHECK(read.reading.y == 3.0);
    // A sample alone between two missing ones is a tread, and marked once.
    const std::vector<double> lone{std::nan(""), 2.0, std::nan(""), 1.0, 1.5};
    plotcore::Figure alone;
    alone.setSize(800, 400, 1.0);
    alone.plot().addLine(lone.data(), static_cast<long long>(lone.size()), "lone");
    alone.setSettings(settings);
    alone.setLineSettings(0, line);
    const plotcore::Scene treads = alone.scene();
    REQUIRE(treads.lines[0].values.size() == 2);
    REQUIRE(treads.lines[0].values[0].size() == 2);
    CHECK(std::abs(treads.lines[0].values[0][0].x() - 1.0) < 1e-9);
    CHECK(std::abs(treads.lines[0].values[0][1].x() - 2.0) < 1e-9);
    CHECK(treads.lines[0].markers.size() == 3);
    // Written into the view, and read back.
    plotcore::Figure other;
    other.plot().addLine(values.data(), static_cast<long long>(values.size()), "steps");
    REQUIRE(other.restore(figure.state()));
    CHECK(other.lineSettings(0).steps);

    // A window between two samples is fitted to what is held through it.
    const std::vector<double> sparse{5.0, 50.0, 6.0};
    plotcore::Figure held;
    held.setSize(800, 400, 1.0);
    held.plot().addLine(sparse.data(), 3, "sparse");
    plotcore::LineSettings stepped;
    stepped.steps = true;
    held.setLineSettings(0, stepped);
    held.setXView(1.2, 2.1);
    const plotcore::Scene fitted = held.scene();
    CHECK(fitted.y.high > 50.0);
    CHECK(fitted.y.low < 6.0);
}

TEST_CASE("a stated window is shown as stated, once the host asks for that")
{
    std::vector<double> values(1000);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(0.01 * static_cast<double>(i));
    }
    plotcore::Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
    // Clipped, as it is by default: never wider than the axis, nor off it.
    figure.setXView(-2000.0, 5000.0);
    CHECK(figure.scene().x.high < 2000.0);
    CHECK(figure.state().find("viewAsStated") == std::string::npos);

    plotcore::FigureSettings settings = figure.settings();
    settings.viewAsStated = true;
    figure.setSettings(settings);
    const double windows[][2] = {{-2000.0, 5000.0}, {950.0, 1900.0}, {4000.0, 4100.0}, {1.0, 1.5}};
    for (const auto& window : windows) {
        CAPTURE(window[0], window[1]);
        figure.setXView(window[0], window[1]);
        const plotcore::Scene scene = figure.scene();
        CHECK(std::abs(scene.x.low - window[0]) < 1e-6);
        CHECK(std::abs(scene.x.high - window[1]) < 1e-6);
        // Written down and read back as it is.
        plotcore::Figure other;
        other.setSize(800, 400, 1.0);
        other.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
        REQUIRE(other.restore(figure.state()));
        CHECK(std::abs(other.scene().x.low - window[0]) < 1e-6);
        CHECK(std::abs(other.scene().x.high - window[1]) < 1e-6);
    }
    // A gesture is clipped all the same: the wheel out stops at the axis.
    figure.setXView(400.0, 500.0);
    figure.wheel(400, 200, -120.0 * 60, {});
    const plotcore::Scene out = figure.scene();
    CHECK(out.x.high - out.x.low < 1100.0);
}

TEST_CASE("a host's ground is the figure's, and the pane's may be another")
{
    const std::vector<double> values{1.0, 2.0, 3.0};
    plotcore::Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), 3, "line");
    const plotcore::Scene before = figure.scene();
    CHECK(figure.state().find("groundColour") == std::string::npos);
    plotcore::FigureSettings settings = figure.settings();
    settings.groundColour = plotcore::Rgba::of(0.1, 0.2, 0.3, 1.0);
    settings.paneColour = plotcore::Rgba::of(0.0, 0.0, 0.4, 1.0);
    figure.setSettings(settings);
    const plotcore::Scene scene = figure.scene();
    CHECK(scene.ground == *settings.groundColour);
    REQUIRE(scene.under.size() == before.under.size() + 1);
    const plotcore::Mark& pane = scene.under.front();
    CHECK(pane.kind == plotcore::Mark::Kind::Box);
    CHECK(pane.fill == *settings.paneColour);
    CHECK(pane.from.x() == scene.area.x);
    CHECK(pane.to.x() == scene.area.x + scene.area.width);
    // Not on a page.
    settings.paper = true;
    figure.setSettings(settings);
    CHECK(figure.scene().under.size() == before.under.size());
    settings.paper = false;
    figure.setSettings(settings);
    plotcore::Figure other;
    REQUIRE(other.restore(figure.state()));
    CHECK(other.settings().paneColour.has_value());
    CHECK(other.settings().groundColour.has_value());
}

TEST_CASE("a side axis stands where its order puts it, and one without an order after those",
          "[figure]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0), ramp(100, 10.0, 1.0), ramp(100, -4.0, 0.5),
                              ramp(100, 3.0, 2.0)});
    for (const int line : {1, 2, 3}) {
        LineSettings own = figure.lineSettings(line);
        own.ownAxis = true;
        figure.setLineSettings(line, own);
    }
    // Left to right, as they stand beside the pane.
    const auto standing = [&] {
        const Scene scene = figure.scene();
        std::vector<SceneAxis> sides = scene.sideAxes;
        std::sort(sides.begin(), sides.end(),
                  [](const SceneAxis& a, const SceneAxis& b) { return a.box.x < b.box.x; });
        std::vector<int> lines;
        for (std::size_t i = 0; i < sides.size(); ++i) {
            if (i > 0) {
                CHECK(sides[i - 1].box.x + sides[i - 1].box.width <= sides[i].box.x + 0.5);
            }
            lines.push_back(sides[i].line);
        }
        return lines;
    };
    CHECK(standing() == std::vector<int>{1, 2, 3});

    const auto order = [&](int line, int at) {
        LineSettings own = figure.lineSettings(line);
        own.axisOrder = at;
        figure.setLineSettings(line, own);
    };
    order(3, 1);
    order(2, 2);
    // Line 1 has no order, and comes after the two that have.
    CHECK(standing() == std::vector<int>{3, 2, 1});

    const std::string saved = figure.state();
    CHECK(saved.find("\"axisOrder\":2") != std::string::npos);
    order(3, 0);
    order(2, 0);
    CHECK(standing() == std::vector<int>{1, 2, 3});
    CHECK(figure.state().find("axisOrder") == std::string::npos);
    REQUIRE(figure.restore(saved));
    CHECK(figure.lineSettings(3).axisOrder == 1);
    CHECK(standing() == std::vector<int>{3, 2, 1});
}

TEST_CASE("lines of one axis group share a side axis and its window", "[figure]")
{
    Figure figure = figureOf({ramp(100, 0.0, 1.0), ramp(100, 10.0, 1.0), ramp(100, -4.0, 0.5)});
    LineSettings first = figure.lineSettings(1);
    first.ownAxis = true;
    first.axisGroup = 1;
    first.axisLabel = "shared";
    figure.setLineSettings(1, first);
    LineSettings second = figure.lineSettings(2);
    second.ownAxis = true;
    second.axisGroup = 1;
    second.axisLabel = "shared";
    figure.setLineSettings(2, second);

    const Scene shared = figure.scene();
    REQUIRE(shared.sideAxes.size() == 1);
    CHECK(shared.sideAxes.front().group == 1);
    CHECK(shared.sideAxes.front().label == "shared");
    CHECK(shared.sideAxes.front().window.low <= -4.0);
    CHECK(shared.sideAxes.front().window.high >= 109.0);
    CHECK(shared.yAxis.box.width > 0.0);
    CHECK(shared.xAxis.box.height > 0.0);

    LineSettings alone = figure.lineSettings(1);
    alone.ownAxis = true;
    alone.axisGroup = 0;
    figure.setLineSettings(1, alone);
    LineSettings other = figure.lineSettings(2);
    other.ownAxis = true;
    other.axisGroup = 0;
    figure.setLineSettings(2, other);
    const Scene split = figure.scene();
    REQUIRE(split.sideAxes.size() == 2);
    CHECK(split.sideAxes[0].line == 1);
    CHECK(split.sideAxes[1].line == 2);
    CHECK(split.sideAxes[0].group == 0);
}

TEST_CASE("a line transform moves the curve and leaves the axis", "[figure]")
{
    Figure figure = figureOf({ramp(80, 0.0, 1.0), ramp(80, 0.0, 1.0)});
    LineSettings side = figure.lineSettings(1);
    side.ownAxis = true;
    side.axisGroup = 1;
    side.axisLabel = "side";
    figure.setLineSettings(1, side);

    const Scene before = figure.scene();
    REQUIRE(before.sideAxes.size() == 1);
    const double axisLow = before.sideAxes.front().window.low;
    const double axisHigh = before.sideAxes.front().window.high;
    const double yBefore = sampleAt(before, 1, 10).y();
    const double xBefore = sampleAt(before, 1, 10).x();

    figure.setLineTransform(1, 1.0, 0.0, 1.0, 20.0);
    const Scene shifted = figure.scene();
    REQUIRE(shifted.sideAxes.size() == 1);
    CHECK(shifted.sideAxes.front().window.low == Approx(axisLow));
    CHECK(shifted.sideAxes.front().window.high == Approx(axisHigh));
    CHECK(sampleAt(shifted, 1, 10).y() < yBefore - 5.0);
    CHECK(figure.lineSettings(1).yOffset == 20.0);

    figure.setLineTransform(1, 1.0, 10.0, 2.0, 0.0);
    const Scene scaled = figure.scene();
    CHECK(sampleAt(scaled, 1, 10).x() > xBefore + 5.0);
    CHECK(figure.lineSettings(1).xOffset == 10.0);
    CHECK(figure.lineSettings(1).yFactor == 2.0);

    figure.resetView();
    CHECK(figure.lineSettings(1).xOffset == 10.0);
    CHECK(figure.lineSettings(1).yFactor == 2.0);

    figure.setLineTransform(1, 0.0, 0.0, 1.0, 0.0);
    CHECK(figure.lineSettings(1).xFactor == 1.0);
    CHECK(figure.lineSettings(1).xOffset == 10.0);

    figure.setLineTransform(1, 1.0, 0.0, 1.0, 0.0);
    CHECK(sampleAt(figure.scene(), 1, 10).y() == Approx(yBefore));
    CHECK(sampleAt(figure.scene(), 1, 10).x() == Approx(xBefore));
}

TEST_CASE("a host's colours are the band's and the readout's, and not on a page")
{
    using plotcore::Mark;
    using plotcore::Rgba;
    const std::vector<double> values{1.0, 3.0, 2.0, 4.0};
    plotcore::Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), 4, "line");
    const auto boxes = [](const plotcore::Scene& scene, const Rgba& fill) {
        return std::count_if(scene.over.begin(), scene.over.end(), [&](const Mark& mark) {
            return mark.kind == Mark::Kind::Box && mark.fill == fill;
        });
    };
    const auto texts = [](const plotcore::Scene& scene, const Rgba& ink) {
        return std::count_if(scene.over.begin(), scene.over.end(), [&](const Mark& mark) {
            return mark.kind == Mark::Kind::Text && mark.text.colour == ink;
        });
    };
    const plotcore::PaneRect a = figure.scene().area;
    figure.press(a.x + 100.0, a.y + 80.0, plotcore::Button::Right, {});
    figure.move(a.x + 400.0, a.y + 240.0, {});
    const plotcore::Scene before = figure.scene();
    REQUIRE(before.band.has_value());
    REQUIRE_FALSE(before.bandLabels.empty());
    CHECK(figure.state().find("bandFillColour") == std::string::npos);
    CHECK(figure.state().find("readoutInkColour") == std::string::npos);

    const Rgba fill = Rgba::of(0.1, 0.2, 0.9, 0.2);
    const Rgba edge = Rgba::of(0.1, 0.2, 0.9, 1.0);
    const Rgba ground = Rgba::of(0.9, 0.8, 0.7, 1.0);
    const Rgba ink = Rgba::of(0.2, 0.1, 0.0, 1.0);
    plotcore::FigureSettings settings = figure.settings();
    settings.bandFillColour = fill;
    settings.bandEdgeColour = edge;
    settings.readoutGroundColour = ground;
    settings.readoutInkColour = ink;
    figure.setSettings(settings);
    const plotcore::Scene scene = figure.scene();
    REQUIRE(scene.band.has_value());
    CHECK(scene.chrome.bandFill == fill);
    const auto band = std::find_if(scene.over.begin(), scene.over.end(), [&](const Mark& mark) {
        return mark.kind == Mark::Kind::Box && mark.fill == fill;
    });
    REQUIRE(band != scene.over.end());
    CHECK(band->stroke == edge);
    const auto labels = static_cast<std::ptrdiff_t>(scene.bandLabels.size());
    CHECK(boxes(scene, ground) >= labels);
    CHECK(texts(scene, ink) >= labels);
    // The reading is on the same ground, and the legend keeps the veil.
    CHECK(scene.chrome.veil == before.chrome.veil);

    settings.paper = true;
    figure.setSettings(settings);
    const plotcore::Scene page = figure.scene();
    CHECK(boxes(page, fill) == 0);
    CHECK(boxes(page, ground) == 0);
    settings.paper = false;
    figure.setSettings(settings);
    plotcore::Figure other;
    REQUIRE(other.restore(figure.state()));
    CHECK(other.settings().bandFillColour.has_value());
    CHECK(other.settings().bandEdgeColour.has_value());
    CHECK(other.settings().readoutGroundColour.has_value());
    CHECK(other.settings().readoutInkColour.has_value());
}

TEST_CASE("numbers have a decimal comma where the host asks for it", "[figure]")
{
    // The same figure twice, one with the comma: every text of its scene is
    // the other's with commas for its points, and nothing else is another.
    const auto plain = [](std::string text) {
        std::replace(text.begin(), text.end(), ',', '.');
        return text;
    };
    const std::vector<double> values{0.125, 0.5, 2.25, 0.75};
    for (const bool clock : {false, true}) {
        for (const bool log : {false, true}) {
            Figure point;
            Figure comma;
            for (Figure* figure : {&point, &comma}) {
                figure->setSize(900, 500, 1.0);
                figure->plot().addLine(values.data(), 4, "v1.5");
                figure->plot().setLineIndexAxis(0, 0.0, 0.05);
                FigureSettings settings = figure->settings();
                settings.xClock = clock;
                settings.yLog = log;
                settings.grid = GridMode::Dense;
                settings.minorNumbers = true;
                settings.colourBar = true;
                settings.colourLow = 0.25;
                settings.colourHigh = 0.75;
                settings.yLabel = "a.b";
                settings.decimalComma = figure == &comma;
                figure->setSettings(settings);
            }
            SceneRequest request;
            request.reading = PinnedSample{0, 0.05, 0.5};
            const Scene a = point.scene(request);
            const Scene b = comma.scene(request);
            std::vector<std::string> pointed;
            std::vector<std::string> written;
            for (const auto& [scene, into] : {std::pair{&a, &pointed}, std::pair{&b, &written}}) {
                for (const auto* marks : {&scene->under, &scene->over}) {
                    for (const Mark& mark : *marks) {
                        if (mark.kind == Mark::Kind::Text) {
                            into->push_back(mark.text.text);
                        }
                    }
                }
            }
            REQUIRE(pointed.size() == written.size());
            int commas = 0;
            for (std::size_t i = 0; i < written.size(); ++i) {
                CHECK(plain(written[i]) == plain(pointed[i]));
                commas += written[i].find(',') != std::string::npos ? 1 : 0;
                // What the host named is as it named it.
                if (pointed[i].find("a.b") != std::string::npos ||
                    pointed[i].find("v1.5") != std::string::npos) {
                    CHECK(written[i] == pointed[i]);
                }
                else {
                    CHECK(written[i].find('.') == std::string::npos);
                }
            }
            CHECK(commas > 2);
            CHECK(b.reading.yText == "0,500000");
            CHECK(b.reading.xText == (clock ? "0,05 s" : "0,050000"));
            CHECK(comma.xNumber(0.05) != point.xNumber(0.05));
            CHECK(plain(comma.textOn(FigureAxis::Y, 0.5, 0.0, 1.0)) ==
                  point.textOn(FigureAxis::Y, 0.5, 0.0, 1.0));
        }
    }

    // A host's own ticks are what the host wrote.
    Figure named;
    named.setSize(900, 500, 1.0);
    named.plot().addLine(values.data(), 2, "a");
    FigureSettings settings = named.settings();
    settings.decimalComma = true;
    named.setSettings(settings);
    named.setTicks(FigureAxis::X, {0.0, 1.0}, {"v1.0", "v1.1"});
    CHECK(named.scene().xAxis.ticks.texts.at(1).text == "v1.1");

    // Off until set, kept with a view, and off again in one without it.
    Figure other;
    CHECK(other.state().find("decimalComma") == std::string::npos);
    const std::string kept = named.state();
    REQUIRE(kept.find("\"decimalComma\":true") != std::string::npos);
    other.restore(kept);
    CHECK(other.settings().decimalComma);
    other.restore(Figure().state());
    CHECK_FALSE(other.settings().decimalComma);
}

TEST_CASE("a line can be coloured by what it is at", "[figure]")
{
    const Rgba blue = Rgba::of(0.0, 0.0, 1.0);
    const Rgba red = Rgba::of(1.0, 0.0, 0.0);
    const Rgba green = Rgba::of(0.0, 1.0, 0.0);
    // Up in one segment, and down in one.
    Figure figure = figureOf({{0.0, 100.0, 0.0}});
    figure.setViewRange(0.0, 2.0, 0.0, 100.0);
    const Scene plain = figure.scene();
    CHECK(figure.state().find("valueColours") == std::string::npos);
    CHECK(plain.lines[0].shades.empty());

    LineSettings line = figure.lineSettings(0);
    line.valueColours = {{20.0, blue}, {60.0, green}, {80.0, red}};
    figure.setLineSettings(0, line);
    const Scene scene = figure.scene();
    const DrawnLine& drawn = scene.lines[0];
    const PaneRect area = scene.area;
    const auto heightOf = [&](double value) {
        return area.y + (1.0 - value / 100.0) * area.height;
    };

    SECTION("at each value's height in its colour, mixed between two, and cut at each")
    {
        REQUIRE(drawn.shades.size() == 3);
        CHECK_FALSE(drawn.shadesAcross);
        CHECK(drawn.shades[0].at == Approx(heightOf(80.0)));
        CHECK(drawn.shades[0].colour == red);
        CHECK(drawn.shades[2].at == Approx(heightOf(20.0)));
        CHECK(shadeAt(drawn.shades, heightOf(95.0)) == red);
        CHECK(shadeAt(drawn.shades, heightOf(5.0)) == blue);
        const Rgba between = shadeAt(drawn.shades, heightOf(40.0));
        CHECK(between.blue == Approx(0.5));
        CHECK(between.green == Approx(0.5));
        // Three samples, and a corner where each of two segments is at one of
        // the three values.
        REQUIRE(drawn.runs.size() == 1);
        REQUIRE(drawn.runs[0].size() == 9);
        CHECK(drawn.runs[0][1].y() == Approx(heightOf(20.0)));
        CHECK(drawn.runs[0][1].x() == Approx(area.x + 0.1 * area.width));
        CHECK(drawn.runs[0][5].y() == Approx(heightOf(80.0)));
        // Nothing else about it changes.
        CHECK(drawn.colour == plain.lines[0].colour);
        CHECK(scene.area.x == plain.area.x);
        CHECK(scene.area.width == plain.area.width);
    }

    SECTION("no further than the pane, which is in what is mixed at its edges")
    {
        figure.setViewRange(0.0, 2.0, 30.0, 50.0);
        const Scene close = figure.scene();
        const std::vector<Shade>& shades = close.lines[0].shades;
        REQUIRE(shades.size() == 2);
        CHECK(shades[0].at == Approx(close.area.y));
        CHECK(shades[0].colour.green == Approx(0.75));
        CHECK(shades[1].at == Approx(close.area.y + close.area.height));
        CHECK(shades[1].colour.green == Approx(0.25));
        figure.setViewRange(0.0, 2.0, 90.0, 95.0);
        REQUIRE(figure.scene().lines[0].shades.size() == 1);
        CHECK(figure.scene().lines[0].shades[0].colour == red);
    }

    SECTION("across a flipped pane")
    {
        FigureSettings settings = figure.settings();
        settings.flipped = true;
        figure.setSettings(settings);
        const Scene flipped = figure.scene();
        const DrawnLine& on = flipped.lines[0];
        REQUIRE(on.shades.size() == 3);
        CHECK(on.shadesAcross);
        CHECK(on.shades[0].colour == blue);
        CHECK(on.shades[2].colour == red);
        CHECK(on.shades[0].at < on.shades[1].at);
        CHECK(on.runs[0].size() == 9);
    }

    SECTION("on a logarithmic axis, where a value has its place")
    {
        FigureSettings settings = figure.settings();
        settings.yLog = true;
        figure.setSettings(settings);
        line.valueColours = {{-5.0, green}, {1.0, blue}, {100.0, red}};
        figure.setLineSettings(0, line);
        figure.setViewRange(0.0, 2.0, 1.0, 100.0);
        const Scene log = figure.scene();
        const std::vector<Shade>& shades = log.lines[0].shades;
        REQUIRE(shades.size() == 2);
        // Ten is as far from one as from a hundred, wherever the view has it.
        const double up = std::log(10.0 / log.y.low) / std::log(log.y.high / log.y.low);
        const Rgba ten = shadeAt(shades, log.area.y + (1.0 - up) * log.area.height);
        CHECK(ten.red == Approx(0.5));
        CHECK(ten.blue == Approx(0.5));
    }

    SECTION("each of its marks in the colour it is at")
    {
        FigureSettings settings = figure.settings();
        settings.markers = true;
        figure.setSettings(settings);
        const DrawnLine marked = figure.scene().lines[0];
        REQUIRE(marked.markers.size() == 3);
        REQUIRE(marked.markerColours.size() == 3);
        CHECK(marked.markerColours[0] == blue);
        CHECK(marked.markerColours[1] == red);
    }

    SECTION("only by values that rise")
    {
        line.valueColours = {{20.0, blue}, {20.0, red}};
        figure.setLineSettings(0, line);
        CHECK(figure.scene().lines[0].shades.empty());
        line.valueColours = {{20.0, blue}, {std::numeric_limits<double>::infinity(), red}};
        figure.setLineSettings(0, line);
        CHECK(figure.scene().lines[0].shades.empty());
    }

    SECTION("written into a view and read back")
    {
        line.valueBar = true;
        line.casing = Rgba::of(0.0, 0.0, 0.0, 0.4);
        line.casingWidth = 0.75;
        figure.setLineSettings(0, line);
        Figure other = figureOf({{0.0, 100.0, 0.0}});
        REQUIRE(other.restore(figure.state()));
        const LineSettings back = other.lineSettings(0);
        CHECK(back.valueColours == line.valueColours);
        CHECK(back.valueBar);
        CHECK(back.casingWidth == 0.75);
        CHECK(back.casing.alpha == Approx(0.4).margin(0.01));
    }
}

TEST_CASE("a line's colours by value are a bar beside the numbers of its axis", "[figure]")
{
    const Rgba blue = Rgba::of(0.0, 0.0, 1.0);
    const Rgba red = Rgba::of(1.0, 0.0, 0.0);
    Figure figure = figureOf({ramp(50, 0.0, 2.0), ramp(50, 10.0, 1.0), ramp(50, 0.0, 1.0)});
    figure.setViewRange(0.0, 49.0, 0.0, 100.0);
    const Scene plain = figure.scene();
    const auto boxesLeftOf = [](const Scene& scene, double from, double to) {
        std::vector<Mark> out;
        for (const Mark& mark : scene.over) {
            if (mark.kind == Mark::Kind::Box && mark.fillTo.alpha > 0.0 && mark.from.x() >= from &&
                mark.to.x() <= to) {
                out.push_back(mark);
            }
        }
        return out;
    };
    const auto numbersRight = [](const Scene& scene) {
        double right = 0.0;
        for (const Mark& mark : scene.over) {
            if (mark.kind == Mark::Kind::Text && mark.text.across == TextItem::Align::End) {
                right = std::max(right, mark.text.at.x());
            }
        }
        return right;
    };

    LineSettings line = figure.lineSettings(0);
    line.valueColours = {{25.0, blue}, {75.0, red}};
    line.valueBar = true;
    figure.setLineSettings(0, line);
    const FigureStyle& style = figure.style();

    SECTION("between the numbers and the pane, as tall as it")
    {
        const Scene scene = figure.scene();
        const double wide = style.valueBarWidth + style.gapXS;
        CHECK(scene.area.x == Approx(plain.area.x + wide));
        const std::vector<Mark> bar = boxesLeftOf(scene, 0.0, scene.area.x);
        REQUIRE(bar.size() == 3);
        CHECK(bar.front().from.y() == Approx(scene.area.y));
        CHECK(bar.back().to.y() >= scene.area.y + scene.area.height);
        // One colour above the highest value, one below the lowest, and from
        // the one to the other between them, where the axis has those values.
        CHECK(bar[0].fill == red);
        CHECK(bar[0].fillTo == red);
        CHECK(bar[1].from.y() == Approx(scene.area.y + 0.25 * scene.area.height).margin(1.0));
        CHECK(bar[2].fill == blue);
        CHECK(numbersRight(scene) == Approx(scene.area.x - style.gapS - wide));
        CHECK(numbersRight(plain) == Approx(plain.area.x - style.gapS));
    }

    SECTION("one for lines of the same colours, and one each for others")
    {
        figure.setLineSettings(1, line);
        CHECK(boxesLeftOf(figure.scene(), 0.0, figure.scene().area.x).size() == 3);
        LineSettings other = line;
        other.valueColours = {{0.0, red}, {100.0, blue}};
        figure.setLineSettings(2, other);
        const Scene scene = figure.scene();
        CHECK(scene.area.x == Approx(plain.area.x + 2.0 * (style.valueBarWidth + style.gapXS)));
        CHECK(boxesLeftOf(scene, 0.0, scene.area.x).size() == 4);
    }

    SECTION("in place of the rule of an axis of its own")
    {
        line.ownAxis = true;
        figure.setLineSettings(0, line);
        const Scene scene = figure.scene();
        CHECK(boxesLeftOf(scene, scene.area.x, scene.width).empty());
        CHECK(boxesLeftOf(scene, 0.0, scene.area.x).size() >= 1);
        REQUIRE(drawnOf(scene, 0).shades.size() >= 2);
    }

    SECTION("not where the axis is not numbered")
    {
        FigureSettings settings = figure.settings();
        settings.frame = FrameKind::Bare;
        figure.setSettings(settings);
        const Scene bare = figure.scene();
        CHECK(boxesLeftOf(bare, 0.0, bare.width).empty());
        CHECK_FALSE(bare.lines[0].shades.empty());
    }
}

TEST_CASE("a line drawn as bars is coloured as its stroke is", "[figure]")
{
    Figure figure = figureOf({walk(200000)});
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    figure.setSettings(settings);
    const Scene plain = figure.scene();
    REQUIRE_FALSE(plain.lines[0].bars.empty());
    const Span y = plain.lines[0].y;
    LineSettings line = figure.lineSettings(0);
    const double third = (y.high - y.low) / 3.0;
    line.valueColours = {{y.low + third, Rgba::of(0.0, 0.0, 1.0)},
                         {y.low + 2.0 * third, Rgba::of(1.0, 0.0, 0.0)}};
    figure.setLineSettings(0, line);
    const Scene scene = figure.scene();
    const DrawnLine& drawn = scene.lines[0];
    REQUIRE(drawn.shades.size() == 2);
    const auto covered = [](const std::vector<Point>& bars) {
        double sum = 0.0;
        for (std::size_t c = 0; c + 1 < bars.size(); c += 2) {
            sum += (bars[c + 1].x() - bars[c].x()) * (bars[c + 1].y() - bars[c].y());
        }
        return sum;
    };
    CHECK(drawn.bars.size() >= plain.lines[0].bars.size());
    CHECK(covered(drawn.bars) == Approx(covered(plain.lines[0].bars)));
    // No bar reaches from one side of a change of colour to the other.
    for (const Shade& shade : drawn.shades) {
        for (std::size_t c = 0; c + 1 < drawn.bars.size(); c += 2) {
            const bool over = drawn.bars[c].y() < shade.at - 1.0;
            const bool under = drawn.bars[c + 1].y() > shade.at + 1.0;
            REQUIRE_FALSE((over && under));
        }
    }
}

TEST_CASE("an edge around folded bars reaches past their sides as well as their ends", "[figure][bars]")
{
    Barred barred(walk(40000));
    LineSettings line = barred.figure.lineSettings(barred.line);
    line.casing = Rgba::of(1.0, 1.0, 1.0);
    line.casingWidth = 0.75;
    barred.figure.setLineSettings(barred.line, line);
    const Scene scene = barred.figure.scene();
    REQUIRE(scene.lines.size() == 2);
    const DrawnLine& edge = scene.lines[0];
    const DrawnLine& drawn = scene.lines[1];
    REQUIRE(edge.casing);
    REQUIRE_FALSE(drawn.casing);
    REQUIRE(edge.bars.size() == drawn.bars.size());
    REQUIRE(drawn.bars.size() >= 4);
    CHECK(edge.bars.front().x() < drawn.bars.front().x());
    CHECK(edge.bars[1].x() > drawn.bars[1].x());
    CHECK(edge.bars.front().y() < drawn.bars.front().y());
    CHECK(edge.bars[1].y() > drawn.bars[1].y());
    CHECK(edge.bars.back().x() > drawn.bars.back().x());
}

TEST_CASE("an edge around a line is the line again, wider and under it", "[figure]")
{
    Figure figure = figureOf({{0.0, 4.0, 1.0}, {3.0, 2.0, 1.0}});
    LineSettings line = figure.lineSettings(1);
    line.casing = Rgba::of(1.0, 1.0, 1.0);
    line.casingWidth = 0.5;
    line.width = 2.5;
    figure.setLineSettings(1, line);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 3);
    const DrawnLine& edge = scene.lines[1];
    const DrawnLine& drawn = scene.lines[2];
    CHECK_FALSE(scene.lines[0].casing);
    CHECK(edge.casing);
    CHECK_FALSE(drawn.casing);
    CHECK(edge.line == 1);
    CHECK(drawn.line == 1);
    CHECK(edge.width == Approx(3.5));
    CHECK(drawn.width == Approx(2.5));
    CHECK(edge.colour == line.casing);
    CHECK(edge.runs == drawn.runs);
    CHECK(edge.markers.empty());
    CHECK(edge.triangles.size() == drawn.triangles.size());
}

TEST_CASE("an edge around a line with markers has those markers, larger", "[figure]")
{
    Figure figure = figureOf({{0.0, 4.0, 1.0}, {3.0, 2.0, 1.0}});
    FigureSettings settings = figure.settings();
    settings.markers = true;
    figure.setSettings(settings);
    LineSettings line = figure.lineSettings(1);
    line.casing = Rgba::of(1.0, 1.0, 1.0);
    line.casingWidth = 0.5;
    figure.setLineSettings(1, line);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 3);
    const DrawnLine& edge = scene.lines[1];
    const DrawnLine& drawn = scene.lines[2];
    REQUIRE(edge.casing);
    REQUIRE_FALSE(drawn.casing);
    REQUIRE_FALSE(drawn.markers.empty());
    CHECK(edge.markers == drawn.markers);
    CHECK(edge.markerRadius == Approx(drawn.markerRadius + 0.5));
    CHECK(edge.colour == line.casing);
}

TEST_CASE("many lines drawn at once are the lines drawn one after another", "[figure][parallel]")
{
    // Whether a source says its lines may be asked about at once is all the
    // two figures differ in.
    struct OneByOne : Plot
    {
        [[nodiscard]] bool concurrent(int) const override { return false; }
    };
    constexpr int kLines = 60;
    constexpr long long kLong = 30000;
    OneByOne apart;
    Figure one;
    Figure many;
    one.setSource(&apart);
    const std::vector<double> time = [] {
        std::vector<double> out = ramp(kLong, 0.0, 1.0);
        for (long long i = kLong / 2; i < kLong; ++i) {
            out[static_cast<std::size_t>(i)] += 500.0;
        }
        return out;
    }();
    for (int k = 0; k < kLines; ++k) {
        const std::vector<double> values = walk(k % 7 == 0 ? 90 : kLong, 200 + 31 * k);
        for (Plot* plot : {static_cast<Plot*>(&apart), &many.plot()}) {
            const int line = plot->addLine(values.data(), static_cast<long long>(values.size()),
                                           "line " + std::to_string(k));
            if (k % 3 == 0) {
                plot->setLineTime(line, time.data(), kLong);
            }
        }
        LineSettings own;
        own.steps = k % 4 == 0;
        own.ownAxis = k % 11 == 0;
        if (k % 5 == 0) {
            own.valueColours = {{-50.0, Rgba::of(0.0, 0.0, 1.0, 1.0)},
                                {300.0, Rgba::of(1.0, 0.0, 0.0, 1.0)}};
            own.casingWidth = 0.75;
            own.casing = Rgba::of(1.0, 1.0, 1.0, 0.4);
        }
        one.setLineSettings(k, own);
        many.setLineSettings(k, own);
    }
    REQUIRE(many.plot().concurrent(0));

    for (const LineDrawing drawing :
         {LineDrawing::Adaptive, LineDrawing::Bars, LineDrawing::Stroke}) {
        for (Figure* figure : {&one, &many}) {
            figure->setSize(900, 500, 1.5);
            FigureSettings settings = figure->settings();
            settings.drawing = drawing;
            figure->setSettings(settings);
        }
        // Whole, closer, and moved by a little, which goes by what was drawn
        // before it.
        for (const Span x : {Span{0.0, 30500.0}, Span{14000.0, 15900.0}, Span{14013.0, 15913.0},
                             Span{40.0, 130.0}}) {
            one.setXView(x.low, x.high);
            many.setXView(x.low, x.high);
            const Scene a = one.scene();
            const Scene b = many.scene();
            REQUIRE(a.lines.size() == b.lines.size());
            REQUIRE(a.lines.size() >= static_cast<std::size_t>(kLines));
            REQUIRE(a.legend.size() == b.legend.size());
            for (std::size_t k = 0; k < a.lines.size(); ++k) {
                const DrawnLine& p = a.lines[k];
                const DrawnLine& q = b.lines[k];
                CHECK(p.line == q.line);
                CHECK(p.casing == q.casing);
                CHECK(p.colour == q.colour);
                CHECK(p.width == q.width);
                CHECK(p.y.low == q.y.low);
                CHECK(p.y.high == q.y.high);
                // Not shown when they differ: thousands of points.
                CHECK((p.runs == q.runs));
                CHECK((p.bars == q.bars));
                CHECK((p.triangles == q.triangles));
                CHECK((p.markers == q.markers));
                CHECK((p.shades.size() == q.shades.size()));
            }
            for (std::size_t k = 0; k < a.legend.size(); ++k) {
                CHECK(a.legend[k].name == b.legend[k].name);
                CHECK(a.legend[k].line == b.legend[k].line);
            }
        }
    }
    CHECK(many.plot().columnsFolded() == apart.columnsFolded());
}

TEST_CASE("a pointer in a filled bar reads that line, on its nearer envelope", "[figure][adaptive]")
{
    // A dense noisy line fills the pane; a quiet line runs through the middle.
    // The nearest sample of the quiet line can sit closer to a point in the
    // fill than either edge of the noisy envelope.
    Figure figure = figureOf({noisy(8000, 40.0), ramp(8000, 0.0, 0.0)});
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Adaptive;
    settings.cursor = true;
    settings.legend = false;
    figure.setSettings(settings);
    const Scene drawn = figure.scene();
    const DrawnLine& filled = drawnOf(drawn, 0);
    REQUIRE(filled.bars.size() >= 4);
    const Point& top = filled.bars[filled.bars.size() / 2];
    const Point& foot = filled.bars[filled.bars.size() / 2 + 1];
    const double midX = (top.x() + foot.x()) / 2.0;
    const double midY = (top.y() + foot.y()) / 2.0;
    REQUIRE(std::abs(foot.y() - top.y()) > 16.0);

    figure.hover(midX, midY);
    const Reading reading = figure.scene().reading;
    REQUIRE(reading.valid);
    CHECK(reading.line == 0);
    const double toTop = std::abs(reading.at.y() - std::min(top.y(), foot.y()));
    const double toFoot = std::abs(reading.at.y() - std::max(top.y(), foot.y()));
    CHECK(std::min(toTop, toFoot) < 2.0);

    const std::optional<Picked> picked = figure.pointAt(midX, midY, 8.0);
    REQUIRE(picked.has_value());
    CHECK(picked->line == 0);
}

TEST_CASE("what is read in a filled bar is the sample at its mark, the low one below and the high "
          "one above",
          "[figure][adaptive]")
{
    // The sample nearest along x was read at the edge, whatever its height:
    // the golden script had the mark on a band's lower edge and the number of
    // its top, 100 where -100 was drawn.
    Figure figure = figureOf({noisy(8000, 40.0)});
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Adaptive;
    settings.cursor = true;
    settings.legend = false;
    figure.setSettings(settings);
    const Scene drawn = figure.scene();
    const DrawnLine& filled = drawnOf(drawn, 0);
    REQUIRE(filled.bars.size() >= 4);
    const Point& a = filled.bars[filled.bars.size() / 2];
    const Point& b = filled.bars[filled.bars.size() / 2 + 1];
    const double midX = (a.x() + b.x()) / 2.0;
    const double top = std::min(a.y(), b.y());
    const double foot = std::max(a.y(), b.y());
    REQUIRE(foot - top > 16.0);

    const auto readAt = [&](double y) {
        figure.hover(midX, y);
        const Reading reading = figure.scene().reading;
        REQUIRE(reading.valid);
        REQUIRE(reading.element >= 0);
        // The number is the number of the place the mark is at.
        const std::optional<Point> there = figure.pixelAt(reading.x, reading.y, 0);
        REQUIRE(there.has_value());
        CHECK(there->x() == Catch::Approx(reading.at.x()).margin(1e-6));
        CHECK(there->y() == Catch::Approx(reading.at.y()).margin(1e-6));
        const std::optional<Picked> picked = figure.pointAt(midX, y, 8.0);
        REQUIRE(picked.has_value());
        CHECK(picked->element == reading.element);
        return reading;
    };
    const Reading low = readAt(foot - 3.0);
    const Reading high = readAt(top + 3.0);
    CHECK(low.y < high.y);
    CHECK(std::abs(low.at.y() - foot) < 2.0);
    CHECK(std::abs(high.at.y() - top) < 2.0);
    CHECK(low.element != high.element);
}

namespace {

/// A figure whose pane is `columns` wide, over `values`.
Figure figureAcross(const std::vector<double>& values, double columns)
{
    Figure figure = figureOf({values}, columns + 60.0, 600.0);
    double width = columns + 60.0;
    for (int i = 0; i < 8 && figure.scene().area.width != columns; ++i) {
        width += columns - figure.scene().area.width;
        figure.setSize(width, 600.0);
    }
    REQUIRE(figure.scene().area.width == columns);
    return figure;
}

/// Every point of the line's stroke, in the order it is drawn.
std::vector<Point> strokeOf(const Scene& scene)
{
    std::vector<Point> points;
    for (const auto& run : drawnOf(scene, 0).runs) {
        points.insert(points.end(), run.begin(), run.end());
    }
    return points;
}

} // namespace

TEST_CASE("spikes two columns apart are each drawn to the foot between them", "[figure][fold]")
{
    // The egui demo's walk, flat so that nothing here is random: a million
    // samples with one standing out every 997th. At 532 elements a column a
    // spike comes every 1.9 columns. The run was folded in buckets of up to
    // two columns -- here the whole line's summary, 2.4 columns a bucket --
    // and a bucket is two points, its least and its greatest in the order
    // they came: a quarter of the spikes were gone, and 79 of the rest were
    // joined peak to peak, a plateau where the line was at its foot.
    std::vector<double> values(1'000'000, 0.0);
    for (std::size_t i = 996; i < values.size(); i += 997) {
        values[i] = 500.0;
    }
    Figure figure = figureAcross(values, 770.0);
    const double span = 409446.0;
    figure.setXView(500000.0 - span / 2.0, 500000.0 + span / 2.0);
    const Scene scene = figure.scene();
    const std::vector<Point> stroke = strokeOf(scene);
    REQUIRE(stroke.size() > 2);

    const auto [top, foot] = std::minmax_element(
        stroke.begin(), stroke.end(), [](const Point& a, const Point& b) { return a.y() < b.y(); });
    const double middle = (top->y() + foot->y()) / 2.0;
    int peaks = 0;
    int joined = 0;
    double widest = 0.0;
    for (std::size_t i = 0; i < stroke.size(); ++i) {
        const bool high = stroke[i].y() < middle;
        peaks += high ? 1 : 0;
        if (i > 0 && high && stroke[i - 1].y() < middle) {
            ++joined;
            widest = std::max(widest, std::abs(stroke[i].x() - stroke[i - 1].x()));
        }
    }
    // Every spike in the window, and none run into the next: two in one
    // bucket are a column apart at most, which no eye tells from one.
    CHECK(peaks >= static_cast<int>(span / 997.0) - 1);
    CHECK(joined <= 2);
    CHECK(widest <= 1.0);
}

TEST_CASE("a run of exactly two buckets a column is drawn as it was folded", "[figure][fold]")
{
    // A pane 768 wide is twelve of kColumnQuantum, so its columns are the
    // source's. At 256 elements a column a bucket is 128, four values a
    // column -- and the values at the run's ends made it a handful more than
    // the projection draws value for value, so it folded them again, eight to
    // a bucket: buckets two columns wide at 256.0 and one at 256.1.
    std::vector<double> values(1 << 20);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(static_cast<double>(i) * 0.37) * (1.0 + static_cast<double>(i % 211));
    }
    Figure figure = figureAcross(values, 768.0);
    for (const double perColumn : {128.0, 255.9, 256.0, 256.1, 300.0, 512.0}) {
        INFO(perColumn << " elements a column");
        figure.setXView(300000.0, 300000.0 + perColumn * 768.0);
        const std::size_t points = strokeOf(figure.scene()).size();
        // Two points a bucket, and a bucket no wider than a column.
        CHECK(points >= 2 * 768);
        CHECK(points <= 4 * 768 + 8);
    }
}

TEST_CASE("what is read is a sample of the line: its own x, and the y it has there",
          "[figure][adaptive][fold]")
{
    // What is drawn is rounded to the device, a bar a column and a mark a
    // pixel. What is read is not: the number beside the pointer is a value
    // the line has, at the x it is said to have it at, however many samples a
    // column stands for and whichever bucket the summary folded it into.
    std::vector<double> values(1'000'000);
    std::uint32_t state = 12345;
    for (std::size_t i = 0; i < values.size(); ++i) {
        state = state * 1103515245u + 12345u;
        values[i] = static_cast<double>((state >> 16) & 0x7fff) / 327.67 - 50.0;
        if (i % 997 == 996) {
            values[i] += 500.0;
        }
    }
    Figure figure = figureAcross(values, 770.0);
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Adaptive;
    settings.cursor = true;
    settings.legend = false;
    figure.setSettings(settings);

    int read = 0;
    for (const double span : {1'000'000.0, 409'446.0, 197'120.0, 98'560.0, 30'000.0, 3'000.0, 300.0}) {
        INFO(span << " samples across the pane");
        figure.setXView(500'000.0 - span / 2.0, 500'000.0 + span / 2.0);
        const Scene drawn = figure.scene();
        const PaneRect area = drawn.area;
        for (double px = area.x + 3.0; px < area.x + area.width; px += 23.0) {
            for (const double part : {0.05, 0.3, 0.5, 0.7, 0.95}) {
                figure.hover(px, area.y + area.height * part);
                const Reading reading = figure.scene().reading;
                if (!reading.valid) {
                    continue;
                }
                REQUIRE(reading.element >= 0);
                REQUIRE(reading.element < static_cast<long long>(values.size()));
                ++read;
                CHECK(reading.x == static_cast<double>(reading.element));
                CHECK(reading.y == values[static_cast<std::size_t>(reading.element)]);
                // And it is the sample under the pointer, to the column.
                const double perColumn = span / area.width;
                const double under = 500'000.0 - span / 2.0 + (px - area.x) * perColumn;
                CHECK(std::abs(reading.x - under) <= std::max(2.0 * perColumn, 8.0));
            }
        }
    }
    CHECK(read > 500);
}
