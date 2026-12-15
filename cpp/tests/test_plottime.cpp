// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

// A time base held in stretches, against the values it was made from: every
// element given back to the bit, every bisection the bisection of the values,
// and a line drawn against it drawn at its elements' own times.

#include "plotcore/Figure.hpp"
#include "plotcore/Plot.hpp"
#include "plotcore/TimeBase.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <vector>

using namespace plotcore;

namespace {

bool same(double a, double b)
{
    return std::memcmp(&a, &b, sizeof a) == 0;
}

/// A solver's time base: a step added to the time it has, changed now and
/// then, with a few steps between that belong to no stretch.
std::vector<double> adaptive(long long count, double direction = 1.0)
{
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(count));
    const double steps[] = {1e-3, 2.5e-4, 1e-3 / 3.0, 4e-3};
    double at = 0.3 * direction;
    long long stretch = 0;
    while (static_cast<long long>(out.size()) < count) {
        const double step = direction * steps[stretch % 4];
        const long long length = 20000 + 7919 * (stretch % 5);
        for (long long k = 0; k < length && static_cast<long long>(out.size()) < count; ++k) {
            out.push_back(at);
            at += step;
        }
        // Three steps of their own before the next stretch.
        for (int k = 1; k <= 3 && static_cast<long long>(out.size()) < count; ++k) {
            at += step * (1.0 + 0.1 * k);
            out.push_back(at);
        }
        ++stretch;
    }
    return out;
}

/// A time base computed rather than added up, as numpy's arange makes one:
/// the same step, rounded differently at each element.
std::vector<double> computed(long long count, double from, double step)
{
    std::vector<double> out(static_cast<std::size_t>(count));
    for (long long k = 0; k < count; ++k) {
        out[static_cast<std::size_t>(k)] = from + static_cast<double>(k) * step;
    }
    return out;
}

/// The bisection the values held whole were asked.
long long beforeIn(const std::vector<double>& time, long long count, bool ascending, double x)
{
    long long low = 0;
    long long high = count;
    while (low < high) {
        const long long mid = low + (high - low) / 2;
        const double t = time[static_cast<std::size_t>(mid)];
        if (ascending ? t < x : t >= x) {
            low = mid + 1;
        }
        else {
            high = mid;
        }
    }
    return low;
}

} // namespace

TEST_CASE("a time base even in pieces is held as its stretches and gives back every element")
{
    const std::vector<double> time = adaptive(400000);
    const TimeBase held(time.data(), static_cast<long long>(time.size()));
    REQUIRE(held.size() == static_cast<long long>(time.size()));
    CHECK(held.data() == nullptr);
    CHECK(held.evenStretches() >= 10);
    // A few doubles a stretch and the steps between, for four hundred
    // thousand: under a thousandth.
    CHECK(held.doubles() * 1000 < static_cast<long long>(time.size()));
    long long differ = 0;
    for (std::size_t i = 0; i < time.size(); ++i) {
        differ += same(held.at(static_cast<long long>(i)), time[i]) ? 0 : 1;
    }
    CHECK(differ == 0);
    CHECK(held.sorted());
    CHECK(held.ascending());
    CHECK(std::isnan(held.at(-1)));
    CHECK(std::isnan(held.at(held.size())));
}

TEST_CASE("a time base computed at each element is held as a line and a nudge an element")
{
    // From an element past the first, the step from one element to the next
    // is not the step it was computed with, so no stretch is even; each is
    // within an ulp or two of a line.
    const std::vector<double> time = computed(300000, -12.5, 1e-4);
    const TimeBase held(time.data(), static_cast<long long>(time.size()));
    REQUIRE(held.data() == nullptr);
    CHECK(held.nudgedStretches() >= 1);
    // A byte an element, and a little: an eighth of the values.
    CHECK(held.doubles() * 7 < static_cast<long long>(time.size()));
    long long differ = 0;
    for (std::size_t i = 0; i < time.size(); ++i) {
        differ += same(held.at(static_cast<long long>(i)), time[i]) ? 0 : 1;
    }
    CHECK(differ == 0);
    const auto extent = held.extent(held.size());
    REQUIRE(extent.has_value());
    CHECK(same(extent->low, time.front()));
    CHECK(same(extent->high, time.back()));
}

