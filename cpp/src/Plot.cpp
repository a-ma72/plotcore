// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#include "plotcore/Plot.hpp"

#include "plotcore/Parallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>

namespace plotcore {
namespace {

/// The finite extent of `values`, and the smallest of them above zero.
LineExtent extentOf(const std::vector<double>& values)
{
    LineExtent found;
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    double positive = 0.0;
    for (const double v : values) {
        if (!std::isfinite(v)) {
            continue;
        }
        low = std::min(low, v);
        high = std::max(high, v);
        if (v > 0.0 && (positive == 0.0 || v < positive)) {
            positive = v;
        }
    }
    found.finite = low <= high;
    found.minimum = found.finite ? low : 0.0;
    found.maximum = found.finite ? high : 0.0;
    found.positive = positive > 0.0;
    found.positiveMinimum = positive;
    return found;
}

/// The elements of a time base read through a reader are read this many at a
/// time: 8 MB.
constexpr long long kTimePiece = 1LL << 20;

/// Every other sample of `time`: the samples of a time base at twice the
/// stride, which are among the ones it has.
TimeBase everyOther(const TimeBase& time)
{
    std::vector<double> kept(static_cast<std::size_t>((time.size() + 1) / 2));
    for (std::size_t k = 0; k < kept.size(); ++k) {
        kept[k] = time.at(2 * static_cast<long long>(k));
    }
    return {kept.data(), static_cast<long long>(kept.size())};
}

} // namespace

/// How many pane columns a bucket of elements may span before the line is
/// folded a column at a time instead (Plot::foldUneven). An even line's bucket
/// spans at most two: it is a column's elements, rounded up to a power of two.
constexpr double kUnevenColumns = 4.0;

/// The longest line, and the most values of a map: every element's number is
/// one a double counts exactly, and a bucket's worth more is still a number.
constexpr long long kMaxLineLength = 1LL << 53;

namespace {

/// The first element of `count`, `step` apart from `start`, that `x` is not
/// past; none and all of them included.
long long elementPast(double x, double start, double step, long long count)
{
    const double position = std::ceil((x - start) / step);
    // An infinity less another is no place, as neither is an x that is none.
    return position > 0.0 ? static_cast<long long>(std::min(position, static_cast<double>(count)))
                          : 0;
}

} // namespace

struct Plot::Line
{
    std::string name;
    /// The window of an x axis of its own (setLineView).
    std::optional<Span> view;
    long long length = 0;
    bool finished = false;
    LineKind kind = LineKind::Line;
    std::unique_ptr<PyramidBuilder> builder;
    LinePyramid pyramid;
    LineReader reader;
    TimeBase time;
    /// A time base read through a reader (setLineTimeReader): `time` is then
    /// every `stride`-th element of it, and what the read found of all of it
    /// is kept here, since the elements between are not.
    struct ReadTime
    {
        LineReader reader;
        long long length = 0;
        long long stride = 1;
        /// Every element finite, and none below the one before; none above.
        bool up = true;
        bool down = true;
        std::optional<Span> span;
        double positive = 0.0;
    };
    std::optional<ReadTime> readTime;
    /// The elements of a strided time base under the run drawn, from
    /// `viewTimeFirst`, read whole: what the closer run is drawn against and
    /// the view bisected in, so that a run of fewer than kViewTime elements is
    /// drawn at its elements' own times. Read when the run moves past them, in
    /// drawLine -- which a figure asks before drawAxis, whose axis borrows
    /// them -- or in the fold onto a logarithmic axis's columns.
    mutable std::vector<double> viewTime;
    mutable long long viewTimeFirst = 0;
    /// The last bisections of a strided time base that read: a frame asks the
    /// same two of it several times, before its run is read and after.
    struct Before
    {
        long long count = -1;
        double x = 0.0;
        long long answer = 0;
    };
    mutable std::array<Before, 4> befores;
    mutable std::size_t nextBefore = 0;
    /// Its own index axis, a start and a step, which beats a shared time.
    std::optional<std::pair<double, double>> index;
    /// The elements drawn dashed, each a first and a last.
    std::vector<std::pair<long long, long long>> dashed;

    // The folds, kept until what they were folded for changes. Mutable,
    // because drawing is const and folding is how it is answered.
    mutable int summaryColumns = -1;
    mutable std::vector<double> summary;
    mutable std::vector<double> summaryAt;
    mutable long long stride = 1;
    mutable double step = 1.0;

    mutable std::optional<PlotWindow> window;
    mutable std::vector<double> closer;
    mutable std::vector<double> closerAt;

    mutable LogFoldGrid grid;
    mutable bool foldArmed = false;
    mutable const TimeBase* foldTime = nullptr;
    mutable std::vector<double> foldValues;
    mutable std::vector<double> foldXs;
    mutable bool foldSummarised = false;
    /// The columns foldUneven last folded onto foldValues, or none when they
    /// are foldLog's.
    mutable std::optional<ColumnGrid> unevenGrid;

    // What the axes are drawn between, kept for the reason the folds are, and
    // for a sharper one: a figure asks for all three once per line per frame.
    // They were worked out on every asking. smallestPositive() costs a walk of
    // the base when a line crosses zero throughout, and a time base costs a
    // walk of itself twice over, so a frame of one line of ten million elements
    // spent 20.7 ms on a signal around zero against 0.13 ms on the same signal
    // above it, and 45.8 ms against a time base -- in a pan, where nothing any
    // of them depends on had moved. forget() is called by everything that can
    // change them.
    mutable std::optional<LineExtent> extent;
    mutable std::optional<Span> timeSpan;
    mutable std::optional<double> timePositive;

    // The columns a line was last folded onto, kept so that a pan folds only
    // what it uncovers. See ColumnGrid.
    mutable std::optional<ColumnGrid> barGrid;
    mutable std::vector<double> barLows;
    mutable std::vector<double> barHighs;
    mutable std::vector<unsigned char> barKinds;
    mutable std::vector<long long> barCounts;

    // A scatter's points: the tree, which is the copy, and is ordered again
    // for other scales when it is asked for them; the points still arriving;
    // and what they span, worked out once when they are finished -- nothing
    // the plot's x or a time base does changes where a point is.
    mutable PointTree points;
    std::vector<double> arrivingX;
    std::vector<double> arrivingY;
    LineExtent pointY;
    Span pointX{0.0, 0.0};
    std::vector<std::string> labels;
    double pointXPositive = 0.0;
    LineExtent values;
    // A path's points, in its order, and a histogram's edges and counts: what
    // each spans is kept in pointX, pointY and pointXPositive, as a scatter's
    // is.
    std::vector<double> pathX;
    std::vector<double> pathY;
    std::vector<double> binEdges;
    std::vector<double> binCounts;
    // A map's nodes, its values -- what they span kept in `values`, as a
    // scatter's -- and its mask.
    std::vector<double> gridX;
    std::vector<double> gridY;
    std::vector<double> gridValues;
    std::vector<std::uint8_t> gridMask;
    Rgba gridMaskColour;
    bool gridHatch = false;
    /// A band's high curve; its low one is `pyramid`.
    LinePyramid upper;
    /// An envelope's lines (addEnvelope), and whether it draws their mean;
    /// it is a band with neither curve, and what it was last folded for.
    std::vector<int> members;
    bool envelope = false;
    bool envelopeMean = false;
    /// What this line's samples, time and name are at: Figure holds a drawing
    /// of the line while this is what it was.
    std::uint64_t dataGeneration = 1;
    /// Stays with the line while others are added or removed.
    std::uint64_t id = 0;
    mutable std::optional<ColumnGrid> envelopeGrid;
    mutable std::uint64_t envelopeGeneration = 0;
    mutable std::vector<BandStation> envelopeStations;

    /// Whether its elements lie along the x the plot gives them -- a line's,
    /// and a band's -- or it is held whole and spans what it was given, which
    /// a time base or the plot's x has no say in.
    [[nodiscard]] bool alongX() const { return kind == LineKind::Line || kind == LineKind::Band; }
    [[nodiscard]] bool pointed() const { return !alongX(); }

    void forget() const
    {
        barGrid.reset();
        extent.reset();
        timeSpan.reset();
        timePositive.reset();
        summaryColumns = -1;
        window.reset();
        closer.clear();
        closerAt.clear();
        foldArmed = false;
        grid.clear();
        unevenGrid.reset();
        viewTime.clear();
        befores = {};
    }

