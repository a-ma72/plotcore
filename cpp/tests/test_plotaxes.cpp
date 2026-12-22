// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

// The rules the viewer held its axes to, asked of the arithmetic.
//
// The viewer's QML suite asked these of PlotFrame and PlotSurface for as long
// as those were where an axis was numbered and a window was padded: which
// ticks matplotlib places over a window, how many figures a label carries,
// when a power is cut up, what a base is. The frame is this library's now
// (Ticks, Camera), and the questions that are about the arithmetic rather than
// about a window on a screen came with it -- the viewer's suite goes on asking
// what its pane shows. Each case is the viewer's, with its reasoning, and the
// expected values are the ones it asserted; test_plotviewer holds the same
// functions to every answer the QML gave, and these hold them to why.

#include "plotcore/Camera.hpp"
#include "plotcore/Format.hpp"
#include "plotcore/Ticks.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace plotcore;
using Catch::Approx;

namespace {

/// What the viewer's frame asked with: the room of a pane a thousand pixels
/// long, in the readout face, ten numbers wanted.
TickSet ticksOver(double low, double high, bool logarithmic, double base, bool vertical)
{
    return tickValues(low, high, logarithmic, base, 1000.0, vertical);
}

std::string joined(const TickSet& found)
{
    std::string out;
    for (const TickLabel& label : found.texts) {
        out += (out.empty() ? "" : " ") + label.text;
    }
    return out;
}

/// How many figures after the point a label carries, in its mantissa.
int figures(const std::string& text)
{
    const std::string mantissa = text.substr(0, text.find('e'));
    const std::size_t point = mantissa.find('.');
    return point == std::string::npos ? 0 : static_cast<int>(mantissa.size() - point - 1);
}

std::vector<long> exponents(const LogLocated& located)
{
    std::vector<long> out;
    for (const double value : located.majors) {
        out.push_back(std::lround(std::log10(value)));
    }
    return out;
}

} // namespace

TEST_CASE("every number on an axis is written to as many figures as every other", "[axes]")
{
    // ...and the crosshair's to as many again. The count was asked of each
    // value, so it stepped up wherever a tick passed the span: an axis from
    // 2.6 to 6.6 million read "3.00e+6" beside "4.500e+6".
    const std::vector<std::pair<double, double>> windows{
        {2.6e6, 6.6e6}, {0.0, 1e7}, {-3e7, 4.5e7}, {1.00012, 1.00019}, {0.5, 950.5}};
    for (const auto& [low, high] : windows) {
        INFO(low << ".." << high);
        const TickSet found = ticksOver(low, high, false, 10.0, false);
        std::vector<int> counts;
        for (const TickLabel& label : found.texts) {
            if (label.text != "0") {
                counts.push_back(figures(label.text));
            }
        }
        INFO(joined(found));
        REQUIRE(counts.size() > 1);
        for (const int count : counts) {
            REQUIRE(count == counts.front());
        }
        const double between = (low + high) / 2.0 + (high - low) / 7.0;
        REQUIRE(figures(axisLabel(between, low, high, false)) == counts.front());
    }
}