TEST_CASE("a time base of no even stretch is held whole, as its values")
{
    std::vector<double> time(5000);
    unsigned state = 7;
    double at = 0.0;
    for (double& t : time) {
        state = state * 1103515245u + 12345u;
        at += 0.5 + static_cast<double>((state >> 16) & 0x7fff) / 32767.0;
        t = at;
    }
    const TimeBase held(time.data(), static_cast<long long>(time.size()));
    REQUIRE(held.data() != nullptr);
    CHECK(held.evenStretches() == 0);
    CHECK(held.doubles() == static_cast<long long>(time.size()));
    CHECK(std::equal(time.begin(), time.end(), held.data()));
}

TEST_CASE("a bisection of the stretches is the bisection of the values, either way they run")
{
    for (const double direction : {1.0, -1.0, 2.0}) {
        // Added up either way, and computed.
        const std::vector<double> time =
            direction == 2.0 ? computed(150000, 3.0, 7e-5) : adaptive(150000, direction);
        const TimeBase held(time.data(), static_cast<long long>(time.size()));
        REQUIRE(held.data() == nullptr);
        REQUIRE(held.sorted());
        REQUIRE(held.ascending() == (direction > 0.0));
        const auto n = static_cast<long long>(time.size());
        long long differ = 0;
        long long asked = 0;
        for (const long long count : {n, n / 3, 17LL, 0LL}) {
            for (long long i = 0; i < n; i += 97) {
                const double t = time[static_cast<std::size_t>(i)];
                // At an element, a hair either side of it, and between two.
                for (const double x : {t, std::nextafter(t, -1e300), std::nextafter(t, 1e300),
                                       t + 0.5 * direction * 1e-4}) {
                    ++asked;
                    differ += held.before(count, x) != beforeIn(time, count, held.ascending(), x);
                }
            }
            for (const double x : {-1e9, 1e9, std::numeric_limits<double>::quiet_NaN()}) {
                ++asked;
                differ += held.before(count, x) != beforeIn(time, count, held.ascending(), x);
            }
        }
        CHECK(asked > 10000);
        CHECK(differ == 0);
    }
}

TEST_CASE("a time base's extent and least value above zero are its values'")
{
    for (const double direction : {1.0, -1.0}) {
        const std::vector<double> time = adaptive(150000, direction);
        const TimeBase held(time.data(), static_cast<long long>(time.size()));
        REQUIRE(held.data() == nullptr);
        for (const long long count : {static_cast<long long>(time.size()), 50000LL, 700LL, 1LL}) {
            const auto end = time.begin() + count;
            const auto [low, high] = std::minmax_element(time.begin(), end);
            const auto extent = held.extent(count);
            REQUIRE(extent.has_value());
            CHECK(same(extent->low, *low));
            CHECK(same(extent->high, *high));
            double positive = 0.0;
            for (auto it = time.begin(); it != end; ++it) {
                if (*it > 0.0 && (positive == 0.0 || *it < positive)) {
                    positive = *it;
                }
            }
            CHECK(same(held.positiveMinimum(count), positive));
        }
        CHECK_FALSE(held.extent(0).has_value());
    }
}

TEST_CASE("a line on a time base held in stretches is drawn at its elements' own times")
{
    const std::vector<double> time = adaptive(300000);
    std::vector<double> values(time.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(static_cast<double>(i) * 0.001);
    }
    Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
    figure.plot().setTime(time.data(), static_cast<long long>(time.size()));

    // Zoomed in across the end of a stretch, where its steps of their own are:
    // every sample drawn at an x that is one of the times.
    const std::set<double> times(time.begin(), time.end());
    const double from = time[20000 - 30];
    const double to = time[20000 + 30];
    figure.setViewRange(from, to, -1.5, 1.5);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    long long drawn = 0;
    long long elsewhere = 0;
    for (const auto& run : scene.lines[0].values) {
        for (const Point& point : run) {
            ++drawn;
            elsewhere += times.contains(point.x()) ? 0 : 1;
        }
    }
    CHECK(drawn >= 60);
    CHECK(elsewhere == 0);
    // And a sample read where its element is.
    const std::optional<Point> sample = figure.plot().sampleAt(0, 20001);
    REQUIRE(sample.has_value());
    CHECK(same(sample->x(), time[20001]));

    // A line's own time base held in stretches is counted at what it holds.
    Figure own;
    own.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
    const long long without = own.plot().heldDoubles();
    own.plot().setLineTime(0, time.data(), static_cast<long long>(time.size()));
    CHECK(own.plot().heldDoubles() - without < static_cast<long long>(time.size()) / 1000);
}

