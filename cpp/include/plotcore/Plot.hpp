// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// Lines held in memory, folded for whatever the reader is looking at.
//
// What the viewer's DatasetPlot and CustomPlot do once the elements are in
// hand, without the file, the thread or the table: each line is held as a
// LinePyramid at the finest base the budget affords, and every picture of it
// is a fold of that pyramid -- the whole-line summary at the pane's width, a
// closer look at the window on screen, and on a logarithmic x axis a fold per
// pixel column. A fold of a pyramid is a few thousand doubles, so every frame
// asks for exactly what it draws and nothing is read ahead: a ladder of held
// runs (RunLadder) exists to hide reads of a file on another thread, which is
// what the viewer has, and here there are none to hide -- a LineReader answers
// in the call that asks it.
//
// A line's x is the index (`start + i * step`), a time base the plot shares,
// or a time base of the line's own -- each one value per element, held whole.
// A time base that only ever goes one way is a map that can be run backwards,
// so a window of x is a window of elements and a closer look follows; one that
// doubles back is drawn from the whole-line summary, as in the viewer.
//
// Lines are copied in. A borrowed buffer is a lifetime the caller has to keep
// across a language boundary, and the copy is not extra: over a base of one
// the pyramid's base *is* the copy. A line too large for the budget is held at
// a coarser base, and a LineReader is what reaches below it.

#include "plotcore/Budget.hpp"
#include "plotcore/Camera.hpp"
#include "plotcore/Levels.hpp"
#include "plotcore/LineSource.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Pyramid.hpp"
#include "plotcore/TimeBase.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace plotcore {

/// Reads `count` elements of a line, from element `first`, into `out`; false
/// when it cannot. What a closer look below the pyramid's base asks.
using LineReader = std::function<bool(long long first, long long count, double* out)>;

/// The most elements of a time base read through a reader (setLineTimeReader)
/// that are read about the view: a view narrower than this is drawn at its
/// elements' own times, and a wider one, whose columns each hold hundreds of
/// elements, at the samples held.
inline constexpr long long kViewTime = 1LL << 20;

/// Every line held whole, so every question a Figure asks of a LineSource is
/// answered out of memory and the news it is told needs nothing read.
class Plot : public LineSource
{
public:
    Plot();
    ~Plot() override;
    Plot(Plot&&) noexcept;
    Plot& operator=(Plot&&) noexcept;
    Plot(const Plot&) = delete;
    Plot& operator=(const Plot&) = delete;

    // --- lines -----------------------------------------------------------
    /// Copy `count` values in as a new line; its index.
    int addLine(const double* values, long long count, std::string name = {});
    /// A line that arrives in pieces: `count` elements, appended in order and
    /// folded as they land, then finished. Not drawn until it is, unless the
    /// plot draws lines as they arrive.
    int beginLine(long long count, std::string name = {});
    void appendToLine(int line, const double* values, long long count);
    void finishLine(int line);
    /// A line's place before its data: its number, and with it its settings
    /// and its series, held for a line whose length is not known yet -- a host
    /// reading lines in their order learns each one's from its first block.
    /// Not drawn, and no extent, until it is begun and then drawn as any line
    /// arriving is.
    int reserveLine(std::string name = {});
    /// Begin the reserved line `line` at `count` elements, as beginLine would.
    void beginReservedLine(int line, long long count);
    /// Draw every line still arriving as what has been folded of it so far,
    /// on the x axis of its whole length -- a line filling in, rather than a
    /// count of the lines in. Off by default: a line is drawn once it is all
    /// there.
    void setDrawArriving(bool on);
    [[nodiscard]] bool drawArriving() const { return drawArriving_; }
    /// Whether a line is all there: added whole, or finished. ready() is
    /// whether it can be drawn, which a line still arriving is while arriving
    /// lines are drawn.
    [[nodiscard]] bool finished(int line) const;
    /// Whether a line is reserved and not yet begun.
    [[nodiscard]] bool reserved(int line) const;
    /// Where a closer look finer than the line's base reads from. A scatter
    /// has none: it is held whole.
    void setLineReader(int line, LineReader reader);