    /// Whether element `i` of a strided time base is among those read about
    /// the view.
    [[nodiscard]] bool viewing(long long i) const
    {
        return i >= viewTimeFirst && i < viewTimeFirst + static_cast<long long>(viewTime.size());
    }
};

Plot::Plot() = default;
Plot::~Plot() = default;
Plot::Plot(Plot&&) noexcept = default;
Plot& Plot::operator=(Plot&&) noexcept = default;

Plot::Line& Plot::at(int line)
{
    if (line < 0 || line >= lineCount()) {
        throw std::out_of_range("plotcore::Plot: no such line");
    }
    return *lines_[static_cast<std::size_t>(line)];
}

const Plot::Line& Plot::at(int line) const
{
    if (line < 0 || line >= lineCount()) {
        throw std::out_of_range("plotcore::Plot: no such line");
    }
    return *lines_[static_cast<std::size_t>(line)];
}

int Plot::lineCount() const
{
    return static_cast<int>(lines_.size());
}

long long Plot::budgetDoubles() const
{
    const long long bytes =
        budgetBytes_ > 0 ? budgetBytes_ : allowance(appetite_, physicalMemory());
    return bytes / static_cast<long long>(sizeof(double));
}

int Plot::lineKindCount() const
{
    int count = 0;
    for (const std::unique_ptr<Line>& line : lines_) {
        // A band holds two pyramids, and takes two shares.
        count += line->kind == LineKind::Line                      ? 1
                 : line->kind == LineKind::Band && !line->envelope ? 2
                                                                   : 0;
    }
    return count;
}

long long Plot::pointDoubles() const
{
    long long held = 0;
    for (const std::unique_ptr<Line>& line : lines_) {
        if (line->kind == LineKind::Points) {
            held += (line->points.bytes() + static_cast<long long>(sizeof(double)) - 1) /
                    static_cast<long long>(sizeof(double));
        }
        held +=
            static_cast<long long>(line->pathX.size() + line->pathY.size() + line->binEdges.size() +
                                   line->binCounts.size() + line->gridX.size() +
                                   line->gridY.size() + line->gridValues.size());
    }
    return held;
}

long long Plot::lineBudget() const
{
    // A scatter is held whole and cannot give anything back, so the lines
    // share what the scatters leave -- and never less than a sixteenth of the
    // budget between them, or one large scatter would hold every line beside
    // it at its coarsest.
    const long long budget = budgetDoubles();
    const long long points = pointDoubles();
    return points > 0 ? std::max(budget - points, budget / 16) : budget;
}

long long Plot::share() const
{
    return lineBudget() / std::max(lineKindCount(), 1);
}

long long Plot::heldDoubles() const
{
    long long held = 0;
    for (const std::unique_ptr<Line>& line : lines_) {
        held += static_cast<long long>(line->pyramid.doubles()) + line->time.doubles() +
                static_cast<long long>(line->viewTime.size());
        if (line->builder != nullptr) {
            held += static_cast<long long>(line->builder->doubles());
        }
    }
    return held + pointDoubles();
}

void Plot::note(Line& line)
{
    ++generation_;
    line.dataGeneration = generation_;
}

void Plot::noteAll()
{
    ++generation_;
    for (const std::unique_ptr<Line>& line : lines_) {
        line->dataGeneration = generation_;
    }
}

std::uint64_t Plot::lineGeneration(int line) const
{
    return at(line).dataGeneration;
}

std::uint64_t Plot::lineId(int line) const
{
    return at(line).id;
}

void Plot::fitAll()
{
    // The free direction only. A share that has shrunk is honoured at once and
    // exactly; one that has grown would need elements no pyramid still has,
    // which only a reader can give back -- and a reader reaches below the base
    // anyway, so the picture is the same either way.
    const long long each = share();
    const long long allowance = timeAllowance();
    for (const std::unique_ptr<Line>& line : lines_) {
        // A time base read through a reader is thinned to its samples at
        // twice the stride, which it has.
        if (line->readTime && line->time.doubles() > allowance) {
            while (line->time.doubles() > allowance && line->time.size() > 1) {
                line->time = everyOther(line->time);
                line->readTime->stride *= 2;
            }
            line->forget();
            line->dataGeneration = generation_;
        }
        if (!line->finished || line->pyramid.empty() || line->kind != LineKind::Line) {
            continue;
        }
        const long long was = line->pyramid.baseBucket();
        (void)fitToBudget(line->pyramid, each);
        if (line->pyramid.baseBucket() != was) {
            line->forget();
            line->dataGeneration = generation_;
        }
    }
}

int Plot::addLine(const double* values, long long count, std::string name)
{
    ++generation_;
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    const long long each = lineBudget() / (lineKindCount() + 1);
    if (values != nullptr && count > 0) {
        line->pyramid = pyramidOf(values, count, baseBucketFor(count, each));
        line->length = line->pyramid.length;
    }
    line->finished = true;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    lines_.push_back(std::move(line));
    fitAll();
    return lineCount() - 1;
}

int Plot::beginLine(long long count, std::string name)
{
    ++generation_;
    const int line = reserveLine(std::move(name));
    try {
        beginReservedLine(line, count);
    }
    catch (...) {
        lines_.pop_back(); // no line, rather than one nobody has the number of
        throw;
    }
    return line;
}

int Plot::reserveLine(std::string name)
{
    ++generation_;
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->dataGeneration = generation_;
    line->id = nextId_++;
    lines_.push_back(std::move(line));
    return lineCount() - 1;
}

void Plot::beginReservedLine(int line, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Line || held.finished || held.builder != nullptr) {
        throw std::logic_error("plotcore::Plot: only a reserved line is begun");
    }
    const long long length = std::max<long long>(count, 0);
    if (length > kMaxLineLength) {
        throw std::length_error("plotcore::Plot: a line of more elements than can be counted");
    }
    // Its share is counted among the lines held, as a line begun with its
    // number would have been: a reserved line is one of them already.
    const long long each = lineBudget() / std::max(lineKindCount(), 1);
    held.builder = std::make_unique<PyramidBuilder>(length, baseBucketFor(length, each));
    held.length = length;
}

void Plot::appendToLine(int line, const double* values, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.builder != nullptr) {
        held.builder->add(values, count);
        if (drawArriving_) {
            // What it spans and every fold of it are of less of the line.
            held.forget();
        }
    }
}

void Plot::setDrawArriving(bool on)
{
    ++generation_;
    if (on == drawArriving_) {
        return;
    }
    drawArriving_ = on;
    for (const std::unique_ptr<Line>& line : lines_) {
        if (line->builder != nullptr) {
            line->forget();
            line->dataGeneration = generation_;
        }
    }
}

const LinePyramid& Plot::drawnOf(const Line& line) const
{
    return drawArriving_ && line.builder != nullptr ? line.builder->sofar() : line.pyramid;
}

bool Plot::drawable(const Line& line) const
{
    return line.finished ||
           (drawArriving_ && line.builder != nullptr && line.builder->folded() > 0);
}

void Plot::finishLine(int line)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind == LineKind::Points) {
        if (held.finished) {
            return;
        }
        held.points = pointTreeOf(held.arrivingX.data(), held.arrivingY.data(), nullptr, nullptr,
                                  static_cast<long long>(held.arrivingX.size()), false, false);
        held.arrivingX = {};
        held.arrivingY = {};
        held.length = held.points.size();
        held.finished = true;
        held.pointY = extentOf(held.points.y);
        const LineExtent xs = extentOf(held.points.x);
        held.pointX = xs.finite ? Span{xs.minimum, xs.maximum} : Span{0.0, 0.0};
        held.pointXPositive = xs.positive ? xs.positiveMinimum : 0.0;
        fitAll();
        return;
    }
    if (held.builder == nullptr) {
        return;
    }
    held.pyramid = held.builder->finish();
    held.length = held.pyramid.length;
    held.builder.reset();
    held.finished = true;
    held.forget();
    fitAll();
}

void Plot::setLineReader(int line, LineReader reader)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Line) {
        throw std::logic_error("plotcore::Plot: only a line reads: every other kind is held whole");
    }
    held.reader = std::move(reader);
    held.forget();
}

int Plot::addPoints(const double* x, const double* y, long long count, std::string name)
{
    ++generation_;
    if (count > kMaxScatterPoints) {
        throw std::length_error("plotcore::Plot: a scatter holds at most 2^31 - 2 points");
    }
    const int line = beginPoints(count, std::move(name));
    try {
        appendPoints(line, x, y, count);
        finishLine(line);
    }
    catch (...) {
        lines_.pop_back();
        throw;
    }
    return line;
}

int Plot::beginPoints(long long count, std::string name)
{
    ++generation_;
    if (count > kMaxScatterPoints) {
        throw std::length_error("plotcore::Plot: a scatter holds at most 2^31 - 2 points");
    }
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Points;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    line->length = std::max<long long>(count, 0);
    line->arrivingX.reserve(static_cast<std::size_t>(line->length));
    line->arrivingY.reserve(static_cast<std::size_t>(line->length));
    lines_.push_back(std::move(line));
    return lineCount() - 1;
}

void Plot::appendPoints(int line, const double* x, const double* y, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Points || held.finished) {
        throw std::logic_error("plotcore::Plot: points go to a scatter still arriving");
    }
    if (count <= 0) {
        return;
    }
    if (x == nullptr || y == nullptr) {
        throw std::invalid_argument("plotcore::Plot: points need an x and a y each");
    }
    if (static_cast<long long>(held.arrivingX.size()) + count > kMaxScatterPoints) {
        throw std::length_error("plotcore::Plot: a scatter holds at most 2^31 - 2 points");
    }
    held.arrivingX.insert(held.arrivingX.end(), x, x + count);
    try {
        held.arrivingY.insert(held.arrivingY.end(), y, y + count);
    }
    catch (...) {
        held.arrivingX.resize(held.arrivingY.size()); // an x a y, always
        throw;
    }
}

void Plot::setPointValues(int line, const double* values, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Points || !held.finished) {
        throw std::logic_error("plotcore::Plot: values go to a finished scatter");
    }
    if (values == nullptr || count <= 0) {
        setTreeValues(held.points, {});
        held.values = {};
        return;
    }
    if (count != held.points.size()) {
        throw std::invalid_argument("plotcore::Plot: a value a point");
    }
    const std::span<const double> given(values, static_cast<std::size_t>(count));
    setTreeValues(held.points, given);
    held.values = extentOf(held.points.values);
}

void Plot::setPointColours(int line, const std::uint8_t* rgba, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Points || !held.finished) {
        throw std::logic_error("plotcore::Plot: colours go to a finished scatter");
    }
    if (rgba == nullptr || count <= 0) {
        setTreeColours(held.points, {});
        return;
    }
    if (count != held.points.size()) {
        throw std::invalid_argument("plotcore::Plot: a colour a point");
    }
    setTreeColours(held.points,
                   std::span<const std::uint8_t>(rgba, 4 * static_cast<std::size_t>(count)));
}

void Plot::setPointLabels(int line, std::vector<std::string> labels)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Points || !held.finished) {
        throw std::logic_error("plotcore::Plot: labels go to a finished scatter");
    }
    if (!labels.empty() && static_cast<long long>(labels.size()) != held.points.size()) {
        throw std::invalid_argument("plotcore::Plot: a label a point");
    }
    held.labels = std::move(labels);
}

const std::vector<std::string>* Plot::pointLabels(int line) const
{
    const Line& held = at(line);
    return held.labels.empty() ? nullptr : &held.labels;
}

int Plot::addPath(const double* x, const double* y, long long count, std::string name)
{
    ++generation_;
    if (count < 0) {
        throw std::invalid_argument("plotcore::Plot: a path has no fewer than no points");
    }
    if (count > 0 && (x == nullptr || y == nullptr)) {
        throw std::invalid_argument("plotcore::Plot: a path's points need an x and a y each");
    }
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Path;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    line->length = count;
    line->pathX.assign(x, x + count);
    line->pathY.assign(y, y + count);
    // What it spans counts only the points it draws: an x and a y both finite.
    std::vector<double> xs;
    std::vector<double> ys;
    for (long long i = 0; i < count; ++i) {
        if (std::isfinite(x[i]) && std::isfinite(y[i])) {
            xs.push_back(x[i]);
            ys.push_back(y[i]);
        }
    }
    line->pointY = extentOf(ys);
    const LineExtent across = extentOf(xs);
    line->pointX = across.finite ? Span{across.minimum, across.maximum} : Span{0.0, 0.0};
    line->pointXPositive = across.positive ? across.positiveMinimum : 0.0;
    line->finished = true;
    lines_.push_back(std::move(line));
    fitAll();
    return lineCount() - 1;
}