namespace {

/// A time base with no stretch in it: steps of their own, each above zero.
std::vector<double> noisy(long long count)
{
    std::vector<double> out(static_cast<std::size_t>(count));
    unsigned state = 7;
    double at = 1.0;
    for (auto& t : out) {
        t = at;
        state = state * 1103515245U + 12345U;
        at += 1e-3 * (1.0 + static_cast<double>((state >> 16) & 0xffU) / 256.0);
    }
    return out;
}

/// A reader over `time` that counts what it is asked.
struct Counted
{
    const std::vector<double>* time = nullptr;
    long long* calls = nullptr;
    long long* elements = nullptr;
    bool operator()(long long first, long long count, double* out) const
    {
        ++*calls;
        *elements += count;
        if (first < 0 || first + count > static_cast<long long>(time->size())) {
            return false;
        }
        std::copy_n(time->data() + first, count, out);
        return true;
    }
};

} // namespace

TEST_CASE("a time base read through a reader is read once, and held in stretches that fit")
{
    const std::vector<double> time = adaptive(3000000);
    const std::vector<double> values(time.size(), 1.0);
    long long calls = 0;
    long long elements = 0;
    Figure figure;
    figure.setSize(800, 400, 1.0);
    Plot& plot = figure.plot();
    plot.addLine(values.data(), static_cast<long long>(values.size()), "line");
    const long long without = plot.heldDoubles();
    plot.setLineTimeReader(0, static_cast<long long>(time.size()),
                           Counted{&time, &calls, &elements});
    // Once, in pieces of a million, and then held for next to nothing.
    CHECK(calls == 3);
    CHECK(elements == static_cast<long long>(time.size()));
    CHECK(plot.heldDoubles() - without < static_cast<long long>(time.size()) / 1000);
    const Span span = plot.xExtent(0);
    CHECK(same(span.low, time.front()));
    CHECK(same(span.high, time.back()));
    // Drawn, zoomed in and out, with nothing read again: every element is held.
    figure.setViewRange(time[20000 - 30], time[20000 + 30], 0.0, 2.0);
    (void)figure.scene();
    figure.resetView();
    (void)figure.scene();
    CHECK(calls == 3);
    const std::optional<Point> sample = plot.sampleAt(0, 1234567);
    REQUIRE(sample.has_value());
    CHECK(same(sample->x(), time[1234567]));
}

TEST_CASE("a time base read at a stride is drawn as the whole one is, and exactly once the view is "
          "narrow")
{
    const long long n = 2000000;
    const std::vector<double> time = noisy(n);
    std::vector<double> values(time.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = std::sin(static_cast<double>(i) * 0.01);
    }
    long long calls = 0;
    long long elements = 0;
    long long valueCalls = 0;
    long long valueElements = 0;
    // The same line twice, under a budget a sixteenth of the time base: its
    // time handed over whole, and read through a reader, which holds it at a
    // stride. Both read their values below the base.
    const auto made = [&](Figure& figure, bool read) {
        figure.setSize(800, 400, 1.0);
        Plot& plot = figure.plot();
        plot.setBudgetBytes(n / 2 * static_cast<long long>(sizeof(double)));
        plot.addLine(values.data(), n, "line");
        plot.setLineReader(0, Counted{&values, &valueCalls, &valueElements});
        if (read) {
            plot.setLineTimeReader(0, n, Counted{&time, &calls, &elements});
        }
        else {
            plot.setLineTime(0, time.data(), n);
        }
    };
    Figure whole;
    Figure strided;
    made(whole, false);
    const long long wholeHeld = whole.plot().heldDoubles();
    made(strided, true);
    CHECK(calls == 2);
    CHECK(strided.plot().heldDoubles() < wholeHeld - n / 2);

    // What the read found is every element's.
    const Span span = strided.plot().xExtent(0);
    CHECK(same(span.low, time.front()));
    CHECK(same(span.high, time.back()));
    CHECK(same(strided.plot().xPositiveMinimum(0), time.front()));

    const auto drawn = [](Figure& figure) {
        std::vector<Point> points;
        const Scene scene = figure.scene();
        REQUIRE(scene.lines.size() == 1);
        for (const auto& run : scene.lines[0].values) {
            points.insert(points.end(), run.begin(), run.end());
        }
        return points;
    };

    // Wide: the same samples, each drawn within a column of where the whole
    // time base draws it -- at the nearest sample held.
    whole.resetView();
    strided.resetView();
    std::vector<Point> a = drawn(whole);
    std::vector<Point> b = drawn(strided);
    REQUIRE(a.size() == b.size());
    CHECK(a.size() > 100);
    const double column = (span.high - span.low) / 800.0;
    long long apart = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        apart += std::abs(a[i].x() - b[i].x()) < column && same(a[i].y(), b[i].y()) ? 0 : 1;
    }
    CHECK(apart == 0);

    // Narrow: the elements about the view are read once, and the picture is
    // the whole time base's to the bit.
    const long long at = 1234567;
    const long long callsBefore = calls;
    for (Figure* figure : {&whole, &strided}) {
        figure->setViewRange(time[at - 40], time[at + 40], -1.5, 1.5);
    }
    a = drawn(whole);
    b = drawn(strided);
    // A stride for each edge of the view, before the run is known, and the
    // run.
    const long long callsNarrow = calls;
    CHECK(callsNarrow - callsBefore <= 3);
    REQUIRE(a.size() == b.size());
    CHECK(a.size() >= 80);
    long long differ = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        differ += same(a[i].x(), b[i].x()) && same(a[i].y(), b[i].y()) ? 0 : 1;
    }
    CHECK(differ == 0);
    // Drawn again, and panned a little: nothing read.
    for (Figure* figure : {&whole, &strided}) {
        (void)drawn(*figure);
        figure->setViewRange(time[at - 35], time[at + 45], -1.5, 1.5);
        (void)drawn(*figure);
    }
    CHECK(calls == callsNarrow);

    // On a logarithmic x, folded onto its columns: the same, to the bit.
    for (Figure* figure : {&whole, &strided}) {
        FigureSettings settings = figure->settings();
        settings.xLog = true;
        figure->setSettings(settings);
        figure->setViewRange(time[at - 40], time[at + 40], -1.5, 1.5);
    }
    a = drawn(whole);
    b = drawn(strided);
    REQUIRE(a.size() == b.size());
    CHECK(a.size() >= 80);
    differ = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        differ += same(a[i].x(), b[i].x()) && same(a[i].y(), b[i].y()) ? 0 : 1;
    }
    CHECK(differ == 0);
    const long long callsLog = calls;
    // An element between two samples, far from the view, read where it is.
    const std::optional<Point> sample = strided.plot().sampleAt(0, 3);
    REQUIRE(sample.has_value());
    CHECK(same(sample->x(), time[3]));
    CHECK(calls == callsLog + 1);
}