TEST_CASE("the ticks and their labels are matplotlib's, window for window", "[axes][log]")
{
    // Each row is what matplotlib 3.11 draws on a y axis with room for nine
    // numbers over that window: how many ticks it places, and the labels on
    // the ones it numbers.
    //
    // Two rows are worth a word. 2..6 is numbered at 2, 3, 4 and 6 and not at
    // 5: past 0.4 of a decade matplotlib numbers the multiples spaced evenly
    // in ratio. And 0.001..0.01 has its multiples numbered where 1..10 does
    // not, because matplotlib's log(0.001) over log(10) is an ulp short of
    // -3 -- so it counts one power crossed there and two over 1..10. A
    // reader comparing the two figures sees the ulp, so it is kept.
    struct Row
    {
        double low;
        double high;
        double base;
        std::size_t count;
        std::string labels;
    };
    const std::vector<Row> rows{
        {1.0, 1e6, 10.0, 7 + 6 * 8,
         "10\xE2\x81\xB0 10\xC2\xB9 10\xC2\xB2 10\xC2\xB3 10\xE2\x81\xB4 10\xE2\x81\xB5 "
         "10\xE2\x81\xB6"},
        {0.5, 50.0, 10.0, 19, "10\xE2\x81\xB0 10\xC2\xB9"},
        {1.0, 10.0, 10.0, 10, "10\xE2\x81\xB0 10\xC2\xB9"},
        {2.0, 5.0, 10.0, 4,
         "2\xC3\x97"
         "10\xE2\x81\xB0 3\xC3\x97"
         "10\xE2\x81\xB0 4\xC3\x97"
         "10\xE2\x81\xB0 5\xC3\x97"
         "10\xE2\x81\xB0"},
        {2.0, 6.0, 10.0, 5,
         "2\xC3\x97"
         "10\xE2\x81\xB0 3\xC3\x97"
         "10\xE2\x81\xB0 4\xC3\x97"
         "10\xE2\x81\xB0 6\xC3\x97"
         "10\xE2\x81\xB0"},
        {0.001, 0.01, 10.0, 10,
         "10\xE2\x81\xBB\xC2\xB3 2\xC3\x97"
         "10\xE2\x81\xBB\xC2\xB3 3\xC3\x97"
         "10\xE2\x81\xBB\xC2\xB3 4\xC3\x97"
         "10\xE2\x81\xBB\xC2\xB3 6\xC3\x97"
         "10\xE2\x81\xBB\xC2\xB3 10\xE2\x81\xBB\xC2\xB2"},
        {1.0, 1e30, 10.0, 8,
         "10\xE2\x81\xB0 10\xE2\x81\xB4 10\xE2\x81\xB8 10\xC2\xB9\xC2\xB2 10\xC2\xB9\xE2\x81\xB6 "
         "10\xC2\xB2\xE2\x81\xB0 10\xC2\xB2\xE2\x81\xB4 10\xC2\xB2\xE2\x81\xB8"},
        {0.3, 70.0, 4.0, 12, "4\xE2\x81\xB0 4\xC2\xB9 4\xC2\xB2 4\xC2\xB3"},
        {1.0, 1024.0, 2.0, 6,
         "2\xE2\x81\xB0 2\xC2\xB2 2\xE2\x81\xB4 2\xE2\x81\xB6 2\xE2\x81\xB8 2\xC2\xB9\xE2\x81\xB0"},
    };
    for (const Row& row : rows) {
        INFO(row.low << ".." << row.high << " base " << row.base);
        const TickSet found = ticksOver(row.low, row.high, true, row.base, true);
        REQUIRE(found.ticks.size() == row.count);
        REQUIRE(joined(found) == row.labels);
    }
    // The multiples of 0.3..70 on base four, which is where "the power below"
    // is visibly not the power of ten below.
    const std::vector<double> multiples{0.5, 0.75, 1, 2, 3, 4, 8, 12, 16, 32, 48, 64};
    const TickSet four = ticksOver(0.3, 70.0, true, 4.0, true);
    REQUIRE(four.ticks.size() == multiples.size());
    for (std::size_t i = 0; i < multiples.size(); ++i) {
        REQUIRE(four.ticks[i] == Approx(multiples[i]).epsilon(1e-6));
    }
}

