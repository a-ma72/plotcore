// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

// What the plot does with what nobody meant to hand it: a size that is no
// number, a file whose values are at the ends of the doubles, a saved view that
// somebody wrote by hand, a machine out of memory. A plot is one widget of a
// program that holds somebody's work, so the answer is never the end of the
// process, never a frame that does not come back, and never coordinates a host
// cannot paint. Every case here did one of those once.
//
// operator new is this test's own: it fails when it is told to, which is the
// one way to ask what is left of a figure after there was no room for part of
// it.

#include "plotcore/Figure.hpp"
#include "plotcore/Markers.hpp"
#include "plotcore/Parallel.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Svg.hpp"
#include "plotcore/Ticks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

using namespace plotcore;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kMax = std::numeric_limits<double>::max();
constexpr double kDenormal = std::numeric_limits<double>::denorm_min();

/// What a host may hand over where it means a number.
const std::vector<double> kOdd{0.0,   -0.0,   -1.0, kNaN,  kInf,      -kInf, kMax,        -kMax,
                               1e300, 1e-300, 1e18, -1e18, kDenormal, 1e-9,  4294967296.0};

/// How many allocations from now the one is that fails; negative for none.
std::atomic<long long> allocationsLeft{-1};

/// Fails the allocation `after` this one while it lives, and none after it.
class OutOfMemory
{
public:
    explicit OutOfMemory(long long after) { allocationsLeft.store(after); }
    ~OutOfMemory() { allocationsLeft.store(-1); }
    OutOfMemory(const OutOfMemory&) = delete;
    OutOfMemory& operator=(const OutOfMemory&) = delete;
};

/// How long `body` took, in seconds.
template<typename Body>
double secondsOf(const Body& body)
{
    const auto before = std::chrono::steady_clock::now();
    body();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
}

bool finite(const Point& p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y());
}

/// Whether a host can paint every place and measure of the scene.
bool paintable(const Scene& scene)
{
    const auto all = [](const std::vector<Point>& points) {
        return std::all_of(points.begin(), points.end(), finite);
    };
    const auto marks = [](const std::vector<Mark>& list) {
        return std::all_of(list.begin(), list.end(), [](const Mark& mark) {
            return finite(mark.from) && finite(mark.to) && std::isfinite(mark.width) &&
                   std::isfinite(mark.radius) && finite(mark.text.at);
        });
    };
    const auto lines = [&](const DrawnLine& line) {
        return std::all_of(line.runs.begin(), line.runs.end(), all) &&
               std::all_of(line.rings.begin(), line.rings.end(), all) && all(line.markers) &&
               all(line.triangles) && all(line.bars) && all(line.area);
    };
    return std::isfinite(scene.width) && std::isfinite(scene.height) && marks(scene.under) &&
           marks(scene.over) && std::all_of(scene.lines.begin(), scene.lines.end(), lines) &&
           (!scene.reading.valid || finite(scene.reading.at));
}

/// Every form of a line, so that every one is looked at.
SceneRequest everything()
{
    SceneRequest request;
    request.geometry.runs = true;
    request.geometry.triangles = true;
    request.geometry.areas = true;
    return request;
}

std::vector<double> waves(int count)
{
    std::vector<double> values(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        values[static_cast<std::size_t>(i)] = std::sin(0.01 * i) + 0.1 * std::sin(1.7 * i);
    }
    return values;
}

