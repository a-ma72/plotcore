// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

// plotcore.h, over plotcore::Figure. Every entry point catches: an exception
// that crossed into C, Python or Rust would end the process rather than fail
// the call.

#define PLOTCORE_C_BUILDING
#include "plotcore.h"

#include "plotcore/Figure.hpp"
#include "plotcore/Palettes.hpp"
#include "plotcore/Svg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace plotcore;

struct plotcore_figure
{
    /// How many of the host's functions the figure is in the middle of calling:
    /// its readers and its measure. First, so that it is there while the figure
    /// goes and lets go of them.
    int calling = 0;
    Figure figure;
};

struct plotcore_scene
{
    Scene scene;
    /// The marks as C reads them, their strings pointing into `scene`'s own.
    std::vector<plotcore_mark> under;
    std::vector<plotcore_mark> over;
    /// Each drawn line's runs, strips, triangles and markers as x, y pairs.
    struct Line
    {
        std::vector<std::vector<double>> runs;
        std::vector<std::vector<double>> values;
        std::vector<std::vector<double>> strips;
        std::vector<double> triangles;
        std::vector<double> markers;
        std::vector<double> bars;
        std::vector<double> barValues;
        std::vector<double> markerColours;
        std::vector<double> shades;
        std::vector<double> shadeColours;
        std::vector<int64_t> markerElements;
        std::vector<double> markerValues;
        std::vector<double> area;
        std::vector<std::vector<double>> rings;
        std::vector<std::vector<double>> ringValues;
    };
    std::vector<Line> lines;
    /// The figure's text sizes when the scene was made, which a file of it is
    /// set at; and the file last written, for the second call of a host that
    /// asked how long it is.
    SvgOptions svg;
    mutable std::string written;
    mutable std::string writtenFamily;
    mutable bool hasWritten = false;
};

namespace {

thread_local std::string lastError;

/// `status`, and what it is about: `why`, and `what` after it. The text is an
/// allocation, which a failure for want of memory may not have either, and what
/// is thrown from here is caught by nobody: then the status goes without one.
plotcore_status fail(plotcore_status status, std::string_view why,
                     std::string_view what = {}) noexcept
{
    try {
        lastError.assign(why);
        lastError.append(what);
    }
    catch (...) {
        lastError.clear();
    }
    return status;
}

/// Run `body`, which returns a status, with every exception turned into one.
/// What an entry point does before it is what cannot throw: tests of its
/// arguments, and the plot's own questions about a line.
template<typename Body>
plotcore_status guarded(Body&& body) noexcept
{
    lastError.clear();
    try {
        return body();
    }
    catch (const std::bad_alloc&) {
        return fail(PLOTCORE_ERROR_INTERNAL, "out of memory");
    }
    catch (const std::exception& error) {
        return fail(PLOTCORE_ERROR_INTERNAL, error.what());
    }
    catch (...) {
        return fail(PLOTCORE_ERROR_INTERNAL, "unknown failure");
    }
}

/// The same for an entry point that answers with something else: `otherwise`,
/// where `body` threw.
template<typename Answer, typename Body>
Answer answered(Answer otherwise, Body&& body) noexcept
{
    try {
        return body();
    }
    catch (...) {
        return otherwise;
    }
}

plotcore_rgba rgbaOf(const Rgba& colour)
{
    return plotcore_rgba{colour.red, colour.green, colour.blue, colour.alpha};
}

/// A colour as a host states it, each channel held to what a channel is and
/// what is no number dark, or clear: two colours mixed with a strength outside
/// 0 to 1 are none.
Rgba colourOf(const plotcore_rgba& colour)
{
    const auto channel = [](double value) {
        return std::isnan(value) ? 0.0 : std::clamp(value, 0.0, 1.0);
    };
    return Rgba::of(channel(colour.red), channel(colour.green), channel(colour.blue),
                    channel(colour.alpha));
}

/// Held while the figure calls a function of the host's.
class Calling
{
public:
    explicit Calling(plotcore_figure& figure) : figure_(figure) { ++figure_.calling; }
    ~Calling() { --figure_.calling; }
    Calling(const Calling&) = delete;
    Calling& operator=(const Calling&) = delete;

private:
    plotcore_figure& figure_;
};

/// Whether a call would change a figure that is waiting for the host. A reader
/// that cleared the figure asking it, or let it go, took from under it the line
/// it was read for. What only looks takes a const figure, and may.
bool busy(const plotcore_figure*)
{
    return false;
}

bool busy(plotcore_figure* figure)
{
    return figure->calling > 0;
}

constexpr const char* kBusy = "the figure is calling the host, which may ask it and not change it";

/// A reader's context, let go of once with the last copy of the function that
/// holds it.
std::shared_ptr<void> heldFor(plotcore_figure* figure, void* context, plotcore_free_context release)
{
    return {context, [figure, release](void* held) {
                if (release != nullptr) {
                    const Calling calling(*figure);
                    release(held);
                }
            }};
}

/// A number as the whole one it stands for, up to `most`. A cast has no answer
/// for one past what it is cast to.
template<typename Whole>
Whole wholeOf(double value, double most)
{
    return static_cast<Whole>(std::clamp(value, 0.0, most));
}

/// The largest index a setting may name, and the largest element: every whole
/// number a double counts.
constexpr double kMostIndex = 2147483647.0;
constexpr double kMostElement = 9007199254740992.0;

static_assert(static_cast<int>(MarkerShape::Plus) == PLOTCORE_MARKER_PLUS &&
              static_cast<int>(Mark::Kind::Marker) == PLOTCORE_MARK_MARKER);
static_assert(kMarkerSquare == PLOTCORE_MARKER_SQUARE_SIDE);

plotcore_mark markOf(const Mark& mark)
{
    plotcore_mark out{};
    out.kind = static_cast<int32_t>(mark.kind);
    out.layer = static_cast<int32_t>(mark.layer);
    out.clipped = mark.clipped ? 1 : 0;
    out.dashed = mark.dashed ? 1 : 0;
    out.x0 = mark.from.x();
    out.y0 = mark.from.y();
    out.x1 = mark.to.x();
    out.y1 = mark.to.y();
    out.fill = rgbaOf(mark.fill);
    out.stroke = rgbaOf(mark.stroke);
    out.width = mark.width;
    out.radius = mark.radius;
    out.fill_to = rgbaOf(mark.fillTo);
    out.shape = static_cast<int32_t>(mark.shape);
    if (mark.kind == Mark::Kind::Text) {
        const TextItem& text = mark.text;
        out.role = static_cast<int32_t>(text.role);
        out.across = static_cast<int32_t>(text.across);
        out.down = static_cast<int32_t>(text.down);
        out.colour = rgbaOf(text.colour);
        out.turn = text.turn;
        out.raise = text.raise;
        out.text = text.text.c_str();
        out.base = text.base.c_str();
        out.exponent = text.exponent.c_str();
    }
    return out;
}

plotcore_rect rectOf(const PaneRect& rect)
{
    return plotcore_rect{rect.x, rect.y, rect.width, rect.height};
}

Modifiers modifiersOf(int32_t bits)
{
    return Modifiers{(bits & PLOTCORE_SHIFT) != 0, (bits & PLOTCORE_CONTROL) != 0,
                     (bits & PLOTCORE_ALT) != 0};
}

Button buttonOf(plotcore_button button)
{
    switch (button) {
    case PLOTCORE_BUTTON_MIDDLE:
        return Button::Middle;
    case PLOTCORE_BUTTON_RIGHT:
        return Button::Right;
    case PLOTCORE_BUTTON_LEFT:
        break;
    }
    return Button::Left;
}

bool hasLine(const plotcore_figure* figure, int32_t line)
{
    return line >= 0 && line < figure->figure.plot().lineCount();
}

bool isPoints(const plotcore_figure* figure, int32_t line)
{
    return figure->figure.plot().kind(line) == LineKind::Points;
}

/// Whether it is a line in the first sense: elements along the figure's x,
/// which is what a reader and dashed stretches are of.
bool isLine(const plotcore_figure* figure, int32_t line)
{
    return figure->figure.plot().kind(line) == LineKind::Line;
}

/// Whether its elements lie along the figure's x, a line's or a band's: what a
/// time base and an index axis are of.
bool isAlongX(const plotcore_figure* figure, int32_t line)
{
    const LineKind kind = figure->figure.plot().kind(line);
    return kind == LineKind::Line || kind == LineKind::Band;
}

static_assert(static_cast<int>(LineKind::Line) == PLOTCORE_LINE &&
              static_cast<int>(LineKind::Points) == PLOTCORE_POINTS &&
              static_cast<int>(LineKind::Path) == PLOTCORE_PATH &&
              static_cast<int>(LineKind::Bins) == PLOTCORE_BINS &&
              static_cast<int>(LineKind::Band) == PLOTCORE_BAND &&
              static_cast<int>(LineKind::Grid) == PLOTCORE_GRID);

bool isRamp(std::string_view name)
{
    const auto& ramps = rampNames();
    return std::find(ramps.begin(), ramps.end(), name) != ramps.end();
}

plotcore_status noLine(int32_t line)
{
    return fail(PLOTCORE_ERROR_RANGE, "no line ", std::to_string(line));
}

plotcore_status noSetting(const char* name)
{
    return fail(PLOTCORE_ERROR_ARGUMENT, "no such setting: ", name != nullptr ? name : "(null)");
}

plotcore_status copyText(const std::string& text, char* buffer, int64_t capacity, int64_t* length)
{
    if (length != nullptr) {
        *length = static_cast<int64_t>(text.size());
    }
    if (buffer != nullptr && capacity > 0) {
        const auto count =
            std::min<std::size_t>(text.size(), static_cast<std::size_t>(capacity - 1));
        std::memcpy(buffer, text.data(), count);
        buffer[count] = '\0';
    }
    return PLOTCORE_OK;
}

// --- the names a setting goes by ------------------------------------------------

template<typename Member>
struct Field
{
    const char* name;
    Member member;
};

const Field<bool FigureSettings::*> kBools[] = {
    {"xLog", &FigureSettings::xLog},
    {"yLog", &FigureSettings::yLog},
    {"flipped", &FigureSettings::flipped},
    {"minorNumbers", &FigureSettings::minorNumbers},
    {"markers", &FigureSettings::markers},
    {"cursor", &FigureSettings::cursor},
    {"legend", &FigureSettings::legend},
    {"bundle", &FigureSettings::bundle},
    {"dark", &FigureSettings::dark},
    {"paper", &FigureSettings::paper},
    {"stacked", &FigureSettings::stacked},
    {"readout", &FigureSettings::readout},
    {"bandReadout", &FigureSettings::bandReadout},
    {"paneMessage", &FigureSettings::paneMessage},
    {"lineGestures", &FigureSettings::lineGestures},
    {"pointGestures", &FigureSettings::pointGestures},
    {"pointLabels", &FigureSettings::pointLabels},
    {"viewGestures", &FigureSettings::viewGestures},
    {"pointClicks", &FigureSettings::pointClicks},
    {"xAxis", &FigureSettings::xAxis},
    {"yAxis", &FigureSettings::yAxis},
    {"colourReversed", &FigureSettings::colourReversed},
    {"colourLog", &FigureSettings::colourLog},
    {"colourBar", &FigureSettings::colourBar},
    {"viewAsStated", &FigureSettings::viewAsStated},
    {"xClock", &FigureSettings::xClock},
    {"decimalComma", &FigureSettings::decimalComma},
};

const Field<double FigureSettings::*> kNumbers[] = {
    {"gridStepX", &FigureSettings::gridStepX},         {"gridStepY", &FigureSettings::gridStepY},
    {"xLogBase", &FigureSettings::xLogBase},           {"yLogBase", &FigureSettings::yLogBase},
    {"colourLogBase", &FigureSettings::colourLogBase}, {"colourLow", &FigureSettings::colourLow},
    {"colourHigh", &FigureSettings::colourHigh},       {"fitXLow", &FigureSettings::fitXLow},
    {"fitXHigh", &FigureSettings::fitXHigh},           {"fitYLow", &FigureSettings::fitYLow},
    {"fitYHigh", &FigureSettings::fitYHigh},
};

const Field<std::string FigureSettings::*> kTexts[] = {
    {"title", &FigureSettings::title},
    {"xLabel", &FigureSettings::xLabel},
    {"yLabel", &FigureSettings::yLabel},
    {"colourLabel", &FigureSettings::colourLabel},
};

// One line's settings, by the names a saved view writes for each line.
const Field<bool LineSettings::*> kLineBools[] = {
    {"visible", &LineSettings::visible},
    {"ownAxis", &LineSettings::ownAxis},
    {"ownXAxis", &LineSettings::ownXAxis},
    {"xAxisClock", &LineSettings::xAxisClock},
    {"axisFixed", &LineSettings::axisFixed},
    {"pickable", &LineSettings::pickable},
    {"legend", &LineSettings::legend},
    {"emphasised", &LineSettings::emphasised},
    {"front", &LineSettings::front},
    {"markerFilled", &LineSettings::markerFilled},
    {"colourByValue", &LineSettings::colourByValue},
    {"steps", &LineSettings::steps},
    {"valueBar", &LineSettings::valueBar},
};

const Field<double LineSettings::*> kLineNumbers[] = {
    {"scale", &LineSettings::scale},
    {"shift", &LineSettings::shift},
    {"width", &LineSettings::width},
    {"markerSize", &LineSettings::markerSize},
    {"colourValue", &LineSettings::colourValue},
    {"casingWidth", &LineSettings::casingWidth},
    {"xFactor", &LineSettings::xFactor},
    {"xOffset", &LineSettings::xOffset},
    {"yFactor", &LineSettings::yFactor},
    {"yOffset", &LineSettings::yOffset},
};

const Field<std::string LineSettings::*> kLineTexts[] = {
    {"axisLabel", &LineSettings::axisLabel},
    {"xAxisLabel", &LineSettings::xAxisLabel},
    {"legendGroup", &LineSettings::legendGroup},
};

// Colours that are none until set, and none again at an alpha below 0.
const Field<std::optional<Rgba> FigureSettings::*> kOptionalColours[] = {
    {"colourMissing", &FigureSettings::colourMissing},
    {"groundColour", &FigureSettings::groundColour},
    {"paneColour", &FigureSettings::paneColour},
    {"bandFillColour", &FigureSettings::bandFillColour},
    {"bandEdgeColour", &FigureSettings::bandEdgeColour},
    {"readoutGroundColour", &FigureSettings::readoutGroundColour},
    {"readoutInkColour", &FigureSettings::readoutInkColour},
};

const Field<Rgba LineColours::*> kColours[] = {
    {"colours.single", &LineColours::single},
    {"colours.rangeFrom", &LineColours::rangeFrom},
    {"colours.rangeTo", &LineColours::rangeTo},
};

const Field<double FigureStyle::*> kStyle[] = {
    {"tickPixels", &FigureStyle::tickPixels},
    {"tickMinorPixels", &FigureStyle::tickMinorPixels},
    {"titlePixels", &FigureStyle::titlePixels},
    {"axisNamePixels", &FigureStyle::axisNamePixels},
    {"legendPixels", &FigureStyle::legendPixels},
    {"notePixels", &FigureStyle::notePixels},
    {"gapXS", &FigureStyle::gapXS},
    {"gapS", &FigureStyle::gapS},
    {"gapM", &FigureStyle::gapM},
    {"gapL", &FigureStyle::gapL},
    {"s3", &FigureStyle::s3},
    {"s9", &FigureStyle::s9},
    {"labelMargin", &FigureStyle::labelMargin},
    {"accentWidth", &FigureStyle::accentWidth},
    {"ruleWidth", &FigureStyle::ruleWidth},
    {"tickLength", &FigureStyle::tickLength},
    {"exponentRaise", &FigureStyle::exponentRaise},
    {"lineWidth", &FigureStyle::lineWidth},
    {"markerSize", &FigureStyle::markerSize},
    {"dashLength", &FigureStyle::dashLength},
    {"dashGap", &FigureStyle::dashGap},
    {"dotGap", &FigureStyle::dotGap},
    {"binFill", &FigureStyle::binFill},
    {"bandFill", &FigureStyle::bandFill},
    {"legendWidth", &FigureStyle::legendWidth},
    {"legendHeight", &FigureStyle::legendHeight},
    {"radius", &FigureStyle::radius},
    {"pointerSize", &FigureStyle::pointerSize},
    {"legendSwatch", &FigureStyle::legendSwatch},
    {"valueBarWidth", &FigureStyle::valueBarWidth},
    {"tagWidth", &FigureStyle::tagWidth},
    {"dragDistance", &FigureStyle::dragDistance},
};

template<typename Member, std::size_t N>
const Field<Member>* find(const Field<Member> (&table)[N], const char* name)
{
    if (name == nullptr) {
        return nullptr;
    }
    const std::string_view wanted(name);
    for (const Field<Member>& field : table) {
        if (wanted == field.name) {
            return &field;
        }
    }
    return nullptr;
}

const char* const kGrids[] = {"none", "loose", "dense", "custom"};
const char* const kCorners[] = {"top-left", "top-right", "bottom-left", "bottom-right"};

bool gridOf(std::string_view name, GridMode& mode)
{
    const GridMode modes[] = {GridMode::None, GridMode::Loose, GridMode::Dense, GridMode::Custom};
    for (std::size_t i = 0; i < 4; ++i) {
        if (name == kGrids[i]) {
            mode = modes[i];
            return true;
        }
    }
    return false;
}

const char* gridName(GridMode mode)
{
    switch (mode) {
    case GridMode::None:
        return kGrids[0];
    case GridMode::Dense:
        return kGrids[2];
    case GridMode::Custom:
        return kGrids[3];
    case GridMode::Loose:
        break;
    }
    return kGrids[1];
}

bool cornerOf(std::string_view name, Corner& corner)
{
    const Corner corners[] = {Corner::TopLeft, Corner::TopRight, Corner::BottomLeft,
                              Corner::BottomRight};
    for (std::size_t i = 0; i < 4; ++i) {
        if (name == kCorners[i]) {
            corner = corners[i];
            return true;
        }
    }
    return false;
}

const char* cornerName(Corner corner)
{
    return kCorners[static_cast<int>(corner)];
}

bool isColourMode(std::string_view mode)
{
    if (mode == "same" || mode == "range") {
        return true;
    }
    const auto& palettes = paletteNames();
    const auto& ramps = rampNames();
    return std::find(palettes.begin(), palettes.end(), mode) != palettes.end() ||
           std::find(ramps.begin(), ramps.end(), mode) != ramps.end();
}

} // namespace