    // --- points --------------------------------------------------------------
    /// Copy `count` points in, an x and a y each, as a new line of points; its
    /// index. Lines and scatters are numbered together.
    int addPoints(const double* x, const double* y, long long count, std::string name = {});
    /// Points that arrive in pieces, as a line may: `count` of them, appended
    /// in order, and finished with finishLine. Not drawn until they are.
    int beginPoints(long long count, std::string name = {});
    void appendPoints(int line, const double* x, const double* y, long long count);
    /// What each point is coloured by, a value a point in the order they were
    /// handed over; none clears them.
    void setPointValues(int line, const double* values, long long count);
    /// Each point's own colour, four bytes a point -- red, green, blue and
    /// alpha, not premultiplied -- in the order they were handed over; none
    /// clears them. Beats the values.
    void setPointColours(int line, const std::uint8_t* rgba, long long count);
    /// A label a point, in the order they were handed over, drawn beside it
    /// (FigureSettings::pointLabels); none clears them.
    void setPointLabels(int line, std::vector<std::string> labels);
    /// A path: `count` points given by an x and a y each, copied in and drawn
    /// as a stroke in the order given -- turning back, crossing itself and
    /// closing on itself as it goes, as a contour does. NaN in either breaks
    /// it. Numbered, named and set as any line.
    int addPath(const double* x, const double* y, long long count, std::string name = {});
    [[nodiscard]] std::optional<PathPoints> drawPath(int line) const override;
    /// A histogram: `count` bins, each a count between two of `count + 1`
    /// edges, copied in. The edges are finite and ascending; a count that is
    /// NaN is a bin with nothing drawn. Drawn as bars from zero, filled, with
    /// their outline, and read as the bin and its count.
    int addBins(const double* edges, const double* counts, long long count, std::string name = {});
    [[nodiscard]] std::optional<BinCounts> drawBins(int line) const override;
    /// A band: the area between `low` and `high`, `count` samples each,
    /// copied in, on the x a line has -- the index axis, the shared time base,
    /// or its own (setLineTime, setLineIndexAxis). NaN in either breaks it.
    /// Drawn under the lines, folded into the pane's columns, and read as the
    /// two curves at the pointer.
    int addBand(const double* low, const double* high, long long count, std::string name = {});
    /// An envelope of `lines`: a band from the least to the greatest the
    /// lines have in each of the pane's columns -- the fold of their folds,
    /// exact at any zoom and with nothing resampled, whatever x each line is
    /// on -- and through the mean of what each has there, when `mean` asks
    /// and every one of them is held whole. It holds nothing of its own, and
    /// is a band to a figure: drawn, read and picked as one, the mean as a
    /// stroke through it. Where a line has no sample in a column, its stroke
    /// across the column is what it has there; a line on a time base that
    /// doubles back has no columns, and is left out. Only lines may be
    /// members; a member that goes leaves the envelope, which an envelope of
    /// none is drawn as nothing.
    int addEnvelope(std::span<const int> lines, std::string name = {}, bool mean = false);
    /// The lines an envelope is of; none for anything else.
    [[nodiscard]] std::vector<int> envelopeOf(int line) const;
    [[nodiscard]] std::vector<BandStation> drawBand(int line,
                                                    const ColumnGrid& grid) const override;
    /// A map: a value a node of `xCount` nodes along x by `yCount` along y,
    /// copied in -- the nodes finite and ascending, each axis's as the
    /// parameter's scale spaces them, and the values along x first (see
    /// GridValues), NaN for none. Drawn as an image of tiles, each round its
    /// node, coloured through the colour axis, and read as the value under the
    /// pointer.
    int addGrid(const double* x, long long xCount, const double* y, long long yCount,
                const double* values, std::string name = {});
    /// The map `line` in place: other nodes and values, the line's number,
    /// name and settings kept -- a finer map replacing a coarser one. A mask
    /// that no longer fits is dropped.
    void setGrid(int line, const double* x, long long xCount, const double* y, long long yCount,
                 const double* values);
    /// Veil the tiles of the map `line` that `mask` marks, a flag a value, in
    /// `colour` -- or hatch them in it -- as where a model extrapolates is
    /// veiled; none clears it.
    void setGridMask(int line, const std::uint8_t* mask, long long count, Rgba colour,
                     bool hatch = false);
    [[nodiscard]] std::optional<GridValues> drawGrid(int line) const override;
    [[nodiscard]] const std::vector<std::string>* pointLabels(int line) const override;
    [[nodiscard]] LineKind kind(int line) const override;
    void removeLine(int line);
    void clear();