TEST_CASE("a very wide logarithmic axis strides its decades", "[axes][log]")
{
    // Nine numbers at most, so six hundred decades are numbered every
    // seventy-five of them, and thirty every four -- matplotlib's stride.
    REQUIRE(exponents(logLocate(1e-300, 1e300, 10.0, 9, 8)) ==
            std::vector<long>{-300, -225, -150, -75, 0, 75, 150, 225, 300});
    REQUIRE(exponents(logLocate(1.0, 1e30, 10.0, 9, 8)) ==
            std::vector<long>{0, 4, 8, 12, 16, 20, 24, 28});
    // A strided axis has nothing between its numbers.
    REQUIRE(logLocate(1.0, 1e30, 10.0, 9, 8).minors.empty());

    // How much room there is follows the pane and what a number takes of it,
    // never fewer than two numbers and never more than nine.
    REQUIRE(logTickRoom(1000.0, 20.0) == 9);
    REQUIRE(logTickRoom(0.0, 20.0) == 2);
    REQUIRE(logTickRoom(100.0, 20.0) == 5);

    // ...and a number out there is still short. A power of ten is round at
    // every magnitude, which is the whole difference from a linear axis's
    // round numbers.
    const auto sci = [](double value) { return logLabel(value, 10.0, {1.0}, 6)->text; };
    REQUIRE(sci(1e-300) == "10\xE2\x81\xBB\xC2\xB3\xE2\x81\xB0\xE2\x81\xB0");
    REQUIRE(sci(1e300) == "10\xC2\xB3\xE2\x81\xB0\xE2\x81\xB0");
    REQUIRE(sci(1.0) == "10\xE2\x81\xB0");
    // The band's readout is a number and not a power, and stays short too.
    REQUIRE(logLabelFor(1e6) == "1e+6");
    REQUIRE(logLabelFor(0.001) == "0.001");
    REQUIRE(logLabelFor(100.0) == "100");
}

TEST_CASE("whether a power is subdivided is matplotlib's rule", "[axes][log]")
{
    // A power is cut at the whole multiples of the power below it, and only
    // where there are at least two of them to cut it at: an octave holds
    // nothing, and neither does e, which is under three.
    REQUIRE(logSubs(2.0).empty());
    REQUIRE(logSubs(std::numbers::e).empty());
    REQUIRE(logSubs(4.0) == std::vector<double>{2.0, 3.0});
    REQUIRE(logSubs(10.0) == std::vector<double>{2, 3, 4, 5, 6, 7, 8, 9});

    // Ten powers or more, never -- however generous the base.
    REQUIRE(logLocate(1.0, 1e10, 10.0, 9, 8).minors.empty());
    REQUIRE_FALSE(logLocate(1.0, 1e8, 10.0, 9, 8).minors.empty());

    // ...and a narrower window of base four does subdivide, because what the
    // rule is about is how many powers are crossed.
    const LogLocated four = logLocate(1.0, 100.0, 4.0, 9, 8);
    REQUIRE(four.majors.size() == 4);
    REQUIRE(four.minors.size() == 6);
}

TEST_CASE("a base zoomed inside a power numbers itself linearly", "[axes][log]")
{
    // Well inside one octave: 1.1 to 1.9 holds no power of two, and an axis
    // numbered only at powers would carry no number at all -- the failure
    // this prevents. matplotlib's fallback is a linear locator over the
    // window, written as a multiple of the power it is inside.
    const LogLocated located = logLocate(1.1, 1.9, 2.0, 9, 8);
    REQUIRE(located.majors.empty());
    REQUIRE(located.linear);
    const TickSet found = tickValues(1.1, 1.9, true, 2.0, 500.0, true);
    REQUIRE_FALSE(found.logarithmic);
    REQUIRE(found.texts.size() >= 4);
    for (const TickLabel& label : found.texts) {
        INFO(label.base);
        REQUIRE(label.base.rfind("1.", 0) == 0);
        REQUIRE(label.base.size() > 4);
        REQUIRE(label.base.substr(label.base.size() - 3) == "\xC3\x97"
                                                            "2");
        REQUIRE(label.exponent == "0");
    }
}