std::optional<PathPoints> Plot::drawPath(int line) const
{
    const Line& held = at(line);
    if (held.kind != LineKind::Path) {
        return std::nullopt;
    }
    return PathPoints{held.pathX, held.pathY};
}

int Plot::addBins(const double* edges, const double* counts, long long count, std::string name)
{
    ++generation_;
    if (count < 0) {
        throw std::invalid_argument("plotcore::Plot: a histogram has no fewer than no bins");
    }
    if (count > 0 && (edges == nullptr || counts == nullptr)) {
        throw std::invalid_argument("plotcore::Plot: bins need their edges and their counts");
    }
    for (long long i = 0; count > 0 && i <= count; ++i) {
        if (!std::isfinite(edges[i]) || (i > 0 && !(edges[i] > edges[i - 1]))) {
            throw std::invalid_argument("plotcore::Plot: a histogram's edges are finite and "
                                        "ascending");
        }
    }
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Bins;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    line->length = count;
    if (count > 0) {
        line->binEdges.assign(edges, edges + count + 1);
        line->binCounts.assign(counts, counts + count);
    }
    // A bar rises from zero, so zero is part of what a linear y spans; the
    // smallest positive count is still what a logarithmic one starts at.
    std::vector<double> ys = line->binCounts;
    if (count > 0) {
        ys.push_back(0.0);
    }
    line->pointY = extentOf(ys);
    line->pointX = count > 0 ? Span{edges[0], edges[count]} : Span{0.0, 0.0};
    // On a logarithmic x a bin is drawn from a positive edge: the first one,
    // if a bin starts there.
    line->pointXPositive = 0.0;
    for (long long i = 0; i < count; ++i) {
        if (edges[i] > 0.0) {
            line->pointXPositive = edges[i];
            break;
        }
    }
    line->finished = true;
    lines_.push_back(std::move(line));
    fitAll();
    return lineCount() - 1;
}

int Plot::addBand(const double* low, const double* high, long long count, std::string name)
{
    ++generation_;
    if (count < 0) {
        throw std::invalid_argument("plotcore::Plot: a band has no fewer than no samples");
    }
    if (count > 0 && (low == nullptr || high == nullptr)) {
        throw std::invalid_argument("plotcore::Plot: a band needs its low and its high curve");
    }
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Band;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    const long long each = lineBudget() / (lineKindCount() + 2);
    if (count > 0) {
        line->pyramid = pyramidOf(low, count, baseBucketFor(count, each));
        line->upper = pyramidOf(high, count, baseBucketFor(count, each));
    }
    line->length = count;
    line->finished = true;
    lines_.push_back(std::move(line));
    fitAll();
    return lineCount() - 1;
}

int Plot::addEnvelope(std::span<const int> lines, std::string name, bool mean)
{
    for (const int member : lines) {
        if (at(member).kind != LineKind::Line) {
            throw std::logic_error("plotcore::Plot: an envelope is of lines");
        }
    }
    ++generation_;
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Band;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    line->envelope = true;
    line->envelopeMean = mean;
    line->members.assign(lines.begin(), lines.end());
    line->finished = true;
    lines_.push_back(std::move(line));
    return lineCount() - 1;
}

std::vector<int> Plot::envelopeOf(int line) const
{
    return at(line).members;
}

std::vector<BandStation> Plot::foldEnvelope(const Line& held, const ColumnGrid& grid) const
{
    // The fold of the folds: for each column, what each member has in it --
    // its fold there, as its bars have it, the extremes of its elements
    // between the column's edges and of the stroke out of them to the next
    // one; and its stroke where it crosses either edge -- and the least and
    // greatest of that across the members. A stroke across an edge is a
    // straight line between the two elements either side, in axis positions,
    // which on a logarithmic axis is the logarithm of x; where the member is
    // held coarser than its elements, it is the buckets of the two, whole. So
    // the band holds every member's stroke, all of it, in a column of a
    // thousand elements a member and in one between two of its samples alike.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const auto columns = static_cast<std::size_t>(grid.count);
    std::vector<double> lows(columns + 2, std::numeric_limits<double>::infinity());
    std::vector<double> highs(columns + 2, -std::numeric_limits<double>::infinity());
    std::vector<double> sums(columns, 0.0);
    std::vector<int> summed(columns, 0);
    bool meaned = held.envelopeMean;
    const auto positionOf = [&](double x) {
        return grid.logarithmic ? (x > 0.0 ? std::log(x) : nan) : x;
    };
    // A station at each end of the grid, at its outer edges, so that the band
    // reaches the pane's sides; slot 0 and slot columns + 1.
    const auto take = [&](std::size_t slot, double low, double high) {
        if (std::isfinite(low)) {
            lows[slot] = std::min(lows[slot], low);
        }
        if (std::isfinite(high)) {
            highs[slot] = std::max(highs[slot], high);
        }
    };
    for (const int index : held.members) {
        const Line& member = at(index);
        if (!drawable(member) || drawnOf(member).empty()) {
            continue;
        }
        const LinePyramid& drawn = drawnOf(member);
        meaned = meaned && drawn.baseBucket() == 1;
        const TimeBase* time = timeOf(member);
        // Either way it runs: a column's elements are the run between its
        // edges, and the elements an edge falls between are the same two.
        long long count = drawn.length;
        if (time != nullptr) {
            if (!timeSorted(member, *time)) {
                continue;
            }
            count = std::min<long long>(count, timeCount(member, *time));
        }
        if (count <= 0) {
            continue;
        }
        const auto elementAt = [&](long long k) {
            const double x = grid.edge(k);
            if (time != nullptr) {
                return timeBefore(member, *time, count, x, false);
            }
            return elementPast(x, startOf(member), stepOf(member), count);
        };
        const auto xAt = [&](long long i) {
            return time != nullptr ? timeAt(member, *time, i, false)
                                   : startOf(member) + static_cast<double>(i) * stepOf(member);
        };
        const double* raw = drawn.baseBucket() == 1 ? drawn.levels.front().values.data() : nullptr;
        // The stroke between elements e - 1 and e at x, as a low and a high.
        const auto across = [&](long long e, double x) -> std::optional<std::pair<double, double>> {
            if (e <= 0 || e >= count) {
                return std::nullopt;
            }
            if (raw == nullptr) {
                // Buckets: the two, and the stroke between them, whole.
                const Extremes both = extremesOver(drawn, e - 1, e);
                return both.found() ? std::optional(std::pair{both.lowest, both.highest})
                                    : std::nullopt;
            }
            const double a = raw[e - 1];
            const double b = raw[e];
            const double pa = positionOf(xAt(e - 1));
            const double pb = positionOf(xAt(e));
            const double p = positionOf(x);
            if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(pa) ||
                !std::isfinite(pb) || !std::isfinite(p)) {
                return std::nullopt;
            }
            const double t = pb != pa ? std::clamp((p - pa) / (pb - pa), 0.0, 1.0) : 0.5;
            const double v = a + t * (b - a);
            return std::pair{v, v};
        };
        std::vector<long long> edges(columns + 1);
        for (std::size_t k = 0; k <= columns; ++k) {
            edges[k] = elementAt(grid.first + static_cast<long long>(k));
        }
        std::vector<std::optional<std::pair<double, double>>> crossing(columns + 1);
        for (std::size_t k = 0; k <= columns; ++k) {
            crossing[k] = across(edges[k], grid.edge(grid.first + static_cast<long long>(k)));
        }
        if (crossing.front()) {
            take(0, crossing.front()->first, crossing.front()->second);
        }
        if (crossing.back()) {
            take(columns + 1, crossing.back()->first, crossing.back()->second);
        }
        for (std::size_t k = 0; k < columns; ++k) {
            const long long from = std::min(edges[k], edges[k + 1]);
            const long long to = std::max(edges[k], edges[k + 1]);
            for (const std::size_t edge : {k, k + 1}) {
                if (crossing[edge]) {
                    take(k + 1, crossing[edge]->first, crossing[edge]->second);
                }
            }
            if (to > from) {
                const Extremes inside = extremesOver(drawn, from, to);
                if (inside.found()) {
                    take(k + 1, inside.lowest, inside.highest);
                }
            }
            if (!meaned || raw == nullptr) {
                continue;
            }
            // The mean of what it has in the column; between two samples, its
            // stroke at the column's middle.
            double sum = 0.0;
            int finite = 0;
            for (long long i = from; i < to; ++i) {
                if (std::isfinite(raw[i])) {
                    sum += raw[i];
                    ++finite;
                }
            }
            double own = finite > 0 ? sum / finite : nan;
            if (finite == 0 && to == from) {
                const double left = grid.edge(grid.first + static_cast<long long>(k));
                const double right = grid.edge(grid.first + static_cast<long long>(k) + 1);
                const double middle = grid.logarithmic && left > 0.0 && right > 0.0
                                          ? std::sqrt(left * right)
                                          : (left + right) / 2.0;
                if (const auto at = across(from, middle)) {
                    own = at->first;
                }
            }
            if (std::isfinite(own)) {
                sums[k] += own;
                ++summed[k];
            }
        }
    }
    std::vector<BandStation> out;
    out.reserve(columns + 2);
    for (std::size_t slot = 0; slot < columns + 2; ++slot) {
        BandStation station;
        if (slot == 0 || slot == columns + 1) {
            station.x = grid.edge(grid.first + (slot == 0 ? 0 : static_cast<long long>(columns)));
        }
        else {
            const double left = grid.edge(grid.first + static_cast<long long>(slot) - 1);
            const double right = grid.edge(grid.first + static_cast<long long>(slot));
            station.x = grid.logarithmic && left > 0.0 && right > 0.0 ? std::sqrt(left * right)
                                                                      : (left + right) / 2.0;
            if (meaned && summed[slot - 1] > 0) {
                station.mean = sums[slot - 1] / summed[slot - 1];
            }
        }
        const bool found = lows[slot] <= highs[slot];
        station.low = found ? lows[slot] : nan;
        station.high = found ? highs[slot] : nan;
        if ((slot == 0 || slot == columns + 1) && !found) {
            continue; // no member reaches the grid's end
        }
        out.push_back(station);
    }
    return out;
}