    [[nodiscard]] int lineCount() const override;
    [[nodiscard]] std::string name(int line) const override;
    void setName(int line, std::string name);
    /// Elements of the line, as held.
    [[nodiscard]] long long length(int line) const override;
    /// Whether it has finished arriving.
    [[nodiscard]] bool ready(int line) const override;

    // --- x -----------------------------------------------------------------
    /// The x of element `i` of a line with no time: `start + i * step`.
    void setIndexAxis(double start, double step);
    [[nodiscard]] double indexStart() const { return indexStart_; }
    [[nodiscard]] double indexStep() const { return indexStep_; }
    /// A time base every line without its own is drawn against; empty for
    /// none.
    void setTime(const double* values, long long count);
    /// A line's own time base, which beats the shared one; empty for none. A
    /// scatter's x is its own, and it refuses one. It takes the place of the
    /// line's own index axis, as that takes the place of its time.
    void setLineTime(int line, const double* values, long long count);
    /// A line's own time base of `count` elements, read through `reader`
    /// rather than handed over, so that neither the host nor the plot holds
    /// it whole on the way in. It is read once, in pieces, and held in
    /// stretches (TimeBase.hpp) while they fit in half the line's share of
    /// the budget; past that, as every `stride`-th element, the stride a power
    /// of two the budget sets, and `reader` is kept to read the elements
    /// between: those about the view, once a view is narrow enough to read
    /// (kViewTime), and the one a reading asks for. Its extent, least positive
    /// value and order are those of every element, found by the read. Only a
    /// line takes one; a reader that fails leaves the line as it was, and an
    /// empty reader is setLineTime with none.
    void setLineTimeReader(int line, long long count, LineReader reader);
    /// A line's own index axis, `start + i * step`, which beats the shared
    /// time base and the shared index axis and costs nothing: the runs of a
    /// study, evenly spaced each with a step or a start of its own, which a
    /// time base would hold at eight bytes a sample. A line's own time, or
    /// setLineTime with none, puts it back on the shared axes. A scatter
    /// refuses it; so does a step of nought or anything not finite.
    void setLineIndexAxis(int line, double start, double step);
    [[nodiscard]] bool hasTime(int line) const;

    // --- how it is drawn -----------------------------------------------------
    /// Draw `line` dashed where `flags` is set, one flag an element, `count`
    /// of them as many as the line has -- or none, to draw it whole again. A
    /// stroke's segment is dashed when both its ends are flagged: what a
    /// model extrapolates, in a line of what it also interpolates. A
    /// scatter, whose points join nothing, refuses it.
    void setLineDashed(int line, const std::uint8_t* flags, long long count);
    [[nodiscard]] std::vector<Span> dashedStretches(int line) const override;
    [[nodiscard]] std::optional<Point> sampleAt(int line, long long element) const override;

    // --- holding -----------------------------------------------------------
    /// The share of the machine the lines may hold between them, as a tier...
    void setAppetite(Appetite appetite);
    /// ...or pinned to `bytes`, or 0 to go back to the tier.
    void setBudgetBytes(long long bytes);
    [[nodiscard]] Appetite appetite() const { return appetite_; }
    /// Doubles the lines may hold between them.
    [[nodiscard]] long long budgetDoubles() const;
    /// Doubles they hold.
    [[nodiscard]] long long heldDoubles() const;
    /// The finest bucket a line is held at; one is every element.
    [[nodiscard]] long long baseBucket(int line) const;