namespace {

/// Every number of an axis is clear of the next, as `style` measures them.
void checkClear(const TickSet& found, double low, double high, bool logarithmic, double extent,
                bool vertical, const TickStyle& style)
{
    const double digit = style.digitHeight;
    for (std::size_t i = 1; i < found.values.size(); ++i) {
        const auto at = [&](std::size_t k) {
            return fractionOn(found.values[k], low, high, logarithmic, 10.0) * extent;
        };
        const auto takes = [&](std::size_t k) {
            return vertical ? digit + (found.texts[k].exponent.empty() ? 0.0 : style.exponentRise)
                            : style.width(found.texts[k]);
        };
        const double clear = at(i) - at(i - 1) - (takes(i) + takes(i - 1)) / 2.0;
        INFO(extent << " px" << (vertical ? " up" : " across") << ", " << joined(found));
        CHECK(clear >= digit / 4.0 - 1e-6);
    }
}

/// Twelve pixels of a face whose digits are eight and a half high and seven
/// wide, as a host measured them.
TickStyle measured()
{
    TickStyle style;
    style.fontPixels = 12.0;
    style.digitHeight = 8.5;
    style.exponentRise = 2.0;
    style.width = [](const TickLabel& label) {
        return 7.0 * textLength(label.base) + 5.0 * textLength(label.exponent);
    };
    return style;
}

} // namespace

TEST_CASE("no number of an axis is written over another, however little room it has", "[axes]")
{
    const TickStyle style = measured();
    for (const bool vertical : {true, false}) {
        for (double extent = 10.0; extent < 1200.0; extent *= 1.13) {
            for (double span = 0.03; span < 1e7; span *= 3.7) {
                for (const double low : {0.0, -0.4 * span, 108.0, 151212.0}) {
                    const double high = low + span;
                    const TickSet found =
                        tickValues(low, high, false, 10.0, extent, vertical, style);
                    checkClear(found, low, high, false, extent, vertical, style);
                    INFO(extent << " px, " << low << " to " << high);
                    CHECK_FALSE(found.values.empty());
                    CHECK(gridValues(GridMode::Loose, low, high, 0.0, found, style) ==
                          found.values);
                }
            }
            for (const auto& [low, high] : std::vector<std::pair<double, double>>{
                     {1.0, 10.0}, {0.7, 14.0}, {2.2, 9.5}, {1e-4, 1e5}, {1.0, 1e30}}) {
                const TickSet found = tickValues(low, high, true, 10.0, extent, vertical, style);
                checkClear(found, low, high, true, extent, vertical, style);
                CHECK_FALSE(found.values.empty());
            }
        }
    }
    // Between two numbers there is a quarter of a digit up a pane, a digit and a
    // half across one, and all of a number.
    const std::vector<TickLabel> one{{"150", "", "150"}};
    CHECK(tickRoom(one, true, style) == Approx(8.5 * 1.25));
    CHECK(tickRoom(one, false, style) == Approx(21.0 + 10.5));
}

TEST_CASE("a low pane has as many numbers as fit, less round ones if they are few", "[axes]")
{
    const TickStyle style = measured();
    const auto up = [&](double low, double high, double extent) {
        return tickValues(low, high, false, 10.0, extent, true, style);
    };
    // A pane fifty pixels high had eight of these, one over the other.
    CHECK(joined(up(108.0, 184.0, 53.0)) == "120.0 140.0 160.0 180.0");
    CHECK(joined(up(9.0, 30.5, 53.0)) == "10.0 15.0 20.0 25.0 30.0");
    // Round ones alone would be two apart here, and so two or three.
    CHECK(joined(up(-0.1, 5.5, 53.0)) == "0.00 1.50 3.00 4.50");
    CHECK(joined(up(108.0, 184.0, 400.0)) ==
          joined(tickValues(108.0, 184.0, false, 10.0, 400.0, true)));
    // Nobody has said there how large a number is.
    CHECK(tickValues(108.0, 184.0, false, 10.0, 53.0, true).values.size() == 8);
    // One that has room for a single number has the roundest.
    CHECK(joined(up(108.0, 184.0, 12.0)) == "150.0");

    for (double span = 1.0; span < 100.0; span *= 1.03) {
        std::size_t least = 99;
        double step = 0.0;
        for (double low = -7.1; low < 7.1; low += 0.37) {
            const TickSet found = up(low, low + span, 53.0);
            least = std::min(least, found.values.size());
            // The same step wherever it is panned to.
            const double is = found.values[1] - found.values[0];
            CHECK(is == Approx(low == -7.1 ? is : step));
            step = is;
            const std::vector<double> dense =
                gridValues(GridMode::Dense, low, low + span, 0.0, found, style);
            for (const double v : found.values) {
                CHECK(std::any_of(dense.begin(), dense.end(),
                                  [&](double at) { return std::abs(at - v) < span * 1e-9; }));
            }
        }
        INFO("over " << span);
        CHECK(least >= 3);
    }
}