std::vector<BandStation> Plot::drawBand(int line, const ColumnGrid& grid) const
{
    const Line& held = at(line);
    std::vector<BandStation> out;
    if (held.envelope) {
        if (grid.count <= 0) {
            return out;
        }
        // Asked again for the same columns by the reading and the pick in a
        // frame; folded again when anything held changes.
        if (held.envelopeGrid != grid || held.envelopeGeneration != generation_) {
            held.envelopeStations = foldEnvelope(held, grid);
            held.envelopeGrid = grid;
            held.envelopeGeneration = generation_;
        }
        return held.envelopeStations;
    }
    if (held.kind != LineKind::Band || !held.finished || held.pyramid.empty() || grid.count <= 0) {
        return out;
    }
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const TimeBase* time = timeOf(held);
    long long count = held.length;
    bool ascending = stepOf(held) > 0.0;
    const auto sample = [&](long long i) {
        BandStation station;
        station.x = xOfElement(held, i);
        station.element = i;
        if (held.pyramid.baseBucket() == 1 && held.upper.baseBucket() == 1) {
            station.low = held.pyramid.levels.front().values[static_cast<std::size_t>(i)];
            station.high = held.upper.levels.front().values[static_cast<std::size_t>(i)];
        }
        else {
            // Below the base, the bucket it is in.
            const Extremes low = extremesOver(held.pyramid, i, i + 1);
            const Extremes high = extremesOver(held.upper, i, i + 1);
            station.low = low.found() ? low.lowest : nan;
            station.high = high.found() ? high.highest : nan;
        }
        return station;
    };
    if (time != nullptr) {
        count = std::min<long long>(held.length, time->size());
        // A time base that doubles back has no column a run of samples could
        // be: every sample, in its order.
        if (!time->sorted()) {
            out.reserve(static_cast<std::size_t>(count));
            for (long long i = 0; i < count; ++i) {
                out.push_back(sample(i));
            }
            return out;
        }
        ascending = time->ascending();
    }
    // The element an edge falls before, as drawColumns() has it.
    const auto elementAt = [&](long long k) {
        const double x = grid.edge(k);
        if (time != nullptr) {
            return time->before(count, x);
        }
        return elementPast(x, startOf(held), stepOf(held), count);
    };
    // Along x, whichever way the samples run: a column's samples are the run
    // between its two edges, and the sample past either end is beside it.
    long long edge = elementAt(grid.first);
    const long long ahead = ascending ? edge - 1 : edge;
    if (ahead >= 0 && ahead < count) {
        out.push_back(sample(ahead));
    }
    for (int k = 0; k < grid.count; ++k) {
        const long long next = elementAt(grid.first + k + 1);
        const long long from = std::min(edge, next);
        const long long to = std::max(edge, next);
        edge = next;
        // A sample or two is drawn where it is, and more as the column's fold:
        // a pixel can show no more of them.
        if (to - from <= 2) {
            for (long long j = 0; j < to - from; ++j) {
                out.push_back(sample(ascending ? from + j : to - 1 - j));
            }
            continue;
        }
        const Extremes low = extremesOver(held.pyramid, from, to);
        const Extremes high = extremesOver(held.upper, from, to);
        const double left = grid.edge(grid.first + k);
        const double right = grid.edge(grid.first + k + 1);
        BandStation station;
        station.x = grid.logarithmic && left > 0.0 && right > 0.0 ? std::sqrt(left * right)
                                                                  : (left + right) / 2.0;
        station.low = low.found() ? low.lowest : nan;
        station.high = high.found() ? high.highest : nan;
        out.push_back(station);
    }
    const long long behind = ascending ? edge : edge - 1;
    if (behind >= 0 && behind < count) {
        out.push_back(sample(behind));
    }
    return out;
}

std::optional<BinCounts> Plot::drawBins(int line) const
{
    const Line& held = at(line);
    if (held.kind != LineKind::Bins) {
        return std::nullopt;
    }
    return BinCounts{held.binEdges, held.binCounts};
}

namespace {

/// Whether `count` nodes from `nodes` are finite and ascending.
bool ascendingNodes(const double* nodes, long long count)
{
    for (long long i = 0; i < count; ++i) {
        if (!std::isfinite(nodes[i]) || (i > 0 && !(nodes[i] > nodes[i - 1]))) {
            return false;
        }
    }
    return true;
}

} // namespace

void Plot::setGrid(int line, const double* x, long long xCount, const double* y, long long yCount,
                   const double* values)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Grid) {
        throw std::logic_error("plotcore::Plot: only a map is a grid of values");
    }
    if (xCount < 0 || yCount < 0) {
        throw std::invalid_argument("plotcore::Plot: a map has no fewer than no nodes");
    }
    if (yCount > 0 && xCount > kMaxLineLength / yCount) {
        throw std::length_error("plotcore::Plot: a map of more values than can be counted");
    }
    const long long count = xCount * yCount;
    if ((xCount > 0 && x == nullptr) || (yCount > 0 && y == nullptr) ||
        (count > 0 && values == nullptr)) {
        throw std::invalid_argument("plotcore::Plot: a map needs its nodes and its values");
    }
    if (!ascendingNodes(x, xCount) || !ascendingNodes(y, yCount)) {
        throw std::invalid_argument("plotcore::Plot: a map's nodes are finite and ascending");
    }
    // Copied before anything of the map it was is let go: a map is its nodes
    // and as many values as they ask for, or it is the one before.
    std::vector<double> nodesX(x, x + xCount);
    std::vector<double> nodesY(y, y + yCount);
    std::vector<double> copied(values, values + count);
    held.gridX = std::move(nodesX);
    held.gridY = std::move(nodesY);
    held.gridValues = std::move(copied);
    if (held.gridMask.size() != held.gridValues.size()) {
        held.gridMask.clear();
    }
    held.length = count;
    // What the nodes span, and not the tiles round them, which reach half a
    // step past the outer ones. A map over a model's inputs has its outer
    // nodes on the inputs' bounds, which are what its axes are to span; and
    // a finer map over the same inputs spans the same, so it replaces a
    // coarser one in the same view -- the view is held as a share of what the
    // lines span, and a map's tiles would have moved it by half the coarser
    // step. A host that wants every tile whole fits them in (fitXLow, ...).
    held.pointY = count > 0 ? extentOf(held.gridY) : LineExtent{};
    held.pointX = count > 0 ? Span{x[0], x[xCount - 1]} : Span{0.0, 0.0};
    held.pointXPositive = 0.0;
    for (long long i = 0; count > 0 && i < xCount; ++i) {
        if (x[i] > 0.0) {
            held.pointXPositive = x[i];
            break;
        }
    }
    held.values = extentOf(held.gridValues);
    held.finished = true;
    held.forget();
}

int Plot::addGrid(const double* x, long long xCount, const double* y, long long yCount,
                  const double* values, std::string name)
{
    ++generation_;
    auto line = std::make_unique<Line>();
    line->name = std::move(name);
    line->kind = LineKind::Grid;
    line->dataGeneration = generation_;
    line->id = nextId_++;
    lines_.push_back(std::move(line));
    try {
        setGrid(lineCount() - 1, x, xCount, y, yCount, values);
    }
    catch (...) {
        lines_.pop_back();
        throw;
    }
    fitAll();
    return lineCount() - 1;
}

void Plot::setGridMask(int line, const std::uint8_t* mask, long long count, Rgba colour, bool hatch)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Grid) {
        throw std::logic_error("plotcore::Plot: only a map's tiles are masked");
    }
    if (mask == nullptr || count <= 0) {
        held.gridMask.clear();
        return;
    }
    if (count != static_cast<long long>(held.gridValues.size())) {
        throw std::invalid_argument("plotcore::Plot: a mask is a flag a value of the map");
    }
    held.gridMask.assign(mask, mask + count);
    held.gridMaskColour = colour;
    held.gridHatch = hatch;
}

std::optional<GridValues> Plot::drawGrid(int line) const
{
    const Line& held = at(line);
    if (held.kind != LineKind::Grid) {
        return std::nullopt;
    }
    return GridValues{held.gridX,    held.gridY,          held.gridValues,
                      held.gridMask, held.gridMaskColour, held.gridHatch};
}

LineKind Plot::kind(int line) const
{
    return at(line).kind;
}

LineExtent Plot::valueExtent(int line) const
{
    // Points that carry colours of their own are not coloured by their values,
    // and run no colour axis over them.
    const Line& held = at(line);
    if (held.kind == LineKind::Grid) {
        return held.values;
    }
    return held.kind == LineKind::Points && !held.points.values.empty() && held.points.rgba.empty()
               ? held.values
               : LineExtent{};
}

const PointTree* Plot::drawPoints(int line, bool xLog, bool yLog) const
{
    const Line& held = at(line);
    if (held.kind != LineKind::Points || !held.finished) {
        return nullptr;
    }
    rebuildPointTree(held.points, xLog, yLog);
    return &held.points;
}

void Plot::removeLine(int line)
{
    ++generation_;
    (void)at(line);
    lines_.erase(lines_.begin() + line);
    // An envelope's members after it move down one, and it leaves them.
    for (const std::unique_ptr<Line>& held : lines_) {
        std::erase(held->members, line);
        for (int& member : held->members) {
            member -= member > line ? 1 : 0;
        }
    }
}

void Plot::clear()
{
    ++generation_;
    lines_.clear();
}

std::string Plot::name(int line) const
{
    return at(line).name;
}

void Plot::setName(int line, std::string name)
{
    ++generation_;
    at(line).name = std::move(name);
    at(line).dataGeneration = generation_;
}

long long Plot::length(int line) const
{
    const Line& held = at(line);
    if (held.envelope) {
        // As long as its longest line that can be drawn: one with none is
        // nothing to draw.
        long long longest = 0;
        for (const int member : held.members) {
            longest = std::max(longest, drawable(at(member)) ? at(member).length : 0);
        }
        return longest;
    }
    return held.length;
}

bool Plot::finished(int line) const
{
    return at(line).finished;
}

bool Plot::reserved(int line) const
{
    const Line& held = at(line);
    return held.kind == LineKind::Line && !held.finished && held.builder == nullptr;
}

bool Plot::ready(int line) const
{
    return drawable(at(line));
}

void Plot::setIndexAxis(double start, double step)
{
    ++generation_;
    if (!std::isfinite(start) || !std::isfinite(step) || step == 0.0) {
        return;
    }
    indexStart_ = start;
    indexStep_ = step;
    for (const std::unique_ptr<Line>& line : lines_) {
        line->forget();
        line->dataGeneration = generation_;
    }
}