    // --- what is being looked at -------------------------------------------
    /// Device-pixel columns of the pane: one bucket each.
    void setPaneColumns(int columns) override;
    [[nodiscard]] int paneColumns() const { return columns_; }
    /// Counts every change to what is held, from 1: every call above that can
    /// change a picture, and none of the figure's news.
    [[nodiscard]] std::uint64_t generation() const override { return generation_; }
    [[nodiscard]] std::uint64_t lineGeneration(int line) const override;
    [[nodiscard]] std::uint64_t lineId(int line) const override;
    /// The window of x on screen, and whether the axis is logarithmic -- which
    /// decides what a column is.
    void setView(double xLow, double xHigh, bool xLog) override;
    void setLineView(int line, double xLow, double xHigh) override;

    // --- answers ---------------------------------------------------------------
    [[nodiscard]] LineExtent extent(int line) const override;
    /// The finite x a line spans.
    [[nodiscard]] Span xExtent(int line) const override;
    /// The smallest x of the line above zero, or 0.
    [[nodiscard]] double xPositiveMinimum(int line) const override;
    /// How many times the three above have had to walk a line or a time base.
    ///
    /// A figure asks all three once per line per frame, so each is kept until
    /// what it was worked out from changes. This is the count that holds them
    /// to it, because a duration measures the machine.
    [[nodiscard]] long long wholeLineWalks() const { return wholeLineWalks_.now(); }

    /// The line as it is drawn now: a fold of its pyramid for the view and
    /// the pane, with the element of each extreme. Its arrays are the plot's
    /// and are valid until the next call that is not const.
    [[nodiscard]] bool concurrent(int line) const override;
    [[nodiscard]] PlotLine drawLine(int line) const override;
    /// The x axis that line is drawn against.
    [[nodiscard]] PlotAxis drawAxis(int line) const override;
    /// The line on the columns of `grid`, out of its pyramid. Columns already
    /// folded on the same grid are kept, so a pan folds only what it uncovers.
    [[nodiscard]] DrawnColumns drawColumns(int line, const ColumnGrid& grid) const override;
    /// How many columns have been folded, for the tests to hold that to.
    [[nodiscard]] long long columnsFolded() const { return columnsFolded_.now(); }
    /// What a scatter's points are coloured by.
    [[nodiscard]] LineExtent valueExtent(int line) const override;
    /// A scatter's points, ordered for the scales asked -- again, when they
    /// were last ordered for others.
    [[nodiscard]] const PointTree* drawPoints(int line, bool xLog, bool yLog) const override;

private:
    struct Line;