TEST_CASE("the numbers along the bottom are as far apart as they are long", "[axes]")
{
    TickStyle style = measured();
    const auto along = [&](double low, double high) {
        return tickValues(low, high, false, 10.0, 400.0, false, style);
    };
    CHECK(along(0.0, 80.0).values.size() == 9);
    // The same span counted from far off is as many digits longer.
    CHECK(joined(along(151212.0, 151212.008)) == "151212.00000 151212.00200 151212.00400 "
                                                 "151212.00600 151212.00800");
    // A wider face has room for fewer.
    style.width = [](const TickLabel& label) { return 30.0 * textLength(label.text); };
    CHECK(along(0.0, 80.0).values.size() < 5);
}

TEST_CASE("a logarithmic axis takes its air in decades", "[axes][log]")
{
    // A twentieth of the span at each end, measured in the axis's own scale.
    const Span wide = padded(1.0, 1000.0, true, 10.0);
    REQUIRE(std::log10(wide.low) == Approx(-0.15).margin(1e-9));
    REQUIRE(std::log10(wide.high) == Approx(3.15).margin(1e-9));

    // A flat line has no span to take a share of, and is widened to the
    // powers either side of it before the air goes on -- matplotlib's
    // `LogLocator.nonsingular`, which draws a line at 7 between 10^-0.05 and
    // 10^1.05, and one at 10 between 10^-0.1 and 10^2.1.
    const Span flat = padded(7.0, 7.0, true, 10.0);
    REQUIRE(std::log10(flat.low) == Approx(-0.05).margin(1e-9));
    REQUIRE(std::log10(flat.high) == Approx(1.05).margin(1e-9));
    const Span onPower = padded(10.0, 10.0, true, 10.0);
    REQUIRE(std::log10(onPower.low) == Approx(-0.1).margin(1e-9));
    REQUIRE(std::log10(onPower.high) == Approx(2.1).margin(1e-9));

    // Nothing above zero is one empty decade rather than a span of none: a
    // frame with numbers on it beats a frame with none.
    const Span nothing = padded(0.0, -5.0, true, 10.0);
    REQUIRE(nothing.low == 1.0);
    REQUIRE(nothing.high == 10.0);

    // ...and the linear rule is untouched by any of it.
    const Span linear = padded(0.0, 100.0, false, 10.0);
    REQUIRE(linear.low == -5.0);
    REQUIRE(linear.high == 105.0);
    const Span flatLinear = padded(7.0, 7.0, false, 10.0);
    REQUIRE(flatLinear.low == 6.0);
    REQUIRE(flatLinear.high == 8.0);
}