void Plot::setTime(const double* values, long long count)
{
    ++generation_;
    time_ = TimeBase(values, count);
    for (const std::unique_ptr<Line>& line : lines_) {
        line->forget();
        line->dataGeneration = generation_;
    }
}

void Plot::setLineTime(int line, const double* values, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.pointed() || held.envelope) {
        throw std::logic_error("plotcore::Plot: a scatter's or a path's x is its own, and an "
                               "envelope's its lines'");
    }
    held.time = TimeBase(values, count);
    held.readTime.reset();
    held.index.reset();
    held.forget();
}

long long Plot::timeAllowance() const
{
    // Half the line's share: the time base of a line is never more than half
    // of what its values may be held at, and never less than a piece.
    return std::max(share() / 2, kTimePiece / 8);
}

void Plot::setLineTimeReader(int line, long long count, LineReader reader)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind != LineKind::Line) {
        throw std::logic_error("plotcore::Plot: only a line reads its time");
    }
    if (!reader || count <= 0) {
        setLineTime(line, nullptr, 0);
        return;
    }
    if (count > kMaxLineLength) {
        throw std::length_error("plotcore::Plot: a time base of more elements than can be "
                                "counted");
    }
    // Read whole, in pieces, into what is kept; the line keeps what it had
    // until the read has succeeded. Each piece is held in stretches and
    // joined to the ones before, and once they outgrow the allowance only
    // every stride-th element is kept, the stride doubled until they fit: a
    // time base of noise ends as samples, and one even in pieces as a few
    // stretches whatever its length.
    const long long allowance = timeAllowance();
    Line::ReadTime read;
    read.length = count;
    TimeBase kept;
    std::vector<double> piece;
    std::vector<double> pending;
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    double last = std::numeric_limits<double>::quiet_NaN();
    const auto keepPending = [&]() {
        if (!pending.empty()) {
            kept.append(TimeBase(pending.data(), static_cast<long long>(pending.size())));
            pending.clear();
        }
        while (kept.doubles() > allowance && kept.size() > 1) {
            kept = everyOther(kept);
            read.stride *= 2;
        }
    };
    for (long long first = 0; first < count; first += kTimePiece) {
        const long long take = std::min(kTimePiece, count - first);
        piece.resize(static_cast<std::size_t>(take));
        if (!reader(first, take, piece.data())) {
            throw std::runtime_error("plotcore::Plot: the time base could not be read");
        }
        for (long long k = 0; k < take; ++k) {
            const double t = piece[static_cast<std::size_t>(k)];
            if (!std::isfinite(t)) {
                read.up = read.down = false;
            }
            else {
                low = std::min(low, t);
                high = std::max(high, t);
                if (t > 0.0 && (read.positive == 0.0 || t < read.positive)) {
                    read.positive = t;
                }
                if (std::isfinite(last)) {
                    read.up = read.up && last <= t;
                    read.down = read.down && last >= t;
                }
            }
            last = t;
            if ((first + k) % read.stride == 0) {
                pending.push_back(t);
            }
        }
        keepPending();
    }
    if (low <= high) {
        read.span = Span{low, high};
    }
    read.reader = std::move(reader);
    held.time = std::move(kept);
    held.readTime = std::move(read);
    held.index.reset();
    held.forget();
}

long long Plot::timeCount(const Line& line, const TimeBase& time) const
{
    return &time == &line.time && line.readTime ? line.readTime->length : time.size();
}

bool Plot::timeSorted(const Line& line, const TimeBase& time) const
{
    if (&time == &line.time && line.readTime) {
        return line.readTime->up || line.readTime->down;
    }
    return time.sorted();
}

bool Plot::timeAscending(const Line& line, const TimeBase& time) const
{
    if (&time == &line.time && line.readTime) {
        return line.readTime->up;
    }
    return time.ascending();
}

long long Plot::timeBefore(const Line& line, const TimeBase& time, long long count, double x,
                           bool exact, bool* approximate) const
{
    if (&time != &line.time || !line.readTime || line.readTime->stride == 1) {
        return time.before(count, x);
    }
    const Line::ReadTime& read = *line.readTime;
    const long long s = read.stride;
    count = std::clamp<long long>(count, 0, read.length);
    const bool ascending = read.up;
    const auto isBefore = [&](double t) { return ascending ? t < x : t >= x; };
    // Samples 0 to k - 1 are before x and sample k is not, so the answer is
    // past element (k - 1) * s and at most k * s.
    const long long samples = count == 0 ? 0 : (count - 1) / s + 1;
    const long long k = time.before(samples, x);
    if (k == 0) {
        return 0;
    }
    const long long from = (k - 1) * s + 1;
    const long long to = std::min(k * s, count);
    if (from >= to) {
        return to;
    }
    std::vector<double> between;
    const double* elements = nullptr;
    if (line.viewing(from) && line.viewing(to - 1)) {
        elements = line.viewTime.data() + (from - line.viewTimeFirst);
    }
    else if (exact) {
        for (const Line::Before& before : line.befores) {
            if (before.count == count && before.x == x) {
                return before.answer;
            }
        }
        between.resize(static_cast<std::size_t>(to - from));
        if (read.reader(from, to - from, between.data())) {
            const long long answer =
                from +
                (std::partition_point(between.begin(), between.end(), isBefore) - between.begin());
            line.befores[line.nextBefore] = {count, x, answer};
            line.nextBefore = (line.nextBefore + 1) % line.befores.size();
            return answer;
        }
    }
    if (elements == nullptr) {
        if (approximate != nullptr) {
            *approximate = true;
        }
        return to;
    }
    return from + (std::partition_point(elements, elements + (to - from), isBefore) - elements);
}

double Plot::timeAt(const Line& line, const TimeBase& time, long long i, bool exact) const
{
    if (&time != &line.time || !line.readTime || line.readTime->stride == 1) {
        return time.at(i);
    }
    const Line::ReadTime& read = *line.readTime;
    if (i < 0 || i >= read.length) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const long long s = read.stride;
    if (i % s == 0) {
        return time.at(i / s);
    }
    if (line.viewing(i)) {
        return line.viewTime[static_cast<std::size_t>(i - line.viewTimeFirst)];
    }
    if (exact) {
        double t = std::numeric_limits<double>::quiet_NaN();
        return read.reader(i, 1, &t) ? t : std::numeric_limits<double>::quiet_NaN();
    }
    // The nearest sample, as an axis summarised to its samples is read.
    const long long nearest = std::min((i + s / 2) / s, time.size() - 1);
    return time.at(nearest);
}

void Plot::armViewTime(const Line& line, long long from, long long to) const
{
    if (!line.readTime || line.readTime->stride == 1) {
        line.viewTime.clear();
        return;
    }
    const Line::ReadTime& read = *line.readTime;
    from = std::max<long long>(from, 0);
    to = std::min(to, read.length);
    if (from >= to || (line.viewing(from) && line.viewing(to - 1))) {
        return;
    }
    // Wider than is read, the samples answer; otherwise half as much again
    // either side, as far as kViewTime allows, so that a pan reads again only
    // once it has gone some way.
    const long long width = to - from;
    if (width > kViewTime) {
        return;
    }
    const long long margin = std::min(width / 2, (kViewTime - width) / 2);
    const long long readFrom = std::max<long long>(from - margin, 0);
    const long long readTo = std::min(to + margin, read.length);
    // Let go before the read: elements under another's first would be believed.
    line.viewTime.clear();
    std::vector<double> times(static_cast<std::size_t>(readTo - readFrom));
    if (!read.reader(readFrom, readTo - readFrom, times.data())) {
        return;
    }
    line.viewTime = std::move(times);
    line.viewTimeFirst = readFrom;
}

void Plot::setLineIndexAxis(int line, double start, double step)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.pointed() || held.envelope) {
        throw std::logic_error("plotcore::Plot: a scatter's or a path's x is its own, and an "
                               "envelope's its lines'");
    }
    if (!std::isfinite(start) || !std::isfinite(step) || step == 0.0) {
        throw std::invalid_argument("plotcore::Plot: an index axis is a finite start and step");
    }
    held.time = {};
    held.readTime.reset();
    held.index = std::pair{start, step};
    held.forget();
}

double Plot::startOf(const Line& line) const
{
    return line.index.has_value() ? line.index->first : indexStart_;
}

double Plot::stepOf(const Line& line) const
{
    return line.index.has_value() ? line.index->second : indexStep_;
}

void Plot::setLineDashed(int line, const std::uint8_t* flags, long long count)
{
    ++generation_;
    Line& held = at(line);
    held.dataGeneration = generation_;
    if (held.kind == LineKind::Points) {
        throw std::logic_error("plotcore::Plot: a scatter's points join nothing to dash");
    }
    // A stretch is kept as a span of x, which a path that turns back has no
    // use for: a path takes a dash whole, as LineSettings::dash.
    if (held.kind != LineKind::Line) {
        throw std::logic_error("plotcore::Plot: a path or bins are dashed whole, by the setting, "
                               "and a band is not stroked");
    }
    if (count != 0 && (flags == nullptr || count != held.length)) {
        throw std::invalid_argument("plotcore::Plot: a flag an element, as many as the line has");
    }
    held.dashed.clear();
    for (long long i = 0; i < count; ++i) {
        if (flags[i] == 0) {
            continue;
        }
        if (!held.dashed.empty() && held.dashed.back().second == i - 1) {
            held.dashed.back().second = i;
        }
        else {
            held.dashed.emplace_back(i, i);
        }
    }
}

double Plot::xOfElement(const Line& line, long long i) const
{
    if (const TimeBase* time = timeOf(line)) {
        return timeAt(line, *time, i, true);
    }
    return startOf(line) + static_cast<double>(i) * stepOf(line);
}