namespace {

/// How far, in pixels, the sample (x, y) lies from the stroke of `line`.
double offStroke(const DrawnLine& line, Point at)
{
    double nearest = std::numeric_limits<double>::infinity();
    for (const auto& run : line.runs) {
        for (std::size_t i = 0; i + 1 < run.size(); ++i) {
            const double dx = run[i + 1].x() - run[i].x();
            const double dy = run[i + 1].y() - run[i].y();
            const double length = dx * dx + dy * dy;
            const double t =
                length > 0.0
                    ? std::clamp(((at.x() - run[i].x()) * dx + (at.y() - run[i].y()) * dy) / length,
                                 0.0, 1.0)
                    : 0.0;
            nearest = std::min(
                nearest, std::hypot(at.x() - run[i].x() - t * dx, at.y() - run[i].y() - t * dy));
        }
    }
    return nearest;
}

/// The furthest any sample in view lies from the stroke.
double furthestOff(Figure& figure, const std::vector<double>& time,
                   const std::vector<double>& values)
{
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    double worst = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (time[i] < scene.x.low || time[i] > scene.x.high || std::isnan(values[i])) {
            continue;
        }
        const std::optional<Point> at = figure.pixelAt(time[i], values[i], 0);
        REQUIRE(at.has_value());
        worst = std::max(worst, offStroke(scene.lines[0], *at));
    }
    return worst;
}

/// Noise that a bucket of more than one sample cannot stand in for.
std::vector<double> jagged(std::size_t count)
{
    std::vector<double> out(count);
    unsigned state = 11;
    for (auto& v : out) {
        state = state * 1103515245U + 12345U;
        v = static_cast<double>((state >> 16) & 0xffU);
    }
    return out;
}

} // namespace

TEST_CASE("a line of little more than an element a column is drawn sample for sample zoomed in")
{
    // Between one and two elements a column the summary is two elements a
    // bucket, and no run shorter than the line is finer: the line itself is.
    for (const bool timed : {false, true}) {
        for (const std::size_t count : {700U, 1100U, 1400U, 2600U, 5000U}) {
            CAPTURE(timed, count);
            const std::vector<double> values = jagged(count);
            std::vector<double> time(count);
            for (std::size_t i = 0; i < count; ++i) {
                time[i] = 0.01 * static_cast<double>(i);
            }
            Figure figure;
            figure.setSize(800, 400, 1.0);
            figure.plot().addLine(values.data(), static_cast<long long>(count), "line");
            if (timed) {
                figure.plot().setTime(time.data(), static_cast<long long>(count));
            }
            else {
                figure.plot().setIndexAxis(0.0, 0.01);
            }
            const double end = time.back();
            // At under a sample a column, every sample is a vertex.
            const double span = std::min(0.9, 600.0 / static_cast<double>(count));
            figure.setXView(0.05 * end, (0.05 + span) * end);
            CHECK(furthestOff(figure, time, values) < 0.01);
        }
    }
}