// --- the library ------------------------------------------------------------------------

int32_t plotcore_abi_version(void)
{
    return PLOTCORE_ABI_VERSION;
}

const char* plotcore_version(void)
{
    return PLOTCORE_VERSION_STRING;
}

const char* plotcore_last_error(void)
{
    return lastError.c_str();
}

int32_t plotcore_palette_count(void)
{
    return answered<int32_t>(
        0, [&]() -> int32_t { return static_cast<int32_t>(paletteNames().size()); });
}

const char* plotcore_palette_name(int32_t index)
{
    return answered<const char*>(nullptr, [&]() -> const char* {
        const auto& names = paletteNames();
        return index >= 0 && static_cast<std::size_t>(index) < names.size()
                   ? names[static_cast<std::size_t>(index)].c_str()
                   : nullptr;
    });
}

int32_t plotcore_ramp_count(void)
{
    return answered<int32_t>(0,
                             [&]() -> int32_t { return static_cast<int32_t>(rampNames().size()); });
}

const char* plotcore_ramp_name(int32_t index)
{
    return answered<const char*>(nullptr, [&]() -> const char* {
        const auto& names = rampNames();
        return index >= 0 && static_cast<std::size_t>(index) < names.size()
                   ? names[static_cast<std::size_t>(index)].c_str()
                   : nullptr;
    });
}

int32_t plotcore_palette(const char* name, int32_t on_dark, plotcore_rgba* out, int32_t capacity)
{
    return answered<int32_t>(-1, [&]() -> int32_t {
        if (name == nullptr) {
            return -1;
        }
        std::optional<std::vector<Rgba>> stops = palette(name, on_dark != 0);
        if (!stops.has_value()) {
            stops = ramp(name);
        }
        if (!stops.has_value()) {
            return -1;
        }
        for (int32_t i = 0;
             out != nullptr && i < capacity && static_cast<std::size_t>(i) < stops->size(); ++i) {
            out[i] = rgbaOf((*stops)[static_cast<std::size_t>(i)]);
        }
        return static_cast<int32_t>(stops->size());
    });
}

plotcore_status plotcore_ramp_colour(const char* name, double position, int32_t reversed,
                                     plotcore_rgba* out)
{
    return guarded([&]() -> plotcore_status {
        if (name == nullptr || std::isnan(position)) {
            return fail(PLOTCORE_ERROR_ARGUMENT,
                        "a map's colour is asked by its name and a position");
        }
        const std::optional<Rgba> colour = rampColour(name, position, reversed != 0);
        if (!colour.has_value()) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "no map named ", name);
        }
        if (out != nullptr) {
            *out = rgbaOf(*colour);
        }
        lastError.clear();
        return PLOTCORE_OK;
    });
}

// --- a figure ---------------------------------------------------------------------------

plotcore_figure* plotcore_figure_new(void)
{
    try {
        return new plotcore_figure;
    }
    catch (...) {
        fail(PLOTCORE_ERROR_INTERNAL, "out of memory");
        return nullptr;
    }
}

void plotcore_figure_free(plotcore_figure* figure)
{
    // Out of a function it is calling a figure cannot go: there is no figure to
    // come back to. It is left where it is, which is a leak and no crash.
    if (figure != nullptr && busy(figure)) {
        return;
    }
    delete figure;
}

// Every call that returns a status opens with this, which is what lets the
// last error be empty after one that did not fail.
#define PLOTCORE_NEED(figure)                                                                      \
    lastError.clear();                                                                             \
    if ((figure) == nullptr) {                                                                     \
        return fail(PLOTCORE_ERROR_ARGUMENT, "no figure");                                         \
    }                                                                                              \
    if (busy(figure)) {                                                                            \
        return fail(PLOTCORE_ERROR_STATE, kBusy);                                                  \
    }

#define PLOTCORE_NEED_LINE(figure, line)                                                           \
    PLOTCORE_NEED(figure)                                                                          \
    if (!hasLine((figure), (line))) {                                                              \
        return noLine(line);                                                                       \
    }

// --- lines ----------------------------------------------------------------------------------