std::optional<Point> Plot::sampleAt(int line, long long element) const
{
    const Line& held = at(line);
    if (!drawable(held) || element < 0 || element >= held.length) {
        return std::nullopt;
    }
    if (held.kind == LineKind::Points) {
        // The tree is in its own order; a focus is one point, found once.
        const PointTree& tree = held.points;
        for (std::size_t slot = 0; slot < tree.element.size(); ++slot) {
            if (tree.element[slot] == static_cast<std::uint64_t>(element)) {
                return Point(tree.x[slot], tree.y[slot]);
            }
        }
        return std::nullopt;
    }
    if (held.kind == LineKind::Path) {
        const auto at = static_cast<std::size_t>(element);
        const double x = held.pathX[at];
        const double y = held.pathY[at];
        return std::isfinite(x) && std::isfinite(y) ? std::optional<Point>(Point(x, y))
                                                    : std::nullopt;
    }
    if (held.kind == LineKind::Band) {
        // Between its two curves, where a ring round it is drawn.
        if (held.pyramid.baseBucket() != 1 || held.upper.baseBucket() != 1) {
            return std::nullopt;
        }
        const auto at = static_cast<std::size_t>(element);
        const double low = held.pyramid.levels.front().values[at];
        const double high = held.upper.levels.front().values[at];
        const double x = xOfElement(held, element);
        return std::isfinite(low) && std::isfinite(high) && std::isfinite(x)
                   ? std::optional<Point>(Point(x, (low + high) / 2.0))
                   : std::nullopt;
    }
    if (held.kind == LineKind::Grid) {
        // Its node, the middle of its tile.
        const auto across = static_cast<long long>(held.gridX.size());
        return Point(held.gridX[static_cast<std::size_t>(element % across)],
                     held.gridY[static_cast<std::size_t>(element / across)]);
    }
    if (held.kind == LineKind::Bins) {
        // The middle of the bin's top, as its edges' mean: where a ring round
        // it is drawn on a linear x, and inside the bin on any.
        const auto at = static_cast<std::size_t>(element);
        const double count = held.binCounts[at];
        return std::isfinite(count) ? std::optional<Point>(Point(
                                          (held.binEdges[at] + held.binEdges[at + 1]) / 2.0, count))
                                    : std::nullopt;
    }
    const LinePyramid& pyramid = drawnOf(held);
    if (element >= pyramid.length) {
        return std::nullopt; // still to arrive
    }
    double value = std::numeric_limits<double>::quiet_NaN();
    if (pyramid.baseBucket() == 1) {
        value = pyramid.levels.front().values[static_cast<std::size_t>(element)];
    }
    else if (!held.reader || !held.reader(element, 1, &value)) {
        return std::nullopt;
    }
    const double x = xOfElement(held, element);
    if (!std::isfinite(value) || !std::isfinite(x)) {
        return std::nullopt;
    }
    return Point(x, value);
}

std::vector<Span> Plot::dashedStretches(int line) const
{
    const Line& held = at(line);
    std::vector<Span> out;
    out.reserve(held.dashed.size());
    for (const auto& [first, last] : held.dashed) {
        const double low = xOfElement(held, first);
        const double high = xOfElement(held, last);
        if (!std::isfinite(low) || !std::isfinite(high)) {
            continue;
        }
        // A quarter of the way to the element beside each end, or of the way
        // to the one inside it where the line ends there.
        const auto reach = [&](long long at, long long beside, long long inside) {
            const double next =
                xOfElement(held, beside >= 0 && beside < held.length ? beside : inside);
            const double here = xOfElement(held, at);
            return std::isfinite(next) ? std::abs(next - here) / 4.0 : 0.0;
        };
        const double lowReach = reach(first, first - 1, first + 1);
        const double highReach = reach(last, last + 1, last - 1);
        out.push_back(Span{std::min(low, high) - (low <= high ? lowReach : highReach),
                           std::max(low, high) + (low <= high ? highReach : lowReach)});
    }
    return out;
}

bool Plot::hasTime(int line) const
{
    return timeOf(at(line)) != nullptr;
}

const TimeBase* Plot::timeOf(const Line& line) const
{
    if (!line.time.empty()) {
        return &line.time;
    }
    if (line.index.has_value()) {
        return nullptr; // its own index axis beats a shared time
    }
    if (!time_.empty()) {
        return &time_;
    }
    return nullptr;
}

void Plot::setAppetite(Appetite appetite)
{
    ++generation_;
    appetite_ = appetite;
    fitAll();
    for (const std::unique_ptr<Line>& line : lines_) {
        line->dataGeneration = generation_;
    }
}

void Plot::setBudgetBytes(long long bytes)
{
    ++generation_;
    budgetBytes_ = std::max<long long>(bytes, 0);
    fitAll();
    for (const std::unique_ptr<Line>& line : lines_) {
        line->dataGeneration = generation_;
    }
}

long long Plot::baseBucket(int line) const
{
    return drawnOf(at(line)).baseBucket();
}

void Plot::setPaneColumns(int columns)
{
    columns_ = std::clamp(columns, 1, kMaxPoints);
}

void Plot::setView(double xLow, double xHigh, bool xLog)
{
    if (lineViews_) {
        for (const std::unique_ptr<Line>& line : lines_) {
            line->view.reset();
        }
        lineViews_ = false;
    }
    if (!std::isfinite(xLow) || !std::isfinite(xHigh) || !(xHigh > xLow)) {
        viewSet_ = false;
        return;
    }
    viewLow_ = xLow;
    viewHigh_ = xHigh;
    xLog_ = xLog;
    viewSet_ = true;
}

void Plot::setLineView(int line, double xLow, double xHigh)
{
    if (std::isfinite(xLow) && std::isfinite(xHigh) && xHigh > xLow) {
        at(line).view = Span{xLow, xHigh};
        lineViews_ = true;
    }
}

std::optional<Span> Plot::viewOf(const Line& line) const
{
    if (line.view.has_value()) {
        return line.view;
    }
    return viewSet_ ? std::optional<Span>(Span{viewLow_, viewHigh_}) : std::nullopt;
}

LineExtent Plot::extent(int line) const
{
    const Line& held = at(line);
    if (held.pointed()) {
        return held.finished ? held.pointY : LineExtent{};
    }
    if (held.envelope) {
        // Its members', together: it spans what they do.
        LineExtent found;
        for (const int member : held.members) {
            const LineExtent own = extent(member);
            if (own.finite) {
                found.minimum = found.finite ? std::min(found.minimum, own.minimum) : own.minimum;
                found.maximum = found.finite ? std::max(found.maximum, own.maximum) : own.maximum;
                found.finite = true;
            }
            if (own.positive && (!found.positive || own.positiveMinimum < found.positiveMinimum)) {
                found.positive = true;
                found.positiveMinimum = own.positiveMinimum;
            }
        }
        return found;
    }
    LineExtent found;
    if (!drawable(held) || drawnOf(held).empty()) {
        return found;
    }
    if (held.extent.has_value()) {
        return *held.extent;
    }
    wholeLineWalks_.add(1);
    const Extremes all = extremesOver(drawnOf(held), 0, drawnOf(held).length);
    found.finite = all.found();
    found.minimum = all.lowest;
    found.maximum = all.highest;
    found.positive = smallestPositive(drawnOf(held), found.positiveMinimum);
    if (held.kind == LineKind::Band) {
        // From the least of the low curve to the greatest of the high one.
        const Extremes up = extremesOver(held.upper, 0, held.upper.length);
        if (up.found()) {
            found.minimum = found.finite ? std::min(found.minimum, up.lowest) : up.lowest;
            found.maximum = found.finite ? std::max(found.maximum, up.highest) : up.highest;
            found.finite = true;
        }
        double positive = 0.0;
        if (smallestPositive(held.upper, positive) &&
            (!found.positive || positive < found.positiveMinimum)) {
            found.positive = true;
            found.positiveMinimum = positive;
        }
    }
    held.extent = found;
    return found;
}

Span Plot::xExtent(int line) const
{
    const Line& held = at(line);
    if (held.pointed()) {
        return held.pointX;
    }
    if (held.envelope) {
        std::optional<Span> found;
        for (const int member : held.members) {
            if (!drawable(at(member)) || at(member).length == 0) {
                continue;
            }
            const Span own = xExtent(member);
            found =
                found ? Span{std::min(found->low, own.low), std::max(found->high, own.high)} : own;
        }
        return found.value_or(Span{0.0, 0.0});
    }
    const long long count = held.length;
    if (const TimeBase* time = timeOf(held)) {
        if (held.timeSpan.has_value()) {
            return *held.timeSpan;
        }
        if (time == &held.time && held.readTime) {
            // Found by the read, of every element. A line shorter than its
            // time base is drawn against its first elements only, but a time
            // base read is the run's own, and as long.
            held.timeSpan = held.readTime->span.value_or(Span{0.0, 0.0});
            return *held.timeSpan;
        }
        wholeLineWalks_.add(1);
        held.timeSpan = time->extent(count).value_or(Span{0.0, 0.0});
        return *held.timeSpan;
    }
    const double first = startOf(held);
    const double last =
        first + static_cast<double>(std::max<long long>(count - 1, 0)) * stepOf(held);
    return {std::min(first, last), std::max(first, last)};
}

double Plot::xPositiveMinimum(int line) const
{
    const Line& held = at(line);
    if (held.pointed()) {
        return held.pointXPositive;
    }
    if (held.envelope) {
        double found = 0.0;
        for (const int member : held.members) {
            const double own = xPositiveMinimum(member);
            found = own > 0.0 && (found == 0.0 || own < found) ? own : found;
        }
        return found;
    }
    if (const TimeBase* time = timeOf(held)) {
        if (held.timePositive.has_value()) {
            return *held.timePositive;
        }
        if (time == &held.time && held.readTime) {
            held.timePositive = held.readTime->positive;
            return *held.timePositive;
        }
        wholeLineWalks_.add(1);
        held.timePositive = time->positiveMinimum(held.length);
        return *held.timePositive;
    }
    const Span span = xExtent(line);
    return gridPositiveMin(span.low, span.high, stepOf(held));
}

bool Plot::positionsOf(const Line& line, double xLow, double xHigh, double& low, double& high) const
{
    if (const TimeBase* time = timeOf(line)) {
        const bool sorted = timeSorted(line, *time);
        const bool ascending = timeAscending(line, *time);
        if (!sorted) {
            return false;
        }
        const long long count = std::min<long long>(line.length, timeCount(line, *time));
        const long long a = timeBefore(line, *time, count, ascending ? xLow : xHigh, true);
        const long long b = timeBefore(line, *time, count, ascending ? xHigh : xLow, true);
        // One element either side, so the line enters and leaves the pane at
        // its edges.
        low = static_cast<double>(std::max<long long>(a - 1, 0));
        high = static_cast<double>(std::min<long long>(b + 1, count));
        return true;
    }
    low = (xLow - startOf(line)) / stepOf(line);
    high = (xHigh - startOf(line)) / stepOf(line);
    if (low > high) {
        std::swap(low, high);
    }
    return std::isfinite(low) && std::isfinite(high);
}