    [[nodiscard]] Line& at(int line);
    [[nodiscard]] const Line& at(int line) const;
    /// The pyramid a line is drawn from: its own, or while it arrives and
    /// arriving lines are drawn, what is folded of it so far.
    [[nodiscard]] const LinePyramid& drawnOf(const Line& line) const;
    /// Whether a line can be drawn: finished, or arriving with something
    /// folded while arriving lines are drawn.
    [[nodiscard]] bool drawable(const Line& line) const;
    [[nodiscard]] long long share() const;
    /// Lines that are not scatters: what the budget's share is divided by.
    [[nodiscard]] int lineKindCount() const;
    /// Doubles the scatters and paths hold, which the lines' share is taken
    /// after.
    [[nodiscard]] long long pointDoubles() const;
    /// Doubles the lines may hold between them: the budget, less what the
    /// scatters hold.
    [[nodiscard]] long long lineBudget() const;
    void fitAll();
    [[nodiscard]] const TimeBase* timeOf(const Line& line) const;
    // A line's time base, asked through these rather than of `time` itself,
    // since one read at a stride holds only its samples. `time` is timeOf's.
    /// Elements of it.
    [[nodiscard]] long long timeCount(const Line& line, const TimeBase& time) const;
    [[nodiscard]] bool timeSorted(const Line& line, const TimeBase& time) const;
    [[nodiscard]] bool timeAscending(const Line& line, const TimeBase& time) const;
    /// How many of the first `count` elements are before `x`, as
    /// TimeBase::before. A strided time answers from the elements read about
    /// the view, or else by reading the stride the answer is in; with `exact`
    /// false it answers to within its stride instead, and says so in
    /// `approximate`.
    [[nodiscard]] long long timeBefore(const Line& line, const TimeBase& time, long long count,
                                       double x, bool exact, bool* approximate = nullptr) const;
    /// Element `i`: exact, reading it if it must; or with `exact` false, from
    /// the elements read about the view, or else the nearest sample.
    [[nodiscard]] double timeAt(const Line& line, const TimeBase& time, long long i,
                                bool exact) const;
    /// What a line's time base read through a reader may hold, in doubles.
    [[nodiscard]] long long timeAllowance() const;
    /// Read elements `from` to `to` of a strided time base, and some either
    /// side, unless those read already hold them. See Line::viewTime.
    void armViewTime(const Line& line, long long from, long long to) const;
    /// The index axis a line without a time is drawn on: its own, or the
    /// shared one.
    [[nodiscard]] double startOf(const Line& line) const;
    [[nodiscard]] double stepOf(const Line& line) const;
    /// The x of element `i` of `line`: its time, or the index axis's; NaN past
    /// the end of a time base.
    [[nodiscard]] double xOfElement(const Line& line, long long i) const;
    [[nodiscard]] bool positionsOf(const Line& line, double xLow, double xHigh, double& low,
                                   double& high) const;
    /// The window of x a line is folded for, its own or that of all; none
    /// before one was told.
    [[nodiscard]] std::optional<Span> viewOf(const Line& line) const;
    void foldSummary(Line& line) const;
    void foldCloser(Line& line) const;
    [[nodiscard]] bool foldLog(Line& line) const;
    /// Fold the line a pane column at a time, when it is drawn against a time
    /// base whose elements come so unevenly that buckets of `bucket` of them
    /// are coarser than the pane; whether it did.
    [[nodiscard]] bool foldUneven(Line& line, long long bucket) const;
    /// Fold the line between `edges`, positions ascending, into its fold
    /// values and their xs: foldColumns, with its `ends`.
    void foldAt(Line& line, const std::vector<double>& edges, bool ends) const;
    [[nodiscard]] std::vector<BandStation> foldEnvelope(const Line& line,
                                                        const ColumnGrid& grid) const;

    std::vector<std::unique_ptr<Line>> lines_;
    double indexStart_ = 0.0;
    double indexStep_ = 1.0;
    TimeBase time_;
    Appetite appetite_ = Appetite::Medium;
    long long budgetBytes_ = 0;
    int columns_ = 1000;
    double viewLow_ = 0.0;
    double viewHigh_ = 0.0;
    bool viewSet_ = false;
    /// Whether some line was told a window of its own since setView.
    bool lineViews_ = false;
    bool xLog_ = false;
    bool drawArriving_ = false;
    std::uint64_t generation_ = 1;
    std::uint64_t nextId_ = 1;
    void note(Line& line);
    void noteAll();
    /// A count that lines drawn on several threads at once each add to.
    class Count
    {
    public:
        Count() = default;
        Count(const Count& of) : count_(of.now()) {}
        Count& operator=(const Count& of)
        {
            count_.store(of.now(), std::memory_order_relaxed);
            return *this;
        }
        void add(long long more) { count_.fetch_add(more, std::memory_order_relaxed); }
        [[nodiscard]] long long now() const { return count_.load(std::memory_order_relaxed); }

    private:
        std::atomic<long long> count_{0};
    };
    mutable Count wholeLineWalks_;
    mutable Count columnsFolded_;
};

} // namespace plotcore