TEST_CASE("a time base that stops is drawn up to its stop as finely as the pane")
{
    // A thousand samples and then fifteen thousand at the time the last was
    // at, as a logger that was left running writes them.
    const std::size_t moving = 1000;
    const std::size_t count = 16000;
    std::vector<double> values = jagged(count);
    std::vector<double> time(count);
    for (std::size_t i = 0; i < count; ++i) {
        time[i] = 0.01 * static_cast<double>(std::min(i, moving));
    }
    std::fill(values.begin() + moving, values.end(), values[moving]);
    Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), static_cast<long long>(count), "line");
    figure.plot().setTime(time.data(), static_cast<long long>(count));
    // The view short of the stop, and reaching past it.
    for (const double high : {9.0, 10.0, 12.0}) {
        CAPTURE(high);
        figure.setXView(7.0, high);
        CHECK(furthestOff(figure, time, values) < 0.01);
    }
    // And the other way round: descending, the stop at the left.
    std::vector<double> back(time);
    for (double& t : back) {
        t = -t;
    }
    figure.plot().setTime(back.data(), static_cast<long long>(count));
    figure.setXView(-12.0, -7.0);
    CHECK(furthestOff(figure, back, values) < 0.01);
}

TEST_CASE("the slow stretch of a time base is drawn as finely as the pane beside a fast one")
{
    std::vector<double> time;
    for (int i = 0; i < 200000; ++i) {
        time.push_back(1e-5 * i);
    }
    const std::size_t slow = time.size();
    for (int i = 0; i < 300; ++i) {
        time.push_back(2.0 + 0.02 * i);
    }
    const std::vector<double> values = jagged(time.size());
    Figure figure;
    figure.setSize(800, 400, 1.0);
    figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
    figure.plot().setTime(time.data(), static_cast<long long>(time.size()));
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    double worst = 0.0;
    for (std::size_t i = slow; i < time.size(); ++i) {
        worst = std::max(worst, offStroke(scene.lines[0], *figure.pixelAt(time[i], values[i], 0)));
    }
    // Within a column: its first sample shares one with the last fast ones.
    CHECK(worst < 1.0);
    // A pan of the same width folds onto the same columns: what is drawn of
    // the slow stretch does not move against its samples.
    figure.setXView(1.5, 6.0);
    figure.setXView(1.7, 6.2);
    CHECK(furthestOff(figure, time, values) < 1.5);
}

TEST_CASE("the stroke across a pause leaves from the last sample before it")
{
    std::vector<double> time;
    std::vector<double> values;
    // A burst whose last value is neither of its extremes, a pause, a burst.
    for (int burst = 0; burst < 5; ++burst) {
        for (int i = 0; i < 20000; ++i) {
            time.push_back(10.0 * burst + 1e-7 * i);
            values.push_back(i % 3 == 0 ? -5.0 : i % 3 == 1 ? 9.0 : 2.0);
        }
        time.push_back(10.0 * burst + 1e-7 * 20000);
        values.push_back(1.0 + burst);
    }
    for (const bool steps : {false, true}) {
        CAPTURE(steps);
        Figure figure;
        figure.setSize(800, 400, 1.0);
        figure.plot().addLine(values.data(), static_cast<long long>(values.size()), "line");
        figure.plot().setTime(time.data(), static_cast<long long>(time.size()));
        LineSettings line = figure.lineSettings(0);
        line.steps = steps;
        figure.setLineSettings(0, line);
        const Scene scene = figure.scene();
        REQUIRE(scene.lines.size() == 1);
        for (int burst = 0; burst < 4; ++burst) {
            // Half way over the pause: held, or on the chord to the next
            // burst's first sample.
            const double held = 1.0 + burst;
            const double value = steps ? held : (held - 5.0) / 2.0;
            const Point at = *figure.pixelAt(10.0 * burst + 5.0, value, 0);
            CHECK(offStroke(scene.lines[0], at) < 0.5);
        }
    }
}