void Plot::foldSummary(Line& line) const
{
    if (line.summaryColumns == columns_) {
        return;
    }
    line.summary.clear();
    line.summaryAt.clear();
    if (!fillWhole(drawnOf(line), columns_, line.summary, line.stride, line.step,
                   &line.summaryAt)) {
        line.stride = 1;
        line.step = 1.0;
    }
    line.summaryColumns = columns_;
}

void Plot::foldCloser(Line& line) const
{
    double low = 0.0;
    double high = 0.0;
    const std::optional<Span> view = viewOf(line);
    if (!view.has_value() || !positionsOf(line, view->low, view->high, low, high)) {
        line.window.reset();
        return;
    }
    const auto length = static_cast<double>(drawnOf(line).length);
    low = std::clamp(low, 0.0, length);
    high = std::clamp(high, 0.0, length);
    // The drawn run: twice the pane, at a bucket no wider than a column of it.
    //
    // It was the viewer's resolution, as many buckets as the run has columns,
    // and bucketFor rounds a bucket up to a power of two: so a bucket was
    // between one column and two. Each bucket is two points, its least and its
    // greatest in the order they came, and the stroke from one bucket to the
    // next joins whichever came last to whichever comes first. Within a
    // column nobody sees that join. Across two it is a stroke of its own: a
    // walk with a one-sample spike every 1.9 columns, in buckets 1.9 columns
    // wide, had 85 of its 410 spikes joined peak to peak, plateaus where the
    // line was at its foot, and the ground showing between strokes two columns
    // apart. Twice the buckets puts a bucket between half a column and one,
    // and the same walk has one such join.
    const int buckets = 4 * columns_;
    std::optional<PlotWindow> want = windowFor(low, high, drawnOf(line).length, buckets);
    const long long base = drawnOf(line).baseBucket();
    if (!want.has_value()) {
        // No run shorter than the line -- which is not to say that the summary
        // is fine enough. It has a bucket a column and the run has two, so
        // between the two lies an octave of zoom where the run wanted is the
        // whole line and finer than the summary: a line of between one and two
        // elements a column was drawn two elements a bucket however far it was
        // zoomed in, and any line as much as twice as coarsely as the pane.
        long long bucket = high > low ? bucketFor(low, high, buckets) : line.stride;
        if (!line.reader) {
            bucket = std::max(bucket, base);
        }
        // A bucket no finer is not worth a second fold: the summary's is the
        // elements by the pane's columns, and not a power of two.
        //
        // One up to half as coarse again was let stand too, and that was a
        // bucket of up to three columns where the run before it had one of a
        // column and a fifth. A million-sample walk with a spike every 997th
        // went, in one step of the wheel, from buckets of 512 to the
        // summary's 1300 at 532 elements a column: its strokes stood two and
        // a half columns apart with the ground between them, a quarter of its
        // spikes were gone, and 79 of the rest were joined peak to peak, a
        // plateau where the line had been at its foot.
        //
        // So the summary stands where it is no coarser than the bucket
        // wanted, and where its own bucket is no wider than a column, which
        // it is whenever the whole line is on the pane: that is the picture
        // it was folded for. Its stride is the elements by the columns,
        // rounded up, so it is asked as that is: the least stride that puts
        // what is seen on the pane's columns.
        if (line.stride <= bucket ||
            static_cast<double>(line.stride - 1) * columns_ < high - low) {
            line.window.reset();
            return;
        }
        const long long whole = drawnOf(line).length;
        want = PlotWindow{0, whole, bucket, static_cast<int>((whole + bucket - 1) / bucket)};
    }
    if (want->bucket < base && !line.reader) {
        // Finer than anything held, and nothing to read it from: the finest
        // run the pyramid can fold, which is a run at its base. Asked for as
        // the span that puts one base bucket in each of `buckets` -- windowFor
        // rounds its bucket up to a power of two, and the base is one, so that
        // is the base exactly. Dividing the bucket count by how far short the
        // wanted bucket fell is not: the rounding can leave it short again,
        // and the closer look then fell all the way back to the summary --
        // two points across a window of a hundred elements.
        want = windowFor(low, low + static_cast<double>(base) * buckets / 2.0, drawnOf(line).length,
                         buckets);
        if (!want.has_value() || want->bucket != base) {
            line.window.reset();
            return;
        }
    }
    if (line.window == want) {
        return;
    }
    line.closer.clear();
    line.closerAt.clear();
    if (want->bucket >= base) {
        if (!fillWindow(drawnOf(line), *want, line.closer, &line.closerAt)) {
            line.window.reset();
            return;
        }
    }
    else {
        // Below the base: the reader, for this run and nothing else -- and the
        // element after it, where the line has one, because that is the seam
        // of the run's last bucket (see Levels.hpp). A run drawn sample for
        // sample has no buckets and needs none.
        const long long take = std::min(want->span, drawnOf(line).length - want->first);
        const bool seamed = want->bucket > 1 && want->first + take < drawnOf(line).length;
        std::vector<double> raw(static_cast<std::size_t>(std::max<long long>(take, 0)) +
                                (seamed ? 1 : 0));
        if (take <= 0 ||
            !line.reader(want->first, static_cast<long long>(raw.size()), raw.data())) {
            line.window.reset();
            return;
        }
        if (want->bucket == 1) {
            line.closer = std::move(raw);
        }
        else {
            reduceBucketsLocated(raw.data(), take, want->bucket, want->first, line.closer,
                                 line.closerAt,
                                 seamed ? raw.back() : std::numeric_limits<double>::quiet_NaN());
        }
    }
    line.window = want;
}

void Plot::foldAt(Line& line, const std::vector<double>& edges, bool ends) const
{
    const TimeBase* time = timeOf(line);
    ColumnFold fold;
    foldColumns(drawnOf(line), edges, fold, ends);
    line.foldValues = std::move(fold.values);
    line.foldXs.resize(fold.positions.size());
    for (std::size_t i = 0; i < fold.positions.size(); ++i) {
        const double p = fold.positions[i];
        if (time == nullptr) {
            line.foldXs[i] = startOf(line) + p * stepOf(line);
        }
        else {
            line.foldXs[i] = timeAt(line, *time, static_cast<long long>(std::max(p, 0.0)), false);
        }
    }
    line.foldSummarised = fold.summarised;
}

bool Plot::foldUneven(Line& line, long long bucket) const
{
    const TimeBase* time = timeOf(line);
    // No finer than the pyramid's base there is nothing to fold a column from.
    const std::optional<Span> view = viewOf(line);
    if (!view.has_value() || time == nullptr || bucket <= drawnOf(line).baseBucket() ||
        !timeSorted(line, *time)) {
        return false;
    }
    double low = 0.0;
    double high = 0.0;
    if (!positionsOf(line, view->low, view->high, low, high)) {
        return false;
    }
    const long long count = std::min<long long>(drawnOf(line).length, timeCount(line, *time));
    const auto from = static_cast<long long>(low);
    const auto to = std::min(static_cast<long long>(high), count) - 1;

    // A run of buckets puts one on each column only where the elements come
    // evenly. Where they do not -- many on one x at the end of a time base
    // that stopped, a fast stretch and then a slow one, a pause -- the bucket
    // is sized by the many, and the few are drawn a straight stroke across as
    // much of the pane as a bucket of them takes.
    const double widest = kUnevenColumns * (view->high - view->low) / columns_;
    const auto xAt = [&](long long i) {
        return std::clamp(timeAt(line, *time, i, false), view->low, view->high);
    };
    bool uneven = false;
    double before = to >= from ? xAt(from) : 0.0;
    for (long long i = from; i < to && !uneven;) {
        i = std::min(i + bucket, to);
        const double at = xAt(i);
        uneven = std::abs(at - before) > widest;
        before = at;
    }
    if (!uneven) {
        return false;
    }

    // The elements of each column folded on their own, as a logarithmic axis
    // folds them: a column of one or two is drawn as its elements. The columns
    // are those of columnGridFor, which a pan does not move, and half a pane
    // more either side.
    const std::optional<ColumnGrid> pane =
        columnGridFor(view->low, view->high, xLog_, 10.0, columns_);
    if (!pane.has_value()) {
        return false;
    }
    const auto covers = [&](const ColumnGrid& held) {
        return held.first <= pane->first &&
               held.first + held.count >= pane->first + pane->count + 1;
    };
    if (line.unevenGrid.has_value() && line.foldTime == time &&
        line.unevenGrid->perColumn == pane->perColumn &&
        line.unevenGrid->logarithmic == pane->logarithmic && covers(*line.unevenGrid)) {
        return true;
    }
    if (line.readTime) {
        armViewTime(line, from, to + 1);
    }
    ColumnGrid grid = *pane;
    grid.first -= columns_ / 2;
    grid.count += 2 * (columns_ / 2) + 1;
    std::vector<double> edges;
    edges.reserve(static_cast<std::size_t>(grid.count) + 3);
    for (long long k = 0; k <= grid.count; ++k) {
        edges.push_back(
            static_cast<double>(timeBefore(line, *time, count, grid.edge(grid.first + k), false)));
    }
    if (!timeAscending(line, *time)) {
        std::reverse(edges.begin(), edges.end());
    }
    // One element either side, so the line enters and leaves the pane however
    // far off the next one is.
    if (edges.front() > 0.0) {
        edges.insert(edges.begin(), edges.front() - 1.0);
    }
    if (edges.back() < static_cast<double>(count)) {
        edges.push_back(edges.back() + 1.0);
    }
    line.foldArmed = false;
    foldAt(line, edges, true);
    line.foldTime = time;
    line.unevenGrid = grid;
    return true;
}