TEST_CASE("only a number above one is a base", "[axes][log]")
{
    REQUIRE(usableBase(10.0));
    REQUIRE(usableBase(2.0));
    REQUIRE(usableBase(std::numbers::e));
    // Legal, however little use it is.
    REQUIRE(usableBase(1.0000001));
    REQUIRE_FALSE(usableBase(1.0));
    REQUIRE_FALSE(usableBase(0.0));
    REQUIRE_FALSE(usableBase(-2.0));
    REQUIRE_FALSE(usableBase(0.5));
    REQUIRE_FALSE(usableBase(std::nan("")));
    REQUIRE_FALSE(usableBase(std::numeric_limits<double>::infinity()));

    // ...and nothing downstream is ever handed one that is not. A stated base
    // that is not a base falls back to ten rather than to a pane that has
    // quietly stopped drawing.
    REQUIRE(baseFor("custom", 1.0) == 10.0);
    REQUIRE(baseFor("custom", -3.0) == 10.0);
    REQUIRE(baseFor("custom", std::nan("")) == 10.0);
    REQUIRE(baseFor("custom", 7.0) == 7.0);
    REQUIRE(baseFor("2", 7.0) == 2.0);
    REQUIRE(baseFor("e", 7.0) == Approx(std::numbers::e).margin(1e-12));
    REQUIRE(baseFor("10", 7.0) == 10.0);
    // A mode from some later version costs the reader that base and not the
    // whole of their view, which is the stance every remembered setting is
    // read under.
    REQUIRE(baseFor("tau", 7.0) == 10.0);
}

TEST_CASE("an axis of seconds is written as a clock", "[clock]")
{
    using plotcore::clockText;
    CHECK(clockText(5.25, 2) == "5.25 s");
    CHECK(clockText(0.0, 0) == "0 s");
    CHECK(clockText(0.123, 3) == "0.123 s");
    CHECK(clockText(65.0, 0) == "1:05");
    CHECK(clockText(605.5, 1) == "10:05.5");
    CHECK(clockText(3600.0, 0) == "1:00:00");
    CHECK(clockText(3725.5, 1) == "1:02:05.5");
    CHECK(clockText(360000.0, 0) == "100:00:00");
    // Rounded before it is taken apart: no 60 seconds.
    CHECK(clockText(59.96, 1) == "1:00.0");
    CHECK(clockText(3599.999, 2) == "1:00:00.00");
    CHECK(clockText(-65.5, 1) == "-1:05.5");
    CHECK(clockText(-0.5, 1) == "-0.5 s");
    CHECK(clockText(-0.001, 1) == "0.0 s");
    CHECK(clockText(12.5, 6, true) == "12.5 s");
    CHECK(clockText(12.0, 6, true) == "12 s");
    CHECK(clockText(70.0, 6, true) == "1:10");

    CHECK(plotcore::clockStep(0.8, 8) == Catch::Approx(0.1));
    CHECK(plotcore::clockStep(100.0, 8) == 15.0);
    CHECK(plotcore::clockStep(600.0, 8) == 120.0);
    CHECK(plotcore::clockStep(7200.0, 8) == 900.0);
    CHECK(plotcore::clockStep(86400.0, 8) == 10800.0);
    CHECK(plotcore::clockStep(86400.0 * 30, 8) == 86400.0 * 5);

    // Told apart, and not written over one another, whatever the window.
    for (double span = 1e-5; span < 1e7; span *= 1.7) {
        for (const double low : {0.0, 12.3, 40000.0}) {
            for (const double extent : {150.0, 400.0, 1600.0}) {
                CAPTURE(span, low, extent);
                const plotcore::TickSet found =
                    plotcore::clockTicks(low, low + span, extent, false, {});
                REQUIRE(!found.values.empty());
                CHECK(found.values.size() <= 11);
                for (std::size_t i = 1; i < found.texts.size(); ++i) {
                    CHECK(found.texts[i].text != found.texts[i - 1].text);
                }
                if (found.values.size() > 4) {
                    const double apart = (found.values[1] - found.values[0]) / span * extent;
                    CHECK(apart > 6.0 * static_cast<double>(found.texts.back().text.size()));
                }
            }
        }
    }
}