/// A figure with one of each: a line, a scatter, a map, and a rule.
Figure figureOfEach()
{
    Figure figure;
    figure.setSize(640, 400);
    const std::vector<double> line = waves(20000);
    figure.plot().addLine(line.data(), 20000, "line");
    std::vector<double> x(3000);
    std::vector<double> y(3000);
    for (int i = 0; i < 3000; ++i) {
        x[static_cast<std::size_t>(i)] = 1.0 + 20000.0 * std::abs(std::sin(1.3 * i));
        y[static_cast<std::size_t>(i)] = 1.0 + std::cos(2.1 * i);
    }
    figure.plot().addPoints(x.data(), y.data(), 3000, "points");
    const std::vector<double> nodes{1.0, 2.0, 3.0, 4.0};
    figure.plot().addGrid(nodes.data(), 4, nodes.data(), 4, line.data(), "map");
    Reference rule;
    rule.label = "limit";
    rule.y0 = 0.5;
    figure.addReference(rule);
    return figure;
}

} // namespace

// GCC inlines the delete below and not the new, and takes the pair for a
// mistake.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t size)
{
    if (allocationsLeft.load(std::memory_order_relaxed) >= 0 && allocationsLeft.fetch_sub(1) == 0) {
        throw std::bad_alloc();
    }
    if (void* block = std::malloc(size > 0 ? size : 1)) {
        return block;
    }
    throw std::bad_alloc();
}