plotcore_status plotcore_add_line(plotcore_figure* figure, const double* values, int64_t count,
                                  const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || (values == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no values");
    }
    return guarded([&] {
        const int index = figure->figure.plot().addLine(values, count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_begin_line(plotcore_figure* figure, int64_t count, const char* name,
                                    int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a line cannot be shorter than nothing");
    }
    return guarded([&] {
        const int index = figure->figure.plot().beginLine(count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_reserve_line(plotcore_figure* figure, const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        const int index = figure->figure.plot().reserveLine(name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_begin_reserved_line(plotcore_figure* figure, int32_t line, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a line cannot be shorter than nothing");
    }
    if (!figure->figure.plot().reserved(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the line is not reserved, or begun already");
    }
    return guarded([&] {
        figure->figure.plot().beginReservedLine(line, count);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_append_line(plotcore_figure* figure, int32_t line, const double* values,
                                     int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || (values == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no values");
    }
    if (figure->figure.plot().finished(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the line is finished");
    }
    if (figure->figure.plot().reserved(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the line is reserved: plotcore_begin_reserved_line");
    }
    if (isPoints(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "a scatter takes points: plotcore_append_points");
    }
    return guarded([&] {
        figure->figure.plot().appendToLine(line, values, count);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_finish_line(plotcore_figure* figure, int32_t line)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (figure->figure.plot().finished(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the line is finished");
    }
    if (figure->figure.plot().reserved(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the line is reserved: plotcore_begin_reserved_line");
    }
    return guarded([&] {
        figure->figure.plot().finishLine(line);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_reader(plotcore_figure* figure, int32_t line,
                                         plotcore_reader reader, void* context,
                                         plotcore_free_context release)
{
    PLOTCORE_NEED_LINE(figure, line)
    // Refused before it is taken, the context is still the caller's, as it is
    // for no such line: a binding that let it go on a refusal let it go twice.
    if (!isLine(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "only a line reads: every other kind is held whole");
    }
    return guarded([&] {
        if (reader == nullptr) {
            if (release != nullptr) {
                release(context);
            }
            figure->figure.plot().setLineReader(line, {});
            return PLOTCORE_OK;
        }
        // Held by a shared pointer so the context is let go exactly once,
        // however many copies of the function the plot makes.
        const std::shared_ptr<void> held = heldFor(figure, context, release);
        figure->figure.plot().setLineReader(
            line, [figure, reader, held](long long first, long long count, double* out) {
                const Calling calling(*figure);
                return reader(held.get(), first, count, out) != 0;
            });
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_remove_line(plotcore_figure* figure, int32_t line)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        figure->figure.removeLine(line);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_clear(plotcore_figure* figure)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.clear();
        return PLOTCORE_OK;
    });
}

int32_t plotcore_line_count(const plotcore_figure* figure)
{
    return figure != nullptr ? figure->figure.plot().lineCount() : 0;
}

int64_t plotcore_line_length(const plotcore_figure* figure, int32_t line)
{
    return figure != nullptr && hasLine(figure, line) ? figure->figure.plot().length(line) : -1;
}

plotcore_status plotcore_set_line_name(plotcore_figure* figure, int32_t line, const char* name)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        figure->figure.plot().setName(line, name != nullptr ? name : "");
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_line_extent(const plotcore_figure* figure, int32_t line, double* minimum,
                                     double* maximum)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        const LineExtent extent = figure->figure.plot().extent(line);
        if (!extent.finite) {
            return fail(PLOTCORE_ERROR_STATE, "the line has no finite value");
        }
        if (minimum != nullptr) {
            *minimum = extent.minimum;
        }
        if (maximum != nullptr) {
            *maximum = extent.maximum;
        }
        return PLOTCORE_OK;
    });
}

int64_t plotcore_line_base_bucket(const plotcore_figure* figure, int32_t line)
{
    return figure != nullptr && hasLine(figure, line) ? figure->figure.plot().baseBucket(line) : -1;
}

plotcore_status plotcore_get_line_name(const plotcore_figure* figure, int32_t line, char* buffer,
                                       int64_t capacity, int64_t* length)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded(
        [&] { return copyText(figure->figure.plot().name(line), buffer, capacity, length); });
}

int32_t plotcore_line_ready(const plotcore_figure* figure, int32_t line)
{
    if (figure == nullptr || !hasLine(figure, line)) {
        return -1;
    }
    return figure->figure.plot().ready(line) ? 1 : 0;
}

int32_t plotcore_line_has_time(const plotcore_figure* figure, int32_t line)
{
    return figure != nullptr && hasLine(figure, line) && figure->figure.plot().hasTime(line) ? 1
                                                                                             : 0;
}

int32_t plotcore_line_has_dashes(const plotcore_figure* figure, int32_t line)
{
    if (figure == nullptr || !hasLine(figure, line)) {
        return 0;
    }
    try {
        return figure->figure.plot().dashedStretches(line).empty() ? 0 : 1;
    }
    catch (...) {
        return 0;
    }
}

int32_t plotcore_line_kind(const plotcore_figure* figure, int32_t line)
{
    if (figure == nullptr || !hasLine(figure, line)) {
        return -1;
    }
    return static_cast<int32_t>(figure->figure.plot().kind(line));
}

// --- points -------------------------------------------------------------------------------------

plotcore_status plotcore_add_points(plotcore_figure* figure, const double* x, const double* y,
                                    int64_t count, const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || ((x == nullptr || y == nullptr) && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "points need an x and a y each");
    }
    if (count > kMaxScatterPoints) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a scatter holds at most 2^31 - 2 points");
    }
    return guarded([&] {
        const int index = figure->figure.plot().addPoints(x, y, count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_add_path(plotcore_figure* figure, const double* x, const double* y,
                                  int64_t count, const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || ((x == nullptr || y == nullptr) && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a path's points need an x and a y each");
    }
    return guarded([&] {
        const int index = figure->figure.plot().addPath(x, y, count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_add_bins(plotcore_figure* figure, const double* edges,
                                  const double* counts, int64_t count, const char* name,
                                  int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || ((edges == nullptr || counts == nullptr) && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "bins need their edges and their counts");
    }
    for (int64_t i = 0; count > 0 && i <= count; ++i) {
        if (!std::isfinite(edges[i]) || (i > 0 && !(edges[i] > edges[i - 1]))) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "a histogram's edges are finite and ascending");
        }
    }
    return guarded([&] {
        const int index =
            figure->figure.plot().addBins(edges, counts, count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_add_band(plotcore_figure* figure, const double* low, const double* high,
                                  int64_t count, const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || ((low == nullptr || high == nullptr) && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a band needs its low and its high curve");
    }
    return guarded([&] {
        const int index =
            figure->figure.plot().addBand(low, high, count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_add_envelope(plotcore_figure* figure, const int32_t* lines, int64_t count,
                                      const char* name, int32_t mean, int32_t* line)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (count < 0 || (lines == nullptr && count > 0)) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "an envelope needs its lines");
        }
        std::vector<int> members(lines, lines + count);
        for (const int member : members) {
            if (!hasLine(figure, member)) {
                return noLine(member);
            }
            if (!isLine(figure, member)) {
                return fail(PLOTCORE_ERROR_STATE, "an envelope is of lines");
            }
        }
        const int index =
            figure->figure.plot().addEnvelope(members, name != nullptr ? name : "", mean != 0);
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_envelope_lines(const plotcore_figure* figure, int32_t line, int32_t* lines,
                                        int64_t capacity, int64_t* count)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        const std::vector<int> members = figure->figure.plot().envelopeOf(line);
        if (count != nullptr) {
            *count = static_cast<int64_t>(members.size());
        }
        for (std::size_t i = 0;
             lines != nullptr && static_cast<int64_t>(i) < capacity && i < members.size(); ++i) {
            lines[i] = members[i];
        }
        return PLOTCORE_OK;
    });
}

namespace {

/// Why a map's nodes and values will not do, or nothing when they will.
const char* gridFault(const double* x, int64_t xCount, const double* y, int64_t yCount,
                      const double* values)
{
    if (xCount < 0 || yCount < 0 || (xCount > 0 && x == nullptr) || (yCount > 0 && y == nullptr) ||
        (xCount > 0 && yCount > 0 && values == nullptr)) {
        return "a map needs its nodes and its values";
    }
    if (yCount > 0 && xCount > std::numeric_limits<int64_t>::max() / yCount) {
        return "a map of more values than can be counted";
    }
    for (const auto& [nodes, count] : {std::pair{x, xCount}, std::pair{y, yCount}}) {
        for (int64_t i = 0; i < count; ++i) {
            if (!std::isfinite(nodes[i]) || (i > 0 && !(nodes[i] > nodes[i - 1]))) {
                return "a map's nodes are finite and ascending";
            }
        }
    }
    return nullptr;
}

} // namespace

plotcore_status plotcore_add_grid(plotcore_figure* figure, const double* x, int64_t x_count,
                                  const double* y, int64_t y_count, const double* values,
                                  const char* name, int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (const char* fault = gridFault(x, x_count, y, y_count, values)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, fault);
    }
    return guarded([&] {
        const int index = figure->figure.plot().addGrid(x, x_count, y, y_count, values,
                                                        name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_grid(plotcore_figure* figure, int32_t line, const double* x,
                                  int64_t x_count, const double* y, int64_t y_count,
                                  const double* values)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (figure->figure.plot().kind(line) != LineKind::Grid) {
        return fail(PLOTCORE_ERROR_STATE, "only a map is a grid of values");
    }
    if (const char* fault = gridFault(x, x_count, y, y_count, values)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, fault);
    }
    return guarded([&] {
        figure->figure.plot().setGrid(line, x, x_count, y, y_count, values);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_grid_mask(plotcore_figure* figure, int32_t line, const uint8_t* mask,
                                       int64_t count, plotcore_rgba colour, int32_t hatch)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (figure->figure.plot().kind(line) != LineKind::Grid) {
        return fail(PLOTCORE_ERROR_STATE, "only a map's tiles are masked");
    }
    if (mask != nullptr && count > 0 && count != figure->figure.plot().length(line)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a mask is a flag a value of the map");
    }
    return guarded([&] {
        figure->figure.plot().setGridMask(line, mask, mask != nullptr ? count : 0, colourOf(colour),
                                          hatch != 0);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_begin_points(plotcore_figure* figure, int64_t count, const char* name,
                                      int32_t* line)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || count > kMaxScatterPoints) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a scatter holds from none to 2^31 - 2 points");
    }
    return guarded([&] {
        const int index = figure->figure.plot().beginPoints(count, name != nullptr ? name : "");
        if (line != nullptr) {
            *line = index;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_append_points(plotcore_figure* figure, int32_t line, const double* x,
                                       const double* y, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || ((x == nullptr || y == nullptr) && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "points need an x and a y each");
    }
    if (!isPoints(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "a line takes values: plotcore_append_line");
    }
    if (figure->figure.plot().ready(line)) {
        return fail(PLOTCORE_ERROR_STATE, "the scatter is finished");
    }
    return guarded([&] {
        figure->figure.plot().appendPoints(line, x, y, count);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_point_values(plotcore_figure* figure, int32_t line,
                                          const double* values, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (!isPoints(figure, line) || !figure->figure.plot().ready(line)) {
        return fail(PLOTCORE_ERROR_STATE, "values go to a finished scatter");
    }
    if (values != nullptr && count > 0 && count != figure->figure.plot().length(line)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a value a point");
    }
    return guarded([&] {
        figure->figure.plot().setPointValues(line, values, values != nullptr ? count : 0);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_point_colours(plotcore_figure* figure, int32_t line,
                                           const uint8_t* rgba, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (!isPoints(figure, line) || !figure->figure.plot().ready(line)) {
        return fail(PLOTCORE_ERROR_STATE, "colours go to a finished scatter");
    }
    if (rgba != nullptr && count > 0 && count != figure->figure.plot().length(line)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a colour a point");
    }
    return guarded([&] {
        figure->figure.plot().setPointColours(line, rgba, rgba != nullptr ? count : 0);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_point_labels(plotcore_figure* figure, int32_t line,
                                          const char* const* labels, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        if (!isPoints(figure, line) || !figure->figure.plot().ready(line)) {
            return fail(PLOTCORE_ERROR_STATE, "labels go to a finished scatter");
        }
        if (labels != nullptr && count > 0 && count != figure->figure.plot().length(line)) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "a label a point");
        }
        std::vector<std::string> copied;
        if (labels != nullptr && count > 0) {
            copied.reserve(static_cast<std::size_t>(count));
            for (int64_t i = 0; i < count; ++i) {
                copied.emplace_back(labels[i] != nullptr ? labels[i] : "");
            }
        }
        figure->figure.plot().setPointLabels(line, std::move(copied));
        return PLOTCORE_OK;
    });
}

int32_t plotcore_point_at(plotcore_figure* figure, double px, double py, double reach,
                          int32_t points_only, plotcore_picked* out)
{
    if (figure == nullptr || busy(figure)) {
        return 0;
    }
    try {
        const std::optional<Picked> picked =
            figure->figure.pointAt(px, py, reach, points_only != 0);
        if (!picked.has_value()) {
            return 0;
        }
        if (out != nullptr) {
            *out = plotcore_picked{picked->line, picked->element, picked->x, picked->y};
        }
        return 1;
    }
    catch (...) {
        return 0;
    }
}

int64_t plotcore_selection_count(const plotcore_figure* figure, int32_t line)
{
    return answered<int64_t>(0, [&]() -> int64_t {
        return figure != nullptr ? figure->figure.selectionCount(line) : 0;
    });
}

plotcore_status plotcore_get_selection(const plotcore_figure* figure, int32_t line,
                                       int64_t* elements, int64_t capacity, int64_t* count)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        const std::vector<long long> chosen = figure->figure.selection(line);
        if (count != nullptr) {
            *count = static_cast<int64_t>(chosen.size());
        }
        for (std::size_t i = 0;
             elements != nullptr && static_cast<int64_t>(i) < capacity && i < chosen.size(); ++i) {
            elements[i] = chosen[i];
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_points_in(plotcore_figure* figure, double x0, double y0, double x1,
                                   double y1, int32_t* lines, int64_t* elements, int64_t capacity,
                                   int64_t* count)
{
    if (figure == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no figure");
    }
    return guarded([&] {
        const std::vector<PointRef> found = figure->figure.pointsIn(x0, y0, x1, y1);
        if (count != nullptr) {
            *count = static_cast<int64_t>(found.size());
        }
        for (std::size_t i = 0; static_cast<int64_t>(i) < capacity && i < found.size(); ++i) {
            if (lines != nullptr) {
                lines[i] = found[i].line;
            }
            if (elements != nullptr) {
                elements[i] = found[i].element;
            }
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_selection(plotcore_figure* figure, int32_t line,
                                       const int64_t* elements, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || (elements == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no elements");
    }
    if (!isPoints(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "only a scatter's points are selected");
    }
    return guarded([&] {
        std::vector<long long> chosen(elements, elements + count);
        figure->figure.setSelection(line, chosen);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_clear_selection(plotcore_figure* figure)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        figure->figure.clearSelection();
        return PLOTCORE_OK;
    });
}

uint64_t plotcore_selection_version(const plotcore_figure* figure)
{
    return figure != nullptr ? figure->figure.selectionVersion() : 0;
}

// --- x ----------------------------------------------------------------------------------------

plotcore_status plotcore_set_index_axis(plotcore_figure* figure, double start, double step)
{
    PLOTCORE_NEED(figure)
    if (!std::isfinite(start) || !std::isfinite(step) || step == 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "an index axis needs a finite start and step");
    }
    return guarded([&] {
        figure->figure.plot().setIndexAxis(start, step);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_time(plotcore_figure* figure, const double* values, int64_t count)
{
    PLOTCORE_NEED(figure)
    if (count < 0 || (values == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no times");
    }
    return guarded([&] {
        figure->figure.plot().setTime(values, count);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_time(plotcore_figure* figure, int32_t line, const double* values,
                                       int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || (values == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no times");
    }
    if (!isAlongX(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "a scatter's, a path's or bins' x is their own");
    }
    return guarded([&] {
        figure->figure.plot().setLineTime(line, values, count);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_time_reader(plotcore_figure* figure, int32_t line, int64_t count,
                                              plotcore_reader reader, void* context,
                                              plotcore_free_context release)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a negative count");
    }
    if (!isLine(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE,
                    "only a line reads its time: every other kind's is whole");
    }
    return guarded([&] {
        if (reader == nullptr || count == 0) {
            if (release != nullptr) {
                release(context);
            }
            figure->figure.plot().setLineTimeReader(line, 0, {});
            return PLOTCORE_OK;
        }
        // Held as a line's reader is, and let go by the plot when it lets go
        // of the function -- which a failed read is.
        const std::shared_ptr<void> held = heldFor(figure, context, release);
        figure->figure.plot().setLineTimeReader(
            line, count, [figure, reader, held](long long first, long long n, double* out) {
                const Calling calling(*figure);
                return reader(held.get(), first, n, out) != 0;
            });
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_index_axis(plotcore_figure* figure, int32_t line, double start,
                                             double step)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (!std::isfinite(start) || !std::isfinite(step) || step == 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "an index axis is a finite start and step");
    }
    if (!isAlongX(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "a scatter's, a path's or bins' x is their own");
    }
    return guarded([&] {
        figure->figure.plot().setLineIndexAxis(line, start, step);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_dashed(plotcore_figure* figure, int32_t line,
                                         const uint8_t* flags, int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || (flags == nullptr && count > 0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no flags");
    }
    if (isPoints(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE, "a scatter's points join nothing to dash");
    }
    if (!isLine(figure, line)) {
        return fail(PLOTCORE_ERROR_STATE,
                    "a path or bins are dashed whole, by the setting, and a band is not stroked");
    }
    if (count != 0 && count != figure->figure.plot().length(line)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a flag an element, as many as the line has");
    }
    return guarded([&] {
        figure->figure.plot().setLineDashed(line, flags, count);
        return PLOTCORE_OK;
    });
}

// --- holding ----------------------------------------------------------------------------------

plotcore_status plotcore_set_appetite(plotcore_figure* figure, plotcore_appetite appetite)
{
    PLOTCORE_NEED(figure)
    if (appetite < PLOTCORE_APPETITE_LOW || appetite > PLOTCORE_APPETITE_GREEDY) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no such appetite");
    }
    return guarded([&] {
        figure->figure.plot().setAppetite(static_cast<Appetite>(appetite));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_budget_bytes(plotcore_figure* figure, int64_t bytes)
{
    PLOTCORE_NEED(figure)
    if (bytes < 0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a budget cannot be less than nothing");
    }
    return guarded([&] {
        figure->figure.plot().setBudgetBytes(bytes);
        return PLOTCORE_OK;
    });
}

int64_t plotcore_budget_bytes(const plotcore_figure* figure)
{
    return figure != nullptr
               ? figure->figure.plot().budgetDoubles() * static_cast<int64_t>(sizeof(double))
               : 0;
}

int64_t plotcore_held_bytes(const plotcore_figure* figure)
{
    return figure != nullptr
               ? figure->figure.plot().heldDoubles() * static_cast<int64_t>(sizeof(double))
               : 0;
}

// --- settings -----------------------------------------------------------------------------------

plotcore_status plotcore_set_bool(plotcore_figure* figure, const char* name, int32_t value)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        FigureSettings settings = figure->figure.settings();
        if (const auto* field = find(kBools, name)) {
            settings.*(field->member) = value != 0;
        }
        else if (name != nullptr && std::string_view(name) == "colours.reversed") {
            settings.colours.reversed = value != 0;
        }
        else if (name != nullptr && std::string_view(name) == "colours.custom") {
            if (value != 0 && !settings.colours.custom) {
                settings.colours = settings.colours.drawn(settings.dark);
            }
            settings.colours.custom = value != 0;
        }
        else if (name != nullptr && std::string_view(name) == "drawArriving") {
            // The lines', not the view's: no saved view writes it.
            figure->figure.plot().setDrawArriving(value != 0);
            return PLOTCORE_OK;
        }
        else {
            return noSetting(name);
        }
        figure->figure.setSettings(settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_number(plotcore_figure* figure, const char* name, double value)
{
    PLOTCORE_NEED(figure)
    const std::string_view key = name != nullptr ? name : "";
    // What a fit takes in is none as NaN; every other number is a number.
    const bool none = key.starts_with("fit") && std::isnan(value);
    if (!std::isfinite(value) && !none) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a setting is a finite number");
    }
    return guarded([&] {
        FigureSettings settings = figure->figure.settings();
        if (const auto* field = find(kNumbers, name)) {
            if ((key == "xLogBase" || key == "yLogBase" || key == "colourLogBase") &&
                !usableBase(value)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "a base is a number above one");
            }
            if ((key == "gridStepX" || key == "gridStepY") && value < 0.0) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "a grid step is not negative");
            }
            settings.*(field->member) = value;
        }
        else if (key == "highlighted") {
            settings.highlighted = value < 0.0 ? -1 : wholeOf<int>(value, kMostIndex);
        }
        else if (key == "focusLine") {
            settings.focusLine = value < 0.0 ? -1 : wholeOf<int>(value, kMostIndex);
        }
        else if (key == "focusElement") {
            settings.focusElement = value < 0.0 ? -1 : wholeOf<long long>(value, kMostElement);
        }
        else if (key == "colours.from") {
            settings.colours.from = std::clamp(value, 0.0, 1.0);
        }
        else if (key == "colours.to") {
            settings.colours.to = std::clamp(value, 0.0, 1.0);
        }
        else {
            return noSetting(name);
        }
        figure->figure.setSettings(settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_text(plotcore_figure* figure, const char* name, const char* value)
{
    PLOTCORE_NEED(figure)
    if (value == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no text");
    }
    return guarded([&] {
        FigureSettings settings = figure->figure.settings();
        const std::string_view key = name != nullptr ? name : "";
        if (const auto* field = find(kTexts, name)) {
            settings.*(field->member) = value;
        }
        else if (key == "grid") {
            if (!gridOf(value, settings.grid)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such grid: ", value);
            }
        }
        else if (key == "legendCorner") {
            if (!cornerOf(value, settings.legendCorner)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such corner: ", value);
            }
        }
        else if (key == "drawing") {
            if (!drawingOf(value, settings.drawing)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such drawing: ", value);
            }
        }
        else if (key == "wheelZoom") {
            if (!wheelZoomOf(value, settings.wheelZoom)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such wheel: ", value);
            }
        }
        else if (key == "zoomModifiers") {
            if (!zoomModifiersOf(value, settings.zoomModifiers)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such zoom modifiers: ", value);
            }
        }
        else if (key == "frame") {
            if (!frameOf(value, settings.frame)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such frame: ", value);
            }
        }
        else if (key == "bandButton") {
            if (!bandButtonOf(value, settings.bandButton)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such button: ", value);
            }
        }
        else if (key == "doubleClick") {
            if (!doubleClickOf(value, settings.doubleClick)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such double click: ", value);
            }
        }
        else if (key == "selectionStyle") {
            if (!selectionStyleOf(value, settings.selectionStyle)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such selection style: ", value);
            }
        }
        else if (key == "pointDrawing") {
            if (!pointDrawingOf(value, settings.pointDrawing)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such point drawing: ", value);
            }
        }
        else if (key == "colourMap") {
            if (!isRamp(value)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such map: ", value);
            }
            settings.colourMap = value;
        }
        else if (key == "colours.mode") {
            if (!isColourMode(value)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such colours: ", value);
            }
            settings.colours.mode = value;
        }
        else {
            return noSetting(name);
        }
        figure->figure.setSettings(settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_colour(plotcore_figure* figure, const char* name, plotcore_rgba value)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        FigureSettings settings = figure->figure.settings();
        if (const auto* optional = find(kOptionalColours, name)) {
            // A negative alpha is none.
            settings.*(optional->member) =
                value.alpha < 0.0 ? std::nullopt : std::optional<Rgba>(colourOf(value));
            figure->figure.setSettings(settings);
            return PLOTCORE_OK;
        }
        const auto* field = find(kColours, name);
        if (field == nullptr) {
            return noSetting(name);
        }
        // Choosing one pins all three at what they are drawn as first, so the
        // two not chosen stay where they were -- as the viewer's swatches do.
        settings.colours = settings.colours.drawn(settings.dark);
        settings.colours.custom = true;
        settings.colours.*(field->member) = colourOf(value);
        figure->figure.setSettings(settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_bool(const plotcore_figure* figure, const char* name, int32_t* value)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        const FigureSettings& settings = figure->figure.settings();
        bool answer = false;
        if (const auto* field = find(kBools, name)) {
            answer = settings.*(field->member);
        }
        else if (name != nullptr && std::string_view(name) == "colours.reversed") {
            answer = settings.colours.reversed;
        }
        else if (name != nullptr && std::string_view(name) == "colours.custom") {
            answer = settings.colours.custom;
        }
        else if (name != nullptr && std::string_view(name) == "drawArriving") {
            answer = figure->figure.plot().drawArriving();
        }
        else {
            return noSetting(name);
        }
        if (value != nullptr) {
            *value = answer ? 1 : 0;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_number(const plotcore_figure* figure, const char* name, double* value)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        const FigureSettings& settings = figure->figure.settings();
        const std::string_view key = name != nullptr ? name : "";
        double answer = 0.0;
        if (const auto* field = find(kNumbers, name)) {
            answer = settings.*(field->member);
        }
        else if (key == "highlighted") {
            answer = settings.highlighted;
        }
        else if (key == "focusLine") {
            answer = settings.focusLine;
        }
        else if (key == "focusElement") {
            answer = static_cast<double>(settings.focusElement);
        }
        else if (key == "colours.from") {
            answer = settings.colours.from;
        }
        else if (key == "colours.to") {
            answer = settings.colours.to;
        }
        else if (const auto* style = find(kStyle, name)) {
            answer = figure->figure.style().*(style->member);
        }
        else if (key == "tickTarget") {
            answer = figure->figure.style().tickTarget;
        }
        else if (key == "denseFactor") {
            answer = figure->figure.style().denseFactor;
        }
        else if (key == "legendRows") {
            answer = figure->figure.style().legendRows;
        }
        else if (key == "legendReach") {
            answer = figure->figure.style().legendReach ? 1.0 : 0.0;
        }
        else if (key == "legendUnits") {
            answer = figure->figure.style().legendUnits ? 1.0 : 0.0;
        }
        else {
            return noSetting(name);
        }
        if (value != nullptr) {
            *value = answer;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_text(const plotcore_figure* figure, const char* name, char* buffer,
                                  int64_t capacity, int64_t* length)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        const FigureSettings& settings = figure->figure.settings();
        const std::string_view key = name != nullptr ? name : "";
        if (const auto* field = find(kTexts, name)) {
            return copyText(settings.*(field->member), buffer, capacity, length);
        }
        if (key == "grid") {
            return copyText(gridName(settings.grid), buffer, capacity, length);
        }
        if (key == "legendCorner") {
            return copyText(cornerName(settings.legendCorner), buffer, capacity, length);
        }
        if (key == "drawing") {
            return copyText(drawingName(settings.drawing), buffer, capacity, length);
        }
        if (key == "wheelZoom") {
            return copyText(wheelZoomName(settings.wheelZoom), buffer, capacity, length);
        }
        if (key == "zoomModifiers") {
            return copyText(zoomModifiersName(settings.zoomModifiers), buffer, capacity, length);
        }
        if (key == "frame") {
            return copyText(frameName(settings.frame), buffer, capacity, length);
        }
        if (key == "bandButton") {
            return copyText(bandButtonName(settings.bandButton), buffer, capacity, length);
        }
        if (key == "doubleClick") {
            return copyText(doubleClickName(settings.doubleClick), buffer, capacity, length);
        }
        if (key == "selectionStyle") {
            return copyText(selectionStyleName(settings.selectionStyle), buffer, capacity, length);
        }
        if (key == "pointDrawing") {
            return copyText(pointDrawingName(settings.pointDrawing), buffer, capacity, length);
        }
        if (key == "colourMap") {
            return copyText(settings.colourMap, buffer, capacity, length);
        }
        if (key == "colours.mode") {
            return copyText(settings.colours.mode, buffer, capacity, length);
        }
        return noSetting(name);
    });
}

plotcore_status plotcore_get_colour(const plotcore_figure* figure, const char* name,
                                    plotcore_rgba* value)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (const auto* optional = find(kOptionalColours, name)) {
            if (value != nullptr) {
                const std::optional<Rgba>& found = figure->figure.settings().*(optional->member);
                *value = found.has_value() ? rgbaOf(*found) : plotcore_rgba{0.0, 0.0, 0.0, -1.0};
            }
            return PLOTCORE_OK;
        }
        const auto* field = find(kColours, name);
        if (field == nullptr) {
            return noSetting(name);
        }
        if (value != nullptr) {
            // As drawn: a colour nobody chose is the ground's.
            const FigureSettings& settings = figure->figure.settings();
            *value = rgbaOf(settings.colours.drawn(settings.dark).*(field->member));
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_bool(plotcore_figure* figure, int32_t line, const char* name,
                                       int32_t value)
{
    PLOTCORE_NEED_LINE(figure, line)
    const auto* field = find(kLineBools, name);
    if (field == nullptr) {
        return noSetting(name);
    }
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.*(field->member) = value != 0;
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_number(plotcore_figure* figure, int32_t line, const char* name,
                                         double value)
{
    PLOTCORE_NEED_LINE(figure, line)
    // A line's value on the colour axis is missing as NaN, which colourMissing
    // draws; every other number is a number.
    const bool missing =
        name != nullptr && std::string_view(name) == "colourValue" && std::isnan(value);
    if (!std::isfinite(value) && !missing) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a setting is a finite number");
    }
    if (name != nullptr && std::string_view(name) == "axisGroup") {
        if (value < 0.0 || value != std::floor(value)) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "an axis group is nought, or a whole number above it");
        }
        return guarded([&] {
            LineSettings settings = figure->figure.lineSettings(line);
            settings.axisGroup = static_cast<int>(value);
            figure->figure.setLineSettings(line, settings);
            return PLOTCORE_OK;
        });
    }
    if (name != nullptr && std::string_view(name) == "axisOrder") {
        if (value < 0.0 || value != std::floor(value)) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "an axis order is nought, or a whole number above it");
        }
        return guarded([&] {
            LineSettings settings = figure->figure.lineSettings(line);
            settings.axisOrder = static_cast<int>(value);
            figure->figure.setLineSettings(line, settings);
            return PLOTCORE_OK;
        });
    }
    const auto* field = find(kLineNumbers, name);
    if (field == nullptr) {
        return noSetting(name);
    }
    if (field->member == &LineSettings::scale && !(value > 0.0)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a scale is above zero");
    }
    if (field->member == &LineSettings::width && value < 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a width is nought, for the style's, or more");
    }
    if (field->member == &LineSettings::markerSize && value < 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a marker's size is nought, for the style's, or more");
    }
    if (field->member == &LineSettings::xFactor && value == 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "an x factor is not nought");
    }
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.*(field->member) = value;
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_transform(plotcore_figure* figure, int32_t line, double x_factor,
                                            double x_offset, double y_factor, double y_offset)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (x_factor == 0.0 || !std::isfinite(x_factor) || !std::isfinite(x_offset) ||
        !std::isfinite(y_factor) || !std::isfinite(y_offset)) {
        return fail(PLOTCORE_ERROR_ARGUMENT,
                    "a line transform is finite, and its x factor is not nought");
    }
    return guarded([&] {
        figure->figure.setLineTransform(line, x_factor, x_offset, y_factor, y_offset);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_text(plotcore_figure* figure, int32_t line, const char* name,
                                       const char* value)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (value == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no text");
    }
    return guarded([&] {
        // Read inside the guard as well: a name this long is a string of its own.
        const std::string_view key = name != nullptr ? name : "";
        const std::string_view text = value;
        LineSettings settings = figure->figure.lineSettings(line);
        if (key == "marker") {
            if (!markerShapeOf(value, settings.marker)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such marker: ", value);
            }
        }
        else if (key == "dash") {
            if (!dashOf(value, settings.dash)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such dash: ", value);
            }
        }
        else if (key == "markers") {
            if (text != "" && text != "on" && text != "off") {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such markers: ", value);
            }
            settings.markers = text.empty() ? std::nullopt : std::optional<bool>(text == "on");
        }
        else if (const auto* field = find(kLineTexts, name); field != nullptr) {
            settings.*(field->member) = value;
        }
        else {
            return noSetting(name);
        }
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_colour(plotcore_figure* figure, int32_t line, plotcore_rgba value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.colour = colourOf(value);
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_clear_line_colour(plotcore_figure* figure, int32_t line)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.colour.reset();
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_line_value_colours(plotcore_figure* figure, int32_t line,
                                                const double* values, const plotcore_rgba* colours,
                                                int64_t count)
{
    PLOTCORE_NEED_LINE(figure, line)
    if (count < 0 || (count > 0 && (values == nullptr || colours == nullptr))) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a line's colours need a value each");
    }
    for (int64_t i = 0; i < count; ++i) {
        if (!std::isfinite(values[i]) || (i > 0 && !(values[i] > values[i - 1]))) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "the values of a line's colours must rise");
        }
    }
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.valueColours.clear();
        settings.valueColours.reserve(static_cast<std::size_t>(count));
        for (int64_t i = 0; i < count; ++i) {
            settings.valueColours.push_back(ValueColour{values[i], colourOf(colours[i])});
        }
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

int64_t plotcore_line_value_colours(const plotcore_figure* figure, int32_t line, double* values,
                                    plotcore_rgba* colours, int64_t capacity)
{
    return answered<int64_t>(0, [&]() -> int64_t {
        if (figure == nullptr || line < 0 || line >= figure->figure.plot().lineCount()) {
            return 0;
        }
        const std::vector<ValueColour> stops = figure->figure.lineSettings(line).valueColours;
        const auto count = static_cast<int64_t>(stops.size());
        for (int64_t i = 0; i < count && capacity >= count; ++i) {
            const ValueColour& stop = stops[static_cast<std::size_t>(i)];
            if (values != nullptr) {
                values[i] = stop.value;
            }
            if (colours != nullptr) {
                colours[i] = rgbaOf(stop.colour);
            }
        }
        return count;
    });
}

plotcore_status plotcore_set_colour_stops(plotcore_figure* figure, const plotcore_rgba* colours,
                                          int64_t count)
{
    if (figure == nullptr || count < 0 || (count > 0 && colours == nullptr)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a ramp needs its figure and its colours");
    }
    return guarded([&] {
        FigureSettings settings = figure->figure.settings();
        settings.colourStops.clear();
        settings.colourStops.reserve(static_cast<std::size_t>(count));
        for (int64_t i = 0; i < count; ++i) {
            settings.colourStops.push_back(colourOf(colours[i]));
        }
        figure->figure.setSettings(settings);
        return PLOTCORE_OK;
    });
}

int64_t plotcore_colour_stops(const plotcore_figure* figure, plotcore_rgba* colours,
                              int64_t capacity)
{
    if (figure == nullptr) {
        return 0;
    }
    const std::vector<Rgba>& stops = figure->figure.settings().colourStops;
    const auto count = static_cast<int64_t>(stops.size());
    for (int64_t i = 0; i < count && capacity >= count && colours != nullptr; ++i) {
        colours[i] = rgbaOf(stops[static_cast<std::size_t>(i)]);
    }
    return count;
}

plotcore_status plotcore_set_line_casing(plotcore_figure* figure, int32_t line, plotcore_rgba value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&] {
        LineSettings settings = figure->figure.lineSettings(line);
        settings.casing = colourOf(value);
        figure->figure.setLineSettings(line, settings);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_line_casing(const plotcore_figure* figure, int32_t line,
                                         plotcore_rgba* value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        if (value == nullptr) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "no room for a colour");
        }
        *value = rgbaOf(figure->figure.lineSettings(line).casing);
        return PLOTCORE_OK;
    });
}

namespace {

plotcore_status added(plotcore_figure* figure, const Reference& reference, int32_t* id)
{
    return guarded([&] {
        const int made = figure->figure.addReference(reference);
        if (id != nullptr) {
            *id = made;
        }
        return PLOTCORE_OK;
    });
}

// A reference's settings changed by `change`, which says whether the value
// was one it can take.
template<typename Change>
plotcore_status changeReference(plotcore_figure* figure, int32_t id, Change&& change)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        std::optional<Reference> reference = figure->figure.reference(id);
        if (!reference) {
            return fail(PLOTCORE_ERROR_RANGE, "no reference ", std::to_string(id));
        }
        const plotcore_status status = change(*reference);
        if (status == PLOTCORE_OK) {
            figure->figure.setReference(id, *reference);
        }
        return status;
    });
}

bool alignOf(std::string_view name, TextItem::Align& out)
{
    if (name == "start") {
        out = TextItem::Align::Start;
    }
    else if (name == "middle") {
        out = TextItem::Align::Middle;
    }
    else if (name == "end") {
        out = TextItem::Align::End;
    }
    else {
        return false;
    }
    return true;
}

} // namespace

plotcore_status plotcore_set_ticks(plotcore_figure* figure, int32_t axis, const double* values,
                                   const char* const* labels, int64_t count)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (axis != 0 && axis != 1) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "ticks are on axis 0, x, or 1, y");
        }
        if (count < 0 || (count > 0 && (values == nullptr || labels == nullptr))) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "no ticks");
        }
        std::vector<double> at(values, values + count);
        if (std::any_of(at.begin(), at.end(), [](double v) { return !std::isfinite(v); })) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "an axis's ticks are finite");
        }
        std::vector<std::string> said;
        said.reserve(static_cast<std::size_t>(count));
        for (int64_t i = 0; i < count; ++i) {
            said.emplace_back(labels[i] != nullptr ? labels[i] : "");
        }
        figure->figure.setTicks(axis == 0 ? FigureAxis::X : FigureAxis::Y, std::move(at),
                                std::move(said));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_ticks_between(const plotcore_figure* figure, int32_t axis, double low,
                                       double high, double extent, double* values, int64_t capacity,
                                       int64_t* count)
{
    PLOTCORE_NEED(figure)
    if (axis != 0 && axis != 1) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "ticks are on axis 0, x, or 1, y");
    }
    return guarded([&] {
        const TickSet found = figure->figure.ticksBetween(axis == 0 ? FigureAxis::X : FigureAxis::Y,
                                                          low, high, extent);
        const auto all = static_cast<int64_t>(found.values.size());
        for (int64_t i = 0; values != nullptr && i < std::min(all, capacity); ++i) {
            values[i] = found.values[static_cast<std::size_t>(i)];
        }
        if (count != nullptr) {
            *count = all;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_tick_text(const plotcore_figure* figure, int32_t axis, double low,
                                   double high, double extent, int64_t tick, char* buffer,
                                   int64_t capacity, int64_t* length)
{
    PLOTCORE_NEED(figure)
    if (axis != 0 && axis != 1) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "ticks are on axis 0, x, or 1, y");
    }
    return guarded([&] {
        const TickSet found = figure->figure.ticksBetween(axis == 0 ? FigureAxis::X : FigureAxis::Y,
                                                          low, high, extent);
        if (tick < 0 || static_cast<std::size_t>(tick) >= found.texts.size()) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "no such tick");
        }
        copyText(found.texts[static_cast<std::size_t>(tick)].text, buffer, capacity, length);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_axis_text(const plotcore_figure* figure, int32_t axis, double value,
                                   double low, double high, char* buffer, int64_t capacity,
                                   int64_t* length)
{
    PLOTCORE_NEED(figure)
    if (axis != 0 && axis != 1) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "an axis is 0, x, or 1, y");
    }
    return guarded([&] {
        copyText(figure->figure.textOn(axis == 0 ? FigureAxis::X : FigureAxis::Y, value, low, high),
                 buffer, capacity, length);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_add_rule(plotcore_figure* figure, int32_t axis, double value,
                                  const char* label, int32_t* id)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (axis != 0 && axis != 1) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "a rule is on axis 0, x, or 1, y");
        }
        Reference reference;
        reference.kind = axis == 0 ? Reference::Kind::XRule : Reference::Kind::YRule;
        reference.x0 = reference.y0 = value;
        reference.label = label != nullptr ? label : "";
        return added(figure, reference, id);
    });
}

plotcore_status plotcore_add_slope(plotcore_figure* figure, double x0, double y0, double slope,
                                   const char* label, int32_t* id)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        Reference reference;
        reference.kind = Reference::Kind::Slope;
        reference.x0 = x0;
        reference.y0 = y0;
        reference.slope = slope;
        reference.label = label != nullptr ? label : "";
        return added(figure, reference, id);
    });
}

plotcore_status plotcore_add_box(plotcore_figure* figure, double x0, double x1, double y0,
                                 double y1, const char* label, int32_t* id)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        Reference reference;
        reference.kind = Reference::Kind::Box;
        reference.x0 = x0;
        reference.x1 = x1;
        reference.y0 = y0;
        reference.y1 = y1;
        reference.label = label != nullptr ? label : "";
        return added(figure, reference, id);
    });
}

plotcore_status plotcore_add_text(plotcore_figure* figure, double x, double y, const char* text,
                                  int32_t* id)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (text == nullptr) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "no text");
        }
        Reference reference;
        reference.kind = Reference::Kind::Text;
        reference.x0 = x;
        reference.y0 = y;
        reference.label = text;
        return added(figure, reference, id);
    });
}

plotcore_status plotcore_add_point(plotcore_figure* figure, double x, double y, const char* label,
                                   int32_t* id)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        Reference reference;
        reference.kind = Reference::Kind::Point;
        reference.x0 = x;
        reference.y0 = y;
        reference.label = label != nullptr ? label : "";
        return added(figure, reference, id);
    });
}

plotcore_status plotcore_set_reference_bool(plotcore_figure* figure, int32_t id, const char* name,
                                            int32_t value)
{
    const std::string_view key = name != nullptr ? name : "";
    return changeReference(figure, id, [&](Reference& reference) {
        if (key == "inFit") {
            reference.inFit = value != 0;
        }
        else if (key == "over") {
            reference.over = value != 0;
        }
        else if (key == "tag") {
            reference.tag = value != 0;
        }
        else if (key == "markerFilled") {
            reference.markerFilled = value != 0;
        }
        else {
            return noSetting(name);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_reference_number(plotcore_figure* figure, int32_t id, const char* name,
                                              double value)
{
    const std::string_view key = name != nullptr ? name : "";
    return changeReference(figure, id, [&](Reference& reference) {
        if (key == "x0") {
            reference.x0 = value;
        }
        else if (key == "y0") {
            reference.y0 = value;
        }
        else if (key == "x1") {
            reference.x1 = value;
        }
        else if (key == "y1") {
            reference.y1 = value;
        }
        else if (key == "slope") {
            reference.slope = value;
        }
        else if (key == "width" || key == "markerSize" || key == "labelWidth") {
            if (!(value >= 0.0) || !std::isfinite(value)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "a width is 0 or more");
            }
            (key == "width"        ? reference.width
             : key == "markerSize" ? reference.markerSize
                                   : reference.labelWidth) = value;
        }
        else if (key == "line") {
            if (value != -1.0 && !(value >= 0.0 && value < plotcore_line_count(figure))) {
                return fail(PLOTCORE_ERROR_RANGE, "no such line");
            }
            reference.line = static_cast<int>(value);
        }
        else {
            return noSetting(name);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_reference_text(plotcore_figure* figure, int32_t id, const char* name,
                                            const char* value)
{
    if (value == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no text");
    }
    const std::string_view key = name != nullptr ? name : "";
    return changeReference(figure, id, [&](Reference& reference) {
        if (key == "label") {
            reference.label = value;
        }
        else if (key == "note") {
            reference.note = value;
        }
        else if (key == "marker") {
            if (!markerShapeOf(value, reference.marker)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such marker: ", value);
            }
        }
        else if (key == "dash") {
            if (!dashOf(value, reference.dash)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such dash: ", value);
            }
        }
        else if (key == "across" || key == "down") {
            if (!alignOf(value, key == "across" ? reference.across : reference.down)) {
                return fail(PLOTCORE_ERROR_ARGUMENT, "no such alignment: ", value);
            }
        }
        else {
            return noSetting(name);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_reference_colour(plotcore_figure* figure, int32_t id, const char* name,
                                              plotcore_rgba value)
{
    const std::string_view key = name != nullptr ? name : "";
    return changeReference(figure, id, [&](Reference& reference) {
        if (key == "colour") {
            reference.colour =
                value.alpha < 0.0 ? std::nullopt : std::optional<Rgba>(colourOf(value));
        }
        else if (key == "fill") {
            reference.fill = colourOf(value);
        }
        else if (key == "ground" || key == "ink") {
            (key == "ground" ? reference.ground : reference.ink) =
                value.alpha < 0.0 ? std::nullopt : std::optional<Rgba>(colourOf(value));
        }
        else {
            return noSetting(name);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_remove_reference(plotcore_figure* figure, int32_t id)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        return figure->figure.removeReference(id)
                   ? PLOTCORE_OK
                   : fail(PLOTCORE_ERROR_RANGE, "no reference ", std::to_string(id));
    });
}

plotcore_status plotcore_clear_references(plotcore_figure* figure)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.clearReferences();
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_reference_at(plotcore_figure* figure, double px, double py, double reach,
                                      int32_t* id, int32_t* part)
{
    PLOTCORE_NEED(figure)
    if (id == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "nowhere to write the number");
    }
    return guarded([&] {
        const std::optional<ReferenceHit> hit = figure->figure.referenceAt(px, py, reach);
        *id = hit ? hit->id : -1;
        if (part != nullptr) {
            *part = hit ? static_cast<int32_t>(hit->part) : 0;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_line_bool(const plotcore_figure* figure, int32_t line,
                                       const char* name, int32_t* value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        const auto* field = find(kLineBools, name);
        if (field == nullptr) {
            return noSetting(name);
        }
        if (value != nullptr) {
            *value = figure->figure.lineSettings(line).*(field->member) ? 1 : 0;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_line_number(const plotcore_figure* figure, int32_t line,
                                         const char* name, double* value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        if (name != nullptr && std::string_view(name) == "axisGroup") {
            if (value != nullptr) {
                *value = figure->figure.lineSettings(line).axisGroup;
            }
            return PLOTCORE_OK;
        }
        if (name != nullptr && std::string_view(name) == "axisOrder") {
            if (value != nullptr) {
                *value = figure->figure.lineSettings(line).axisOrder;
            }
            return PLOTCORE_OK;
        }
        const auto* field = find(kLineNumbers, name);
        if (field == nullptr) {
            return noSetting(name);
        }
        if (value != nullptr) {
            *value = figure->figure.lineSettings(line).*(field->member);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_get_line_text(const plotcore_figure* figure, int32_t line,
                                       const char* name, char* buffer, int64_t capacity,
                                       int64_t* length)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        if (name != nullptr && std::string_view(name) == "dash") {
            return guarded([&] {
                return copyText(dashName(figure->figure.lineSettings(line).dash), buffer, capacity,
                                length);
            });
        }
        if (name != nullptr && std::string_view(name) == "marker") {
            return guarded([&] {
                return copyText(markerShapeName(figure->figure.lineSettings(line).marker), buffer,
                                capacity, length);
            });
        }
        if (name != nullptr && std::string_view(name) == "markers") {
            const std::optional<bool> markers = figure->figure.lineSettings(line).markers;
            return guarded([&] {
                return copyText(!markers.has_value() ? ""
                                : *markers           ? "on"
                                                     : "off",
                                buffer, capacity, length);
            });
        }
        const auto* field = find(kLineTexts, name);
        if (field == nullptr) {
            return noSetting(name);
        }
        return guarded([&] {
            return copyText(figure->figure.lineSettings(line).*(field->member), buffer, capacity,
                            length);
        });
    });
}

plotcore_status plotcore_get_line_colour(const plotcore_figure* figure, int32_t line, int32_t* has,
                                         plotcore_rgba* value)
{
    PLOTCORE_NEED_LINE(figure, line)
    return guarded([&]() -> plotcore_status {
        const LineSettings settings = figure->figure.lineSettings(line);
        if (has != nullptr) {
            *has = settings.colour.has_value() ? 1 : 0;
        }
        if (value != nullptr && settings.colour.has_value()) {
            *value = rgbaOf(*settings.colour);
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_style(plotcore_figure* figure, const char* name, double value)
{
    PLOTCORE_NEED(figure)
    if (!std::isfinite(value) || value < 0.0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a measurement is a finite number, not negative");
    }
    return guarded([&] {
        FigureStyle style = figure->figure.style();
        const std::string_view key = name != nullptr ? name : "";
        if (const auto* field = find(kStyle, name)) {
            style.*(field->member) = value;
        }
        else if (key == "tickTarget") {
            style.tickTarget = std::max(1, wholeOf<int>(value, kMostIndex));
        }
        else if (key == "denseFactor") {
            style.denseFactor = std::max(1, wholeOf<int>(value, kMostIndex));
        }
        else if (key == "legendRows") {
            style.legendRows = static_cast<int>(std::min(value, 1e6));
        }
        else if (key == "legendReach") {
            style.legendReach = value != 0.0;
        }
        else if (key == "legendUnits") {
            style.legendUnits = value != 0.0;
        }
        else {
            return noSetting(name);
        }
        figure->figure.setStyle(style);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_text_measure(plotcore_figure* figure, plotcore_text_width width,
                                          plotcore_text_height height, void* context)
{
    return plotcore_set_text_measure_digits(figure, width, height, nullptr, context);
}

plotcore_status plotcore_set_text_measure_digits(plotcore_figure* figure, plotcore_text_width width,
                                                 plotcore_text_height height,
                                                 plotcore_text_height digits, void* context)
{
    PLOTCORE_NEED(figure)
    if ((width == nullptr) != (height == nullptr) || (width == nullptr && digits != nullptr)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a measure is both a width and a height");
    }
    return guarded([&] {
        TextMeasure measure;
        if (width != nullptr) {
            measure.width = [figure, width, context](const std::string& text, TextRole role) {
                const Calling calling(*figure);
                return width(context, text.c_str(), static_cast<int32_t>(role));
            };
            measure.height = [figure, height, context](TextRole role) {
                const Calling calling(*figure);
                return height(context, static_cast<int32_t>(role));
            };
        }
        if (digits != nullptr) {
            measure.digits = [figure, digits, context](TextRole role) {
                const Calling calling(*figure);
                return digits(context, static_cast<int32_t>(role));
            };
        }
        figure->figure.setMeasure(std::move(measure));
        return PLOTCORE_OK;
    });
}

// --- the pane and the gestures
// ---------------------------------------------------------------------

plotcore_status plotcore_set_size(plotcore_figure* figure, double width, double height,
                                  double pixel_ratio)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(pixel_ratio)) {
            return fail(PLOTCORE_ERROR_ARGUMENT, "a size is finite");
        }
        figure->figure.setSize(width, height, pixel_ratio);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_wheel(plotcore_figure* figure, double px, double py, double angle_delta,
                               int32_t modifiers)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.wheel(px, py, angle_delta, modifiersOf(modifiers));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_press(plotcore_figure* figure, double px, double py,
                               plotcore_button button, int32_t modifiers)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.press(px, py, buttonOf(button), modifiersOf(modifiers));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_move(plotcore_figure* figure, double px, double py, int32_t modifiers)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.move(px, py, modifiersOf(modifiers));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_release(plotcore_figure* figure, double px, double py,
                                 plotcore_button button, int32_t modifiers)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.release(px, py, buttonOf(button), modifiersOf(modifiers));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_double_click(plotcore_figure* figure, double px, double py,
                                      plotcore_button button)
{
    PLOTCORE_NEED(figure)
    return guarded([&] {
        figure->figure.doubleClick(px, py, buttonOf(button));
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_hover(plotcore_figure* figure, double px, double py)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        figure->figure.hover(px, py);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_leave(plotcore_figure* figure)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        figure->figure.leave();
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_reset_view(plotcore_figure* figure)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        figure->figure.resetView();
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_view(plotcore_figure* figure, double x0, double x1, double y0,
                                  double y1)
{
    PLOTCORE_NEED(figure)
    if (!std::isfinite(x0) || !std::isfinite(x1) || !std::isfinite(y0) || !std::isfinite(y1)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a window is finite");
    }
    return guarded([&] {
        figure->figure.setViewRange(x0, x1, y0, y1);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_set_x_view(plotcore_figure* figure, double x0, double x1)
{
    PLOTCORE_NEED(figure)
    if (!std::isfinite(x0) || !std::isfinite(x1)) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "a window is finite");
    }
    return guarded([&] {
        figure->figure.setXView(x0, x1);
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_zoom(const plotcore_figure* figure, double* x, double* y)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        const ViewZoom zoom = figure->figure.zoom();
        if (x != nullptr) {
            *x = zoom.x;
        }
        if (y != nullptr) {
            *y = zoom.y;
        }
        return PLOTCORE_OK;
    });
}

plotcore_status plotcore_view(const plotcore_figure* figure, double* x0, double* x1, double* y0,
                              double* y1)
{
    PLOTCORE_NEED(figure)
    return guarded([&]() -> plotcore_status {
        const Camera& camera = figure->figure.camera();
        if (x0 != nullptr) {
            *x0 = camera.viewMinX();
        }
        if (x1 != nullptr) {
            *x1 = camera.viewMaxX();
        }
        if (y0 != nullptr) {
            *y0 = camera.viewMinY();
        }
        if (y1 != nullptr) {
            *y1 = camera.viewMaxY();
        }
        return PLOTCORE_OK;
    });
}

int32_t plotcore_takes_wheel(const plotcore_figure* figure, int32_t modifiers)
{
    return answered<int32_t>(0, [&]() -> int32_t {
        return figure != nullptr && figure->figure.takesWheel(modifiersOf(modifiers)) ? 1 : 0;
    });
}

int32_t plotcore_line_view(plotcore_figure* figure, int32_t line, double* view)
{
    if (figure == nullptr || busy(figure) || view == nullptr) {
        return 0;
    }
    try {
        const std::optional<std::array<Span, 2>> seen = figure->figure.lineView(line);
        if (!seen.has_value()) {
            return 0;
        }
        view[0] = (*seen)[0].low;
        view[1] = (*seen)[0].high;
        view[2] = (*seen)[1].low;
        view[3] = (*seen)[1].high;
        return 1;
    }
    catch (...) {
        return 0;
    }
}

int32_t plotcore_data_at(plotcore_figure* figure, double px, double py, int32_t line, double* x,
                         double* y)
{
    if (figure == nullptr || busy(figure)) {
        return 0;
    }
    try {
        const std::optional<Point> at = figure->figure.dataAt(px, py, line);
        if (!at.has_value()) {
            return 0;
        }
        if (x != nullptr) {
            *x = at->x();
        }
        if (y != nullptr) {
            *y = at->y();
        }
        return 1;
    }
    catch (...) {
        return 0;
    }
}

int32_t plotcore_pixel_at(plotcore_figure* figure, double x, double y, int32_t line, double* px,
                          double* py)
{
    if (figure == nullptr || busy(figure)) {
        return 0;
    }
    try {
        const std::optional<Point> at = figure->figure.pixelAt(x, y, line);
        if (!at.has_value()) {
            return 0;
        }
        if (px != nullptr) {
            *px = at->x();
        }
        if (py != nullptr) {
            *py = at->y();
        }
        return 1;
    }
    catch (...) {
        return 0;
    }
}

int32_t plotcore_line_at(plotcore_figure* figure, double px, double py, double reach)
{
    if (figure == nullptr || busy(figure)) {
        return -1;
    }
    try {
        return figure->figure.lineAt(px, py, reach);
    }
    catch (...) {
        return -1;
    }
}

// --- a view, written down
// ---------------------------------------------------------------------------

plotcore_status plotcore_state(const plotcore_figure* figure, char* buffer, int64_t capacity,
                               int64_t* length)
{
    PLOTCORE_NEED(figure)
    return guarded([&] { return copyText(figure->figure.state(), buffer, capacity, length); });
}

plotcore_status plotcore_state_without_lines(const plotcore_figure* figure, char* buffer,
                                             int64_t capacity, int64_t* length)
{
    PLOTCORE_NEED(figure)
    return guarded([&] { return copyText(figure->figure.state(false), buffer, capacity, length); });
}

plotcore_status plotcore_restore(plotcore_figure* figure, const char* json)
{
    PLOTCORE_NEED(figure)
    if (json == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no view");
    }
    return guarded([&] {
        return figure->figure.restore(json) ? PLOTCORE_OK
                                            : fail(PLOTCORE_ERROR_ARGUMENT, "not a saved view");
    });
}

// --- one frame
// -------------------------------------------------------------------------------------

namespace {

plotcore_scene* snapshot(plotcore_figure* figure, const SceneRequest& request)
{
    if (figure == nullptr || busy(figure)) {
        fail(figure == nullptr ? PLOTCORE_ERROR_ARGUMENT : PLOTCORE_ERROR_STATE,
             figure == nullptr ? "no figure" : kBusy);
        return nullptr;
    }
    lastError.clear();
    try {
        auto out = std::make_unique<plotcore_scene>();
        out->scene = figure->figure.scene(request);
        out->svg = SvgOptions::of(figure->figure.style());
        const Scene& scene = out->scene;
        out->under.reserve(scene.under.size());
        for (const Mark& mark : scene.under) {
            out->under.push_back(markOf(mark));
        }
        out->over.reserve(scene.over.size());
        for (const Mark& mark : scene.over) {
            out->over.push_back(markOf(mark));
        }
        const auto flat = [](const std::vector<Point>& points) {
            std::vector<double> xy;
            xy.reserve(points.size() * 2);
            for (const Point& point : points) {
                xy.push_back(point.x());
                xy.push_back(point.y());
            }
            return xy;
        };
        out->lines.reserve(scene.lines.size());
        for (const DrawnLine& line : scene.lines) {
            plotcore_scene::Line flattened;
            flattened.runs.reserve(line.runs.size());
            for (const std::vector<Point>& run : line.runs) {
                flattened.runs.push_back(flat(run));
            }
            for (const std::vector<Point>& run : line.values) {
                flattened.values.push_back(flat(run));
            }
            for (const std::vector<Point>& strip : line.strips) {
                flattened.strips.push_back(flat(strip));
            }
            flattened.triangles = flat(line.triangles);
            flattened.markers = flat(line.markers);
            flattened.bars = flat(line.bars);
            flattened.barValues = flat(line.barValues);
            flattened.markerColours.reserve(line.markerColours.size() * 4);
            for (const Rgba& colour : line.markerColours) {
                flattened.markerColours.insert(
                    flattened.markerColours.end(),
                    {colour.red, colour.green, colour.blue, colour.alpha});
            }
            for (const Shade& shade : line.shades) {
                flattened.shades.push_back(shade.at);
                flattened.shadeColours.insert(
                    flattened.shadeColours.end(),
                    {shade.colour.red, shade.colour.green, shade.colour.blue, shade.colour.alpha});
            }
            flattened.markerElements.assign(line.markerElements.begin(), line.markerElements.end());
            flattened.markerValues = flat(line.markerValues);
            flattened.area = flat(line.area);
            for (const std::vector<Point>& ring : line.rings) {
                flattened.rings.push_back(flat(ring));
            }
            for (const std::vector<Point>& ring : line.ringValues) {
                flattened.ringValues.push_back(flat(ring));
            }
            out->lines.push_back(std::move(flattened));
        }
        return out.release();
    }
    catch (const std::exception& error) {
        fail(PLOTCORE_ERROR_INTERNAL, error.what());
    }
    catch (...) {
        fail(PLOTCORE_ERROR_INTERNAL, "unknown failure");
    }
    return nullptr;
}

} // namespace

plotcore_scene* plotcore_scene_new(plotcore_figure* figure)
{
    return snapshot(figure, SceneRequest{});
}

plotcore_scene* plotcore_scene_request_new(plotcore_figure* figure,
                                           const plotcore_scene_request* request)
{
    if (request == nullptr) {
        return snapshot(figure, SceneRequest{});
    }
    SceneRequest asked;
    asked.geometry.runs = (request->forms & PLOTCORE_FORM_RUNS) != 0;
    asked.geometry.triangles = (request->forms & PLOTCORE_FORM_TRIANGLES) != 0;
    asked.geometry.strips = (request->forms & PLOTCORE_FORM_STRIPS) != 0;
    asked.geometry.values = (request->forms & PLOTCORE_FORM_VALUES) != 0;
    asked.geometry.bars = (request->forms & PLOTCORE_FORM_BARS) != 0;
    asked.geometry.images = (request->forms & PLOTCORE_FORM_IMAGE) != 0;
    asked.geometry.areas = (request->forms & PLOTCORE_FORM_AREAS) != 0;
    asked.picture = request->picture != 0;
    asked.width = request->width;
    asked.height = request->height;
    asked.pixelRatio = request->pixel_ratio;
    asked.paper = request->paper != 0;
    asked.transparent = request->transparent != 0;
    if (request->pinned != 0) {
        asked.reading = PinnedSample{request->reading_line, request->reading_x, request->reading_y};
    }
    asked.linesHeld = request->lines_held;
    return snapshot(figure, asked);
}

uint64_t plotcore_generation(const plotcore_figure* figure)
{
    return answered<uint64_t>(
        0, [&]() -> uint64_t { return figure != nullptr ? figure->figure.generation() : 0; });
}

uint64_t plotcore_lines_generation(const plotcore_figure* figure)
{
    return answered<uint64_t>(
        0, [&]() -> uint64_t { return figure != nullptr ? figure->figure.linesGeneration() : 0; });
}

int64_t plotcore_lines_drawn(const plotcore_figure* figure)
{
    return figure != nullptr ? figure->figure.linesDrawn() : 0;
}

uint64_t plotcore_scene_lines_generation(const plotcore_scene* scene)
{
    return scene != nullptr ? scene->scene.linesGeneration : 0;
}

int32_t plotcore_scene_lines_left_out(const plotcore_scene* scene)
{
    return scene != nullptr && scene->scene.linesLeftOut ? 1 : 0;
}

void plotcore_scene_free(plotcore_scene* scene)
{
    delete scene;
}

void plotcore_scene_size(const plotcore_scene* scene, double* width, double* height)
{
    if (width != nullptr) {
        *width = scene != nullptr ? scene->scene.width : 0.0;
    }
    if (height != nullptr) {
        *height = scene != nullptr ? scene->scene.height : 0.0;
    }
}

plotcore_rgba plotcore_scene_ground(const plotcore_scene* scene)
{
    return scene != nullptr ? rgbaOf(scene->scene.ground) : plotcore_rgba{0.0, 0.0, 0.0, 0.0};
}

plotcore_chrome plotcore_scene_chrome(const plotcore_scene* scene)
{
    if (scene == nullptr) {
        return plotcore_chrome{};
    }
    const Chrome& c = scene->scene.chrome;
    return plotcore_chrome{rgbaOf(c.ground),    rgbaOf(c.ink),      rgbaOf(c.ruleMinor),
                           rgbaOf(c.ruleMajor), rgbaOf(c.axisRule), rgbaOf(c.cursorInk)};
}

plotcore_rect plotcore_scene_area(const plotcore_scene* scene)
{
    return scene != nullptr ? rectOf(scene->scene.area) : plotcore_rect{0.0, 0.0, 0.0, 0.0};
}

void plotcore_scene_view(const plotcore_scene* scene, double* x0, double* x1, double* y0,
                         double* y1)
{
    const Span x = scene != nullptr ? scene->scene.x : Span{};
    const Span y = scene != nullptr ? scene->scene.y : Span{};
    if (x0 != nullptr) {
        *x0 = x.low;
    }
    if (x1 != nullptr) {
        *x1 = x.high;
    }
    if (y0 != nullptr) {
        *y0 = y.low;
    }
    if (y1 != nullptr) {
        *y1 = y.high;
    }
}

const char* plotcore_scene_message(const plotcore_scene* scene)
{
    return scene != nullptr ? scene->scene.message.c_str() : "";
}

const char* plotcore_scene_message_title(const plotcore_scene* scene)
{
    return scene != nullptr ? scene->scene.messageTitle.c_str() : "";
}

plotcore_status plotcore_scene_svg(const plotcore_scene* scene, const char* family, char* buffer,
                                   int64_t capacity, int64_t* length)
{
    lastError.clear();
    if (scene == nullptr) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no scene");
    }
    return guarded([&] {
        const std::string named = family != nullptr ? family : "";
        if (!scene->hasWritten || scene->writtenFamily != named) {
            SvgOptions options = scene->svg;
            if (!named.empty()) {
                options.family = named;
            }
            scene->written = svgOf(scene->scene, options);
            scene->writtenFamily = named;
            scene->hasWritten = true;
        }
        return copyText(scene->written, buffer, capacity, length);
    });
}

int64_t plotcore_scene_line_count(const plotcore_scene* scene)
{
    return scene != nullptr ? static_cast<int64_t>(scene->scene.lines.size()) : 0;
}

namespace {

bool hasDrawn(const plotcore_scene* scene, int64_t index)
{
    return scene != nullptr && index >= 0 &&
           static_cast<std::size_t>(index) < scene->scene.lines.size();
}

} // namespace

plotcore_status plotcore_scene_line(const plotcore_scene* scene, int64_t index,
                                    plotcore_line_info* out)
{
    if (!hasDrawn(scene, index) || out == nullptr) {
        return fail(PLOTCORE_ERROR_RANGE, "no drawn line ", std::to_string(index));
    }
    const DrawnLine& line = scene->scene.lines[static_cast<std::size_t>(index)];
    out->line = line.line;
    out->colour = rgbaOf(line.colour);
    out->width = line.width;
    out->marker_radius = line.markerRadius;
    out->run_count =
        static_cast<int64_t>(std::max({line.runs.size(), line.strips.size(), line.values.size()}));
    out->triangle_points = static_cast<int64_t>(line.triangles.size());
    out->marker_count = static_cast<int64_t>(line.markers.size());
    out->y_low = line.y.low;
    out->y_high = line.y.high;
    out->y_log = line.yLogarithmic ? 1 : 0;
    out->own = line.own ? 1 : 0;
    out->numbered = line.numbered ? 1 : 0;
    out->kind = static_cast<int32_t>(line.kind);
    out->coloured = line.markerColours.empty() ? 0 : 1;
    out->image_width = line.image.has_value() ? line.image->width : 0;
    out->image_height = line.image.has_value() ? line.image->height : 0;
    out->image_rect =
        line.image.has_value() ? rectOf(line.image->at) : plotcore_rect{0.0, 0.0, 0.0, 0.0};
    out->marker_shape = static_cast<int32_t>(line.markerShape);
    out->marker_filled = line.markerFilled ? 1 : 0;
    out->marker_edge = line.markerEdge;
    out->fill = rgbaOf(line.fill);
    out->area_points = static_cast<int64_t>(line.area.size());
    out->ring_count = static_cast<int64_t>(std::max(line.rings.size(), line.ringValues.size()));
    return PLOTCORE_OK;
}

int64_t plotcore_scene_line_run_length(const plotcore_scene* scene, int64_t index, int64_t run)
{
    if (!hasDrawn(scene, index)) {
        return 0;
    }
    const auto& runs = scene->lines[static_cast<std::size_t>(index)].runs;
    return run >= 0 && static_cast<std::size_t>(run) < runs.size()
               ? static_cast<int64_t>(runs[static_cast<std::size_t>(run)].size() / 2)
               : 0;
}

const double* plotcore_scene_line_run(const plotcore_scene* scene, int64_t index, int64_t run)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const auto& runs = scene->lines[static_cast<std::size_t>(index)].runs;
    return run >= 0 && static_cast<std::size_t>(run) < runs.size()
               ? runs[static_cast<std::size_t>(run)].data()
               : nullptr;
}

const double* plotcore_scene_line_run_values(const plotcore_scene* scene, int64_t index,
                                             int64_t run)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const auto& values = scene->lines[static_cast<std::size_t>(index)].values;
    return run >= 0 && static_cast<std::size_t>(run) < values.size()
               ? values[static_cast<std::size_t>(run)].data()
               : nullptr;
}

const double* plotcore_scene_line_area(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->lines[static_cast<std::size_t>(index)].area.data()
                                  : nullptr;
}

namespace {

/// A ring of a drawn line, or null.
const std::vector<double>* ringOf(const plotcore_scene* scene, int64_t index, int64_t ring,
                                  bool values)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const plotcore_scene::Line& line = scene->lines[static_cast<std::size_t>(index)];
    const auto& rings = values ? line.ringValues : line.rings;
    return ring >= 0 && static_cast<std::size_t>(ring) < rings.size()
               ? &rings[static_cast<std::size_t>(ring)]
               : nullptr;
}

} // namespace

int64_t plotcore_scene_line_ring_length(const plotcore_scene* scene, int64_t index, int64_t ring)
{
    const std::vector<double>* found = ringOf(scene, index, ring, false);
    if (found == nullptr) {
        found = ringOf(scene, index, ring, true);
    }
    return found != nullptr ? static_cast<int64_t>(found->size() / 2) : 0;
}

const double* plotcore_scene_line_ring(const plotcore_scene* scene, int64_t index, int64_t ring)
{
    const std::vector<double>* found = ringOf(scene, index, ring, false);
    return found != nullptr ? found->data() : nullptr;
}

const double* plotcore_scene_line_ring_values(const plotcore_scene* scene, int64_t index,
                                              int64_t ring)
{
    const std::vector<double>* found = ringOf(scene, index, ring, true);
    return found != nullptr ? found->data() : nullptr;
}

int64_t plotcore_scene_line_strip_length(const plotcore_scene* scene, int64_t index, int64_t run)
{
    if (!hasDrawn(scene, index)) {
        return 0;
    }
    const auto& strips = scene->lines[static_cast<std::size_t>(index)].strips;
    return run >= 0 && static_cast<std::size_t>(run) < strips.size()
               ? static_cast<int64_t>(strips[static_cast<std::size_t>(run)].size() / 2)
               : 0;
}

const double* plotcore_scene_line_strip(const plotcore_scene* scene, int64_t index, int64_t run)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const auto& strips = scene->lines[static_cast<std::size_t>(index)].strips;
    return run >= 0 && static_cast<std::size_t>(run) < strips.size()
               ? strips[static_cast<std::size_t>(run)].data()
               : nullptr;
}

const double* plotcore_scene_line_triangles(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->lines[static_cast<std::size_t>(index)].triangles.data()
                                  : nullptr;
}

const double* plotcore_scene_line_markers(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->lines[static_cast<std::size_t>(index)].markers.data()
                                  : nullptr;
}

int64_t plotcore_scene_line_bar_count(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index)
               ? static_cast<int64_t>(scene->lines[static_cast<std::size_t>(index)].bars.size() / 4)
               : 0;
}

const double* plotcore_scene_line_bars(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->lines[static_cast<std::size_t>(index)].bars.data()
                                  : nullptr;
}

const double* plotcore_scene_line_bar_values(const plotcore_scene* scene, int64_t index)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const std::vector<double>& values = scene->lines[static_cast<std::size_t>(index)].barValues;
    return values.empty() ? nullptr : values.data();
}

const double* plotcore_scene_line_marker_colours(const plotcore_scene* scene, int64_t index)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const std::vector<double>& colours =
        scene->lines[static_cast<std::size_t>(index)].markerColours;
    return colours.empty() ? nullptr : colours.data();
}

int64_t plotcore_scene_line_shade_count(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index)
               ? static_cast<int64_t>(scene->lines[static_cast<std::size_t>(index)].shades.size())
               : 0;
}

const double* plotcore_scene_line_shades(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->lines[static_cast<std::size_t>(index)].shades.data()
                                  : nullptr;
}

const double* plotcore_scene_line_shade_colours(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index)
               ? scene->lines[static_cast<std::size_t>(index)].shadeColours.data()
               : nullptr;
}

int32_t plotcore_scene_line_shades_across(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) &&
                   scene->scene.lines[static_cast<std::size_t>(index)].shadesAcross
               ? 1
               : 0;
}

int32_t plotcore_scene_line_x(const plotcore_scene* scene, int64_t index, double* low, double* high)
{
    if (!hasDrawn(scene, index)) {
        return 0;
    }
    const DrawnLine& line = scene->scene.lines[static_cast<std::size_t>(index)];
    if (low != nullptr) {
        *low = line.x.low;
    }
    if (high != nullptr) {
        *high = line.x.high;
    }
    return line.ownX ? 1 : 0;
}

int32_t plotcore_scene_line_casing(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) && scene->scene.lines[static_cast<std::size_t>(index)].casing ? 1
                                                                                                : 0;
}

uint64_t plotcore_scene_line_stamp(const plotcore_scene* scene, int64_t index)
{
    return hasDrawn(scene, index) ? scene->scene.lines[static_cast<std::size_t>(index)].stamp : 0;
}

const int64_t* plotcore_scene_line_marker_elements(const plotcore_scene* scene, int64_t index)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const std::vector<int64_t>& elements =
        scene->lines[static_cast<std::size_t>(index)].markerElements;
    return elements.empty() ? nullptr : elements.data();
}

const double* plotcore_scene_line_marker_values(const plotcore_scene* scene, int64_t index)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const std::vector<double>& values = scene->lines[static_cast<std::size_t>(index)].markerValues;
    return values.empty() ? nullptr : values.data();
}

const uint8_t* plotcore_scene_line_image(const plotcore_scene* scene, int64_t index)
{
    if (!hasDrawn(scene, index)) {
        return nullptr;
    }
    const std::optional<PaneImage>& image =
        scene->scene.lines[static_cast<std::size_t>(index)].image;
    return image.has_value() && !image->rgba.empty() ? image->rgba.data() : nullptr;
}

int64_t plotcore_scene_under_count(const plotcore_scene* scene)
{
    return scene != nullptr ? static_cast<int64_t>(scene->under.size()) : 0;
}

plotcore_status plotcore_scene_under(const plotcore_scene* scene, int64_t index, plotcore_mark* out)
{
    if (scene == nullptr || out == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= scene->under.size()) {
        return fail(PLOTCORE_ERROR_RANGE, "no such mark under the lines: ", std::to_string(index));
    }
    *out = scene->under[static_cast<std::size_t>(index)];
    return PLOTCORE_OK;
}

int64_t plotcore_scene_over_count(const plotcore_scene* scene)
{
    return scene != nullptr ? static_cast<int64_t>(scene->over.size()) : 0;
}

plotcore_status plotcore_scene_over(const plotcore_scene* scene, int64_t index, plotcore_mark* out)
{
    if (scene == nullptr || out == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= scene->over.size()) {
        return fail(PLOTCORE_ERROR_RANGE, "no such mark over the lines: ", std::to_string(index));
    }
    *out = scene->over[static_cast<std::size_t>(index)];
    return PLOTCORE_OK;
}

int64_t plotcore_scene_legend_count(const plotcore_scene* scene)
{
    return scene != nullptr ? static_cast<int64_t>(scene->scene.legend.size()) : 0;
}

plotcore_status plotcore_scene_legend(const plotcore_scene* scene, int64_t index,
                                      plotcore_legend_entry* out)
{
    if (scene == nullptr || out == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= scene->scene.legend.size()) {
        return fail(PLOTCORE_ERROR_RANGE, "no legend entry ", std::to_string(index));
    }
    const LegendEntry& entry = scene->scene.legend[static_cast<std::size_t>(index)];
    out->line = entry.line;
    out->colour = rgbaOf(entry.colour);
    out->x0 = entry.from.x();
    out->y0 = entry.from.y();
    out->x1 = entry.to.x();
    out->y1 = entry.to.y();
    out->text_x = entry.textAt.x();
    out->text_y = entry.textAt.y();
    out->name = entry.name.c_str();
    out->kind = static_cast<int32_t>(entry.kind);
    out->marker_shape = static_cast<int32_t>(entry.marker);
    out->marker_filled = entry.markerFilled ? 1 : 0;
    return PLOTCORE_OK;
}

plotcore_rect plotcore_scene_legend_rect(const plotcore_scene* scene)
{
    return scene != nullptr ? rectOf(scene->scene.legendRect) : plotcore_rect{0.0, 0.0, 0.0, 0.0};
}

plotcore_reading plotcore_scene_reading(const plotcore_scene* scene)
{
    plotcore_reading out{
        0, -1, 0.0, 0.0, 0.0, 0.0, "", "", -1, std::numeric_limits<double>::quiet_NaN(), ""};
    if (scene == nullptr || !scene->scene.reading.valid) {
        return out;
    }
    const Reading& reading = scene->scene.reading;
    out.valid = 1;
    out.line = reading.line;
    out.x = reading.x;
    out.y = reading.y;
    out.px = reading.at.x();
    out.py = reading.at.y();
    out.x_text = reading.xText.c_str();
    out.y_text = reading.yText.c_str();
    out.element = reading.element;
    out.value = reading.value;
    out.value_text = reading.valueText.c_str();
    return out;
}

int32_t plotcore_scene_band(const plotcore_scene* scene, plotcore_rect* band)
{
    if (scene == nullptr || !scene->scene.band.has_value()) {
        return 0;
    }
    if (band != nullptr) {
        *band = rectOf(*scene->scene.band);
    }
    return 1;
}

int32_t plotcore_scene_colour_axis(const plotcore_scene* scene, double* low, double* high,
                                   int32_t* logarithmic, plotcore_rect* bar)
{
    if (scene == nullptr || !scene->scene.colourAxis.has_value()) {
        return 0;
    }
    const SceneAxis& axis = *scene->scene.colourAxis;
    if (low != nullptr) {
        *low = axis.window.low;
    }
    if (high != nullptr) {
        *high = axis.window.high;
    }
    if (logarithmic != nullptr) {
        *logarithmic = axis.logarithmic ? 1 : 0;
    }
    if (bar != nullptr) {
        *bar = rectOf(axis.box);
    }
    return 1;
}

namespace {

bool numberedY(const SceneAxis& axis)
{
    return axis.box.width > 0.0 && axis.box.height > 0.0 && !axis.ticks.values.empty();
}

void eachYAxis(const Scene& scene, const auto& take)
{
    if (numberedY(scene.yAxis)) {
        take(scene.yAxis);
    }
    for (const SceneAxis& side : scene.sideAxes) {
        if (!side.ofX && side.box.width > 0.0 && side.box.height > 0.0) {
            take(side);
        }
    }
}

} // namespace

int64_t plotcore_scene_y_axis_count(const plotcore_scene* scene)
{
    if (scene == nullptr) {
        return 0;
    }
    int64_t count = 0;
    eachYAxis(scene->scene, [&](const SceneAxis&) { ++count; });
    return count;
}

plotcore_status plotcore_scene_y_axis(const plotcore_scene* scene, int64_t index,
                                      plotcore_y_axis* out)
{
    if (scene == nullptr || out == nullptr || index < 0) {
        return fail(PLOTCORE_ERROR_ARGUMENT, "no y axis");
    }
    int64_t at = 0;
    const SceneAxis* found = nullptr;
    eachYAxis(scene->scene, [&](const SceneAxis& axis) {
        if (at == index) {
            found = &axis;
        }
        ++at;
    });
    if (found == nullptr) {
        return fail(PLOTCORE_ERROR_RANGE, "no such y axis: ", std::to_string(index));
    }
    out->line = found->line;
    out->group = found->group;
    out->low = found->window.low;
    out->high = found->window.high;
    out->box = rectOf(found->box);
    return PLOTCORE_OK;
}