bool Plot::foldLog(Line& line) const
{
    const std::optional<Span> view = viewOf(line);
    if (!xLog_ || !view.has_value()) {
        return false;
    }
    const TimeBase* time = timeOf(line);
    const int mode = time != nullptr ? 1 : 0;
    if (line.foldArmed && line.foldTime == time &&
        line.grid.serves(startOf(line), stepOf(line), mode, columns_, view->low, view->high)) {
        return true;
    }
    line.foldArmed = false;
    line.grid.remake(startOf(line), stepOf(line), mode, columns_, view->low, view->high);
    if (!line.grid.columns.has_value()) {
        return false;
    }
    std::vector<double> edges;
    if (line.readTime) {
        // The elements of a strided time base in view, if few enough to read:
        // the fold's edges and xs are then exact.
        double low = 0.0;
        double high = 0.0;
        if (positionsOf(line, view->low, view->high, low, high)) {
            armViewTime(line, static_cast<long long>(low), static_cast<long long>(high) + 1);
        }
    }
    if (time == nullptr) {
        edgesAlong(*line.grid.columns, startOf(line), stepOf(line), edges);
    }
    else {
        const bool sorted = timeSorted(line, *time);
        const bool ascending = timeAscending(line, *time);
        if (!sorted) {
            return false;
        }
        // A strided time base folds to within its stride where the view is
        // wider than its elements read: a column there holds hundreds.
        const long long count = std::min<long long>(drawnOf(line).length, timeCount(line, *time));
        for (long long k = line.grid.columns->first; k <= line.grid.columns->last; ++k) {
            edges.push_back(static_cast<double>(
                timeBefore(line, *time, count, line.grid.columns->edge(k), false)));
        }
        if (!ascending) {
            std::reverse(edges.begin(), edges.end());
        }
    }
    line.unevenGrid.reset();
    foldAt(line, edges, false);
    line.foldTime = time;
    line.foldArmed = true;
    return true;
}

bool Plot::concurrent(int line) const
{
    // What a line folds it keeps for itself. A reader is the host's, and may
    // not expect to be called on a thread it does not know.
    const Line& held = at(line);
    return !held.reader && !held.readTime;
}

PlotLine Plot::drawLine(int line) const
{
    const Line& held = at(line);
    PlotLine drawn;
    if (!drawable(held) || drawnOf(held).empty() || held.kind != LineKind::Line) {
        return drawn;
    }
    auto& line_ = const_cast<Line&>(held);
    if (foldLog(line_)) {
        drawn.values = held.foldValues.data();
        drawn.count = static_cast<long long>(held.foldValues.size());
        drawn.xs = held.foldXs.data();
        drawn.summarised = held.foldSummarised;
        return drawn;
    }
    foldSummary(line_);
    foldCloser(line_);
    if (foldUneven(line_, held.window.has_value() ? held.window->bucket : held.stride)) {
        drawn.values = held.foldValues.data();
        drawn.count = static_cast<long long>(held.foldValues.size());
        drawn.xs = held.foldXs.data();
        drawn.summarised = held.foldSummarised;
        return drawn;
    }
    if (held.window.has_value() && held.readTime) {
        // The elements of a strided time base under the run drawn, so that the
        // axis this line is drawn against, asked next, is exact across it.
        armViewTime(held, held.window->first, held.window->first + held.window->span + 1);
    }
    if (held.window.has_value()) {
        double low = 0.0;
        double high = 0.0;
        const std::optional<Span> view = viewOf(held);
        if (view.has_value() && positionsOf(held, view->low, view->high, low, high) &&
            held.window->covers(std::clamp(low, 0.0, static_cast<double>(drawnOf(held).length)),
                                std::clamp(high, 0.0, static_cast<double>(drawnOf(held).length)))) {
            drawn.values = held.closer.data();
            drawn.count = static_cast<long long>(held.closer.size());
            drawn.positionStart = static_cast<double>(held.window->first);
            drawn.positionStep =
                held.window->bucket == 1 ? 1.0 : static_cast<double>(held.window->bucket) / 2.0;
            if (!held.closerAt.empty() && held.closerAt.size() == held.closer.size()) {
                drawn.positions = held.closerAt.data();
            }
            drawn.summarised = held.window->bucket > 1;
            return drawn;
        }
    }
    drawn.values = held.summary.data();
    drawn.count = static_cast<long long>(held.summary.size());
    drawn.positionStep = held.step;
    if (!held.summaryAt.empty() && held.summaryAt.size() == held.summary.size()) {
        drawn.positions = held.summaryAt.data();
    }
    drawn.summarised = held.stride > 1;
    return drawn;
}

DrawnColumns Plot::drawColumns(int line, const ColumnGrid& grid) const
{
    const Line& held = at(line);
    if (!drawable(held) || drawnOf(held).empty() || grid.count <= 0 ||
        held.kind != LineKind::Line) {
        return {};
    }
    const TimeBase* time = timeOf(held);
    long long count = drawnOf(held).length;
    if (time != nullptr) {
        // A time base that doubles back has no column a run of elements could
        // be: the samples of one pixel are from all over the line.
        if (!timeSorted(held, *time)) {
            return {};
        }
        count = std::min<long long>(drawnOf(held).length, timeCount(held, *time));
    }
    // The element an edge falls before. Each element is in exactly one column,
    // whichever way the line runs along x: a line running right to left has
    // its elements in descending order across the columns, and the same run of
    // them lies between two edges. A time base read at a stride knows an edge
    // only to within it outside its elements read about the view, and a bar
    // is not drawn from a guess: the line is stroked there.
    bool approximate = false;
    const auto elementAt = [&](long long k) {
        const double x = grid.edge(k);
        if (time != nullptr) {
            return timeBefore(held, *time, count, x, false, &approximate);
        }
        return elementPast(x, startOf(held), stepOf(held), count);
    };

    // What is kept, moved to where this grid wants it, and the run of columns
    // that is left to fold.
    int from = 0;
    int to = grid.count;
    if (held.barGrid.has_value() && held.barGrid->sameColumns(grid)) {
        const long long along = grid.first - held.barGrid->first;
        const auto kept = static_cast<long long>(grid.count) - std::abs(along);
        if (kept > 0) {
            const auto move = [&](auto& values) {
                if (along > 0) {
                    std::copy(values.begin() + along, values.end(), values.begin());
                }
                else if (along < 0) {
                    std::copy_backward(values.begin(), values.end() + along, values.end());
                }
            };
            move(held.barLows);
            move(held.barHighs);
            move(held.barKinds);
            move(held.barCounts);
            from = along > 0 ? static_cast<int>(kept) : 0;
            to = along > 0 ? grid.count : static_cast<int>(-along);
        }
    }
    held.barGrid.reset();
    held.barLows.resize(static_cast<std::size_t>(grid.count));
    held.barHighs.resize(static_cast<std::size_t>(grid.count));
    held.barKinds.resize(static_cast<std::size_t>(grid.count));
    held.barCounts.resize(static_cast<std::size_t>(grid.count));

    // Asked of every column before any is folded. An inner column with no
    // element has nothing to draw and stays empty: a pause in a time base, the
    // sparse end of a logarithmic axis, a window of more columns than samples.
    // The occupied columns keep their bars. One that holds elements but fewer
    // than a base bucket would come out as that bucket, wider than itself, and
    // its neighbours would too: that column is undrawable, and without
    // `partial` the line is stroked.
    const long long base = drawnOf(held).baseBucket();
    const auto fresh = static_cast<std::size_t>(to - from);
    std::vector<long long> edges(fresh + 1);
    for (std::size_t i = 0; i <= fresh; ++i) {
        edges[i] = elementAt(grid.first + from + static_cast<long long>(i));
    }
    if (approximate) {
        return {};
    }
    const auto finer = [&](long long first, long long last) {
        return first > 0 && last < count && last > first && last - first < base;
    };
    if (!grid.partial) {
        for (std::size_t i = 0; i < fresh; ++i) {
            if (finer(std::min(edges[i], edges[i + 1]), std::max(edges[i], edges[i + 1]))) {
                return {};
            }
        }
    }

    const auto foldOf = [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const long long first = std::min(edges[i], edges[i + 1]);
            const long long last = std::max(edges[i], edges[i + 1]);
            const auto column = static_cast<std::size_t>(from) + i;
            double low = std::numeric_limits<double>::quiet_NaN();
            double high = low;
            held.barKinds[column] =
                finer(first, last)
                    ? kColumnThin
                    : (first < last && (first == 0 || last == count) ? kColumnCut : kColumnWhole);
            held.barCounts[column] = last - first;
            if (first < last && held.barKinds[column] != kColumnThin) {
                const Extremes found = extremesOver(drawnOf(held), first, last);
                if (found.found()) {
                    low = found.lowest;
                    high = found.highest;
                }
            }
            held.barLows[column] = low;
            held.barHighs[column] = high;
        }
    };
    // Over the pool when a zoom has to fold a whole pane of them, which on one
    // thread is a sizeable part of a frame once there are a few dozen lines. A
    // pan folds a column or two, and is not worth waking anything for.
    constexpr std::size_t kAlone = 256;
    if (fresh < kAlone) {
        foldOf(0, fresh);
    }
    else {
        const long long pieces =
            std::min<long long>(poolThreads(), static_cast<long long>(fresh / (kAlone / 2)));
        parallelFor(pieces, [&](long long piece) {
            const auto at = static_cast<std::size_t>(piece);
            const auto of = static_cast<std::size_t>(pieces);
            foldOf(fresh * at / of, fresh * (at + 1) / of);
        });
    }
    columnsFolded_.add(static_cast<long long>(fresh));
    held.barGrid = grid;

    DrawnColumns drawn;
    drawn.lows = held.barLows.data();
    drawn.highs = held.barHighs.data();
    drawn.kinds = held.barKinds.data();
    drawn.counts = held.barCounts.data();
    drawn.count = grid.count;
    return drawn;
}

PlotAxis Plot::drawAxis(int line) const
{
    const Line& held = at(line);
    PlotAxis axis;
    axis.start = startOf(held);
    axis.step = stepOf(held);
    // A fold onto columns states each sample's x, along an even axis too.
    axis.ordered = axis.step != 0.0;
    if (const TimeBase* time = timeOf(held)) {
        axis.ordered = timeSorted(held, *time);
        // Held whole -- as values, or in stretches given back exactly -- so a
        // position is an element and its x is that element's time, exactly.
        axis.values = time->data();
        axis.time = axis.values == nullptr ? time : nullptr;
        axis.count = time->size();
        axis.valueStep = 1.0;
        if (time == &held.time && held.readTime && held.readTime->stride > 1) {
            // Read at a stride: its samples are an axis summarised as the
            // viewer's are, a position taking the nearest, and the elements
            // read about the view are its closer run, exact.
            axis.valueStep = static_cast<double>(held.readTime->stride);
            if (!held.viewTime.empty()) {
                axis.closerValues = held.viewTime.data();
                axis.closerCount = static_cast<long long>(held.viewTime.size());
                axis.closerStart = static_cast<double>(held.viewTimeFirst);
                axis.closerStep = 1.0;
            }
        }
    }
    return axis;
}

} // namespace plotcore