// The other forms as well, each through the one above: a sanitizer brings its
// own of every form that is not replaced, and frees none of ours with it.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    try {
        return operator new(size);
    }
    catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size)
{
    return operator new(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    return operator new(size, std::nothrow);
}

void operator delete(void* block) noexcept
{
    std::free(block);
}

void operator delete(void* block, std::size_t) noexcept
{
    std::free(block);
}

void operator delete(void* block, const std::nothrow_t&) noexcept
{
    std::free(block);
}

void operator delete[](void* block) noexcept
{
    std::free(block);
}

void operator delete[](void* block, std::size_t) noexcept
{
    std::free(block);
}

void operator delete[](void* block, const std::nothrow_t&) noexcept
{
    std::free(block);
}

TEST_CASE("values at the ends of the doubles are drawn where a host can paint them", "[robust]")
{
    for (const bool logarithmic : {false, true}) {
        Figure figure;
        figure.setSize(640, 400);
        const std::vector<double> wild{-kMax, 0.0, kMax, 1e-300, kDenormal, -1.0, 1e300, kNaN, 5.0};
        figure.plot().addLine(wild.data(), static_cast<long long>(wild.size()));
        figure.plot().addPoints(wild.data(), wild.data(), static_cast<long long>(wild.size()));
        FigureSettings settings = figure.settings();
        settings.xLog = settings.yLog = logarithmic;
        figure.setSettings(settings);
        CHECK(paintable(figure.scene(everything())));
        figure.wheel(300, 200, 1200, {});
        CHECK(paintable(figure.scene(everything())));
        figure.setViewRange(1.0, 2.0, 1.0, 1.0000001);
        CHECK(paintable(figure.scene(everything())));
    }
}

TEST_CASE("a line from one end of the doubles to the other is seen", "[robust]")
{
    // Its span is more than a double holds, and the pane was empty.
    Figure figure;
    figure.setSize(640, 400);
    const std::vector<double> whole{-kMax, 0.0, kMax};
    figure.plot().addLine(whole.data(), 3);
    const Scene scene = figure.scene(everything());
    REQUIRE(scene.lines.size() == 1);
    REQUIRE(scene.lines[0].runs.size() == 1);
    const std::vector<Point>& run = scene.lines[0].runs[0];
    REQUIRE(run.size() == 3);
    CHECK(paintable(scene));
    CHECK(run[0].y() > run[1].y());
    CHECK(run[1].y() > run[2].y());
    CHECK(std::abs(run[1].y() - (scene.area.y + scene.area.height / 2.0)) < 1.0);
}

TEST_CASE("no size, style, scale or gesture makes a scene no host can paint", "[robust]")
{
    for (const double odd : kOdd) {
        CAPTURE(odd);
        {
            Figure figure = figureOfEach();
            figure.setSize(odd, odd, 1.0);
            CHECK(paintable(figure.scene(everything())));
            figure.setSize(640, 400, odd);
            CHECK(paintable(figure.scene(everything())));
        }
        {
            Figure figure = figureOfEach();
            SceneRequest request = everything();
            request.picture = true;
            request.width = 640;
            request.height = odd;
            request.reading = PinnedSample{0, odd, odd};
            CHECK(paintable(figure.scene(request)));
        }
        {
            Figure figure = figureOfEach();
            FigureStyle style;
            style.tickPixels = style.titlePixels = style.legendPixels = odd;
            style.gapL = style.tickLength = style.lineWidth = style.markerSize = odd;
            style.dashLength = style.dashGap = style.legendWidth = style.tagWidth = odd;
            figure.setStyle(style);
            CHECK(paintable(figure.scene(everything())));
        }
        {
            Figure figure = figureOfEach();
            LineSettings line = figure.lineSettings(0);
            line.scale = odd;
            line.shift = odd;
            line.width = odd;
            line.markerSize = odd;
            figure.setLineSettings(0, line);
            CHECK(paintable(figure.scene(everything())));
        }
        {
            Figure figure = figureOfEach();
            figure.press(odd, 100, Button::Left, {});
            figure.move(300, odd, {});
            CHECK(paintable(figure.scene(everything())));
            figure.release(odd, odd, Button::Left, {});
            figure.wheel(odd, 200, 120, {});
            figure.wheel(300, 200, odd, {});
            figure.hover(odd, odd);
            CHECK(paintable(figure.scene(everything())));
            // What was no place moved nothing for good.
            figure.resetView();
            CHECK(paintable(figure.scene(everything())));
        }
    }
}

TEST_CASE("a host that measures text as no number is laid out all the same", "[robust]")
{
    for (const double odd : kOdd) {
        CAPTURE(odd);
        Figure figure = figureOfEach();
        TextMeasure measure;
        measure.width = [odd](const std::string&, TextRole) { return odd; };
        measure.height = [odd](TextRole) { return odd; };
        figure.setMeasure(measure);
        CHECK(paintable(figure.scene(everything())));
    }
}

TEST_CASE("a dash too fine to see is not walked dash by dash", "[robust]")
{
    // Six million pixels of line, dashed at a millionth of one.
    std::vector<Point> points;
    for (int i = 0; i < 8000; ++i) {
        points.emplace_back(i * 0.1, i % 2 == 0 ? 0.0 : 800.0);
    }
    std::vector<PlotRun> runs{PlotRun{0, 8000}};
    std::vector<unsigned char> dashed(points.size(), 1);
    const double taken = secondsOf([&] { dashRuns(points, runs, dashed, 1e-6, 0.0); });
    CHECK(taken < 2.0);
    CHECK(points.size() < 20'000'000);
}

TEST_CASE("a marker of any radius is painted, or nothing is", "[robust]")
{
    for (const MarkerShape shape : {MarkerShape::Circle, MarkerShape::Square, MarkerShape::Diamond,
                                    MarkerShape::Plus, MarkerShape::Cross}) {
        for (const bool filled : {false, true}) {
            // Every number for the one that has the most cases, and the largest,
            // the smallest and none for the others.
            const bool each = shape == MarkerShape::Circle && filled;
            for (const double odd : each ? kOdd : std::vector<double>{kNaN, 1e300, kDenormal}) {
                Marker marker;
                marker.shape = shape;
                marker.filled = filled;
                marker.radius = odd;
                marker.edge = odd;
                std::vector<std::uint8_t> rgba(32 * 32 * 4, 0);
                const std::vector<Point> centres{Point(16, 16), Point(-5, 40), Point(odd, 3)};
                const std::vector<Rgba> colours{Rgba::of(1, 0, 0, 1)};
                paintMarkers(centres, colours, marker, 32, 32, rgba);
                CHECK(rgba.size() == 32 * 32 * 4);
            }
        }
    }
}

TEST_CASE("what a piece of work throws is thrown to who asked for it", "[robust]")
{
    // Out of a thread of the pool it ended the process.
    for (int round = 0; round < 50; ++round) {
        std::atomic<int> begun{0};
        CHECK_THROWS_AS(parallelFor(64,
                                    [&](long long piece) {
                                        ++begun;
                                        if (piece % 7 == 3) {
                                            throw std::runtime_error("a piece");
                                        }
                                    }),
                        std::runtime_error);
        CHECK(begun.load() > 0);
    }
    std::atomic<int> done{0};
    parallelFor(64, [&](long long) { ++done; });
    CHECK(done.load() == 64);
}

TEST_CASE("a saved view nobody saved is refused, and quickly", "[robust]")
{
    Figure figure = figureOfEach();
    const std::string before = figure.state();
    // Deeper than the stack is.
    CHECK_FALSE(figure.restore("{\"plotcore\":" + std::string(500'000, '[')));
    CHECK_FALSE(figure.restore("{\"plotcore\":1,\"xLogBase\":nan}"));
    CHECK(figure.state() == before);

    std::string many = "{\"plotcore\":1";
    for (int i = 0; i < 60'000; ++i) {
        many += ",\"key" + std::to_string(i) + "\":0";
    }
    many += "}";
    CHECK(secondsOf([&] { CHECK(figure.restore(many)); }) < 2.0);
}

TEST_CASE("half a character in a saved view is not half a character in a name", "[robust]")
{
    Figure figure = figureOfEach();
    REQUIRE(figure.restore(R"({"plotcore":1,"title":"\ud83d\ude00","xLabel":"a\ud800b"})"));
    CHECK(figure.settings().title == "\xF0\x9F\x98\x80");
    CHECK(figure.settings().xLabel == "a\xEF\xBF\xBD"
                                      "b");
    CHECK_FALSE(figure.restore(R"({"plotcore":1,"title":"\ud8)"));
}

TEST_CASE("a saved view of numbers that are none for a plot is a plot", "[robust]")
{
    for (const char* number : {"1e308", "-1e308", "0", "-1", "1e-320", "1e18", "2147483648"}) {
        CAPTURE(number);
        Figure figure = figureOfEach();
        std::string view = "{\"plotcore\":1,\"grid\":\"custom\"";
        for (const char* key : {"gridStepX", "gridStepY", "xLogBase", "yLogBase", "colourLogBase",
                                "colourLow", "colourHigh", "fitXLow", "fitXHigh", "highlighted"}) {
            view += ",\"" + std::string(key) + "\":" + number;
        }
        view += ",\"view\":{\"zoomX\":" + std::string(number) + ",\"panX\":" + number +
                ",\"zoomY\":" + number + ",\"panY\":" + number + "}}";
        CHECK(figure.restore(view));
        double taken = 0.0;
        for (const bool logarithmic : {false, true}) {
            FigureSettings settings = figure.settings();
            settings.xLog = settings.yLog = logarithmic;
            figure.setSettings(settings);
            taken += secondsOf([&] { CHECK(paintable(figure.scene(everything()))); });
        }
        CHECK(taken < 5.0);
    }
}

TEST_CASE("a length no machine holds is an error and no line", "[robust]")
{
    Figure figure;
    for (const long long count :
         {1LL << 62, std::numeric_limits<long long>::max(), (1LL << 53) + 1}) {
        CHECK_THROWS(figure.plot().beginLine(count, "line"));
        CHECK_THROWS(figure.plot().beginPoints(count, "points"));
    }
    CHECK(figure.plot().lineCount() == 0);
    figure.setSize(640, 400);
    CHECK(paintable(figure.scene(everything())));
}

TEST_CASE("an axis is numbered with as many ticks as there is room for", "[robust]")
{
    // A part of a decade of a base this large was cut up into all of it.
    CHECK(secondsOf([] { CHECK(logSublabels(2.0, 3.0, 1e8).size() <= 4096); }) < 0.2);
    CHECK(secondsOf([] { CHECK(logSublabels(2.0, 2e3, 1e6).size() <= 4096); }) < 1.0);
    CHECK(ticksBetween(0.0, 1.0, kNaN).size() < 10'000);
    CHECK(ticksBetween(1e300, 1.0000001e300, 1.0).size() < 10'000);
    for (const double low : kOdd) {
        for (const double high : kOdd) {
            Figure figure;
            figure.setSize(640, 400);
            CHECK(figure.ticksBetween(FigureAxis::X, low, high, 500.0).values.size() < 10'000);
        }
    }
}

TEST_CASE("a file of any scene is numbers an image reads", "[robust]")
{
    Scene scene;
    scene.width = 640;
    scene.height = 400;
    scene.area = {0.0, 0.0, 640.0, 400.0};
    for (const double odd : {1e300, -1e300, kMax, kInf, kNaN}) {
        Mark mark;
        mark.kind = Mark::Kind::Segment;
        mark.from = Point(odd, 1.0);
        mark.to = Point(2.0, odd);
        mark.width = 1.0;
        mark.stroke = Rgba::of(1, 0, 0, 1);
        scene.over.push_back(mark);
    }
    const std::string svg = svgOf(scene);
    CHECK(svg.find('\0') == std::string::npos);
    CHECK(std::all_of(svg.begin(), svg.end(),
                      [](char c) { return c == '\n' || (c >= 0x20 && c < 0x7F); }));
    CHECK(svg.find("nan") == std::string::npos);
    CHECK(svg.find("inf") == std::string::npos);
}

TEST_CASE("a figure short of memory is the figure it was, once there is some", "[robust]")
{
    Figure figure = figureOfEach();
    const auto turned = [&](bool logarithmic) {
        FigureSettings settings = figure.settings();
        settings.xLog = settings.yLog = logarithmic;
        figure.setSettings(settings);
    };
    // Once each way, so that what a turn does to the view it has done.
    turned(true);
    (void)figure.scene();
    turned(false);
    const std::string before = svgOf(figure.scene());

    // Each turn is a tree of the points built anew, over the other scales.
    int failed = 0;
    for (double after = 0.0; after < 30'000.0; after = after * 1.12 + 1.0) {
        for (const bool logarithmic : {true, false}) {
            turned(logarithmic);
            const OutOfMemory out(static_cast<long long>(after));
            try {
                (void)figure.scene();
            }
            catch (const std::bad_alloc&) {
                ++failed;
            }
        }
    }
    CHECK(failed > 20);
    CHECK(svgOf(figure.scene()) == before);
}

TEST_CASE("a measure there was no memory for leaves the one before in force", "[robust]")
{
    Figure figure = figureOfEach();
    TextMeasure narrow;
    narrow.width = [](const std::string& text, TextRole) {
        return 5.0 * static_cast<double>(text.size());
    };
    narrow.height = [](TextRole) { return 11.0; };
    figure.setMeasure(narrow);
    const std::string before = svgOf(figure.scene());
    int failed = 0;
    for (long long after = 0; after < 12; ++after) {
        // Holding enough that it is held out of place, as a host's own is.
        TextMeasure wide;
        const std::string held(100, 'w');
        wide.width = [held](const std::string& text, TextRole) {
            return 50.0 * static_cast<double>(text.size());
        };
        wide.height = [held](TextRole) { return 60.0; };
        wide.digits = [held](TextRole) { return 60.0; };
        bool refused = false;
        {
            const OutOfMemory out(after);
            try {
                figure.setMeasure(std::move(wide));
            }
            catch (const std::bad_alloc&) {
                refused = true;
            }
        }
        if (refused) {
            ++failed;
            CHECK(svgOf(figure.scene()) == before);
        }
        else {
            figure.setMeasure(narrow);
        }
    }
    CHECK(failed > 0);
}
