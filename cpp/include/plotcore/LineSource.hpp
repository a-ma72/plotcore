// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// What a figure asks of the lines it draws, and nothing more.
//
// A Figure draws the lines of its own Plot unless it is handed a source of
// the host's. The viewer is the host that needs one: its lines are read out
// of a file on a thread of their own, a run at a time, and held under a
// budget shared between every plot in the window -- none of which a Figure
// should know about, and all of which ends in the same two answers a Plot
// gives: the line as it is drawn now, and the axis it is drawn against.
//
// So the questions are exactly the ones a Figure asks of its Plot, and a
// source answers them for whatever it holds. Two of them are not questions
// but news: the window the reader is looking at (setView, setPaneColumns),
// which is what lets a source decide what is worth folding or reading, and
// where a zoom is heading (focus), which is what lets it read that way before
// the reader gets there. A source that holds every line whole, as a Plot
// does, can take the news and do nothing with it.
//
// Lines are numbered from zero in the order they are drawn. A source need not
// hand over every line it has -- the viewer's Plot tab draws the first
// sixty-four rows of ten thousand -- so a line also says which *series* it
// is: the number the palette colours it by and the legend names it by, which
// does not move when a line before it is left out. See series().
//
// A line may also be a scatter: points given by an x and a y each, drawn as
// dots (Scatter.hpp). It is a line of another kind and not a second sort of
// thing, so it is numbered with the lines, coloured and named by its series,
// moved, scaled, stacked and hidden as a line is, and the axes are drawn over
// both. What a figure asks of one is its extent, as of any line, and its points
// (drawPoints); a source with no scatters answers neither, and has none.
//
// The other kinds are the same bargain. A path is points drawn in the order
// given, which a contour needs and a line's x that never goes back cannot
// give; bins are a histogram, counts between edges, drawn as filled bars from
// zero rather than as a stroke through a step; a band is the area between two
// curves on a line's x, folded into the pane's columns as a line's bars are;
// each kind is a question with an answer that is no such line, so a source
// that has none of them answers nothing and is asked nothing more.

#include "plotcore/Camera.hpp"
#include "plotcore/Levels.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Scatter.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>

namespace plotcore {

/// The values of a line: its finite extent, and the smallest of it above zero,
/// which is where a logarithmic y axis starts.
struct LineExtent
{
    bool finite = false;
    double minimum = 0.0;
    double maximum = 0.0;
    bool positive = false;
    double positiveMinimum = 0.0;
};

/// A line folded onto the columns of a grid: each column's smallest and largest
/// value, the stroke out of it included, or NaN for both where the column holds
/// nothing finite or lies past either end of the line. `count` of each, the
/// source's, on the terms of LineSource::drawLine.
struct DrawnColumns
{
    const double* lows = nullptr;
    const double* highs = nullptr;
    /// What is unusual about each of them, as a ColumnKind, or null when nothing
    /// is.
    const unsigned char* kinds = nullptr;
    /// How many elements each column holds, or null when the source does not
    /// say. Adaptive fills a column of more than one without asking the
    /// neighbours' heights.
    const long long* counts = nullptr;
    int count = 0;
};

/// What a line is: elements along an x the plot gives them, points that each
/// carry an x of their own, points drawn as a stroke in the order given, a
/// histogram's bins, the area between two curves along a line's x, or a map
/// of values on a grid of nodes.
enum class LineKind
{
    Line,
    Points,
    Path,
    Bins,
    Band,
    Grid,
};

/// A path's points, in the order they are drawn: an x and a y each, NaN in
/// either a break. Borrowed from the source, on the terms of drawPoints.
struct PathPoints
{
    std::span<const double> x;
    std::span<const double> y;
};

/// A histogram: a count a bin, NaN for none, and one more edge than counts,
/// ascending. Borrowed from the source, on the terms of drawPoints.
struct BinCounts
{
    std::span<const double> edges;
    std::span<const double> counts;
};

/// A map of values: a value a node of the grid `x` by `y`, each axis's nodes
/// finite and ascending, the values along x first -- the value at (x[i], y[j])
/// is values[j * x.size() + i], a row of the map a y, as an image is held --
/// NaN for none. A node is the middle of its tile. `mask` is empty or a flag a
/// value: the tiles it marks are veiled in `maskColour`, or hatched in it.
/// Borrowed from the source, on the terms of drawPoints.
struct GridValues
{
    std::span<const double> x;
    std::span<const double> y;
    std::span<const double> values;
    std::span<const std::uint8_t> mask;
    Rgba maskColour;
    bool hatch = false;
};

/// A place along a band: its x, and the two curves there -- one sample's, with
/// its element, or the least low and the greatest high of a column of many,
/// with none. NaN in either is a break.
struct BandStation
{
    double x = 0.0;
    double low = 0.0;
    double high = 0.0;
    long long element = -1;
    /// An envelope's mean there (Plot::addEnvelope), drawn as a stroke
    /// through the band and read beside its two curves; NaN for none.
    double mean = std::numeric_limits<double>::quiet_NaN();
};

class LineSource
{
public:
    LineSource() = default;
    LineSource(const LineSource&) = default;
    LineSource(LineSource&&) noexcept = default;
    LineSource& operator=(const LineSource&) = default;
    LineSource& operator=(LineSource&&) noexcept = default;
    virtual ~LineSource() = default;

    // --- the lines ---------------------------------------------------------
    [[nodiscard]] virtual int lineCount() const = 0;
    /// Which line this is to the palette and the legend: its place among every
    /// line the host has, drawn or not. A palette colours a line by it, so a
    /// line keeps its colour when one before it is hidden -- PlotSurface's
    /// promise, asked for by `series` and not by position there too. The
    /// line's own number when a source hands over every line it has.
    [[nodiscard]] virtual int series(int line) const { return line; }
    [[nodiscard]] virtual std::string name(int line) const = 0;
    /// Elements of the line. The zoom's ceiling follows the longest.
    [[nodiscard]] virtual long long length(int line) const = 0;
    /// Whether it can be drawn yet: a line still arriving is not.
    [[nodiscard]] virtual bool ready(int line) const = 0;

    // --- what the axes are drawn between -------------------------------------
    /// The whole line's values: the y axis is drawn against these and not
    /// against what is on screen, so it does not rescale as a closer look
    /// arrives. Asked once per line per frame.
    [[nodiscard]] virtual LineExtent extent(int line) const = 0;
    /// The finite x the line spans.
    [[nodiscard]] virtual Span xExtent(int line) const = 0;
    /// The smallest x of the line above zero, or 0.
    [[nodiscard]] virtual double xPositiveMinimum(int line) const = 0;

    // --- what is being looked at ---------------------------------------------
    /// Device-pixel columns of the pane: what a line is folded to.
    virtual void setPaneColumns(int columns) = 0;
    /// The window of x on screen, and whether the axis is logarithmic -- which
    /// decides what a column is.
    virtual void setView(double xLow, double xHigh, bool xLog) = 0;
    /// The window of one line drawn on an x axis of its own
    /// (LineSettings::ownXAxis), told after setView, which is of all the
    /// others and of every line until then. A source that keeps no folds by
    /// the window has nothing to do.
    virtual void setLineView(int line, double xLow, double xHigh)
    {
        (void)line;
        (void)xLow;
        (void)xHigh;
    }
    /// Where a zoom of x is heading: the x under the pointer and the factor.
    /// Told before the window that zoom makes is, so whatever is read for it
    /// is read towards the pointer rather than towards the middle of the pane.
    virtual void focus(const GestureFocus& focus) { (void)focus; }
    /// A pan, a reset: nowhere in particular any more.
    virtual void clearFocus() {}

    /// What the lines are at: a number that changes whenever anything a figure
    /// draws of them could -- a line added, removed or appended to, a name, a
    /// time base, a budget -- and stays put while nothing has. The news above
    /// is not such a change: it is the figure's, which knows it already.
    ///
    /// A figure asks once a frame, to know whether the lines it drew last are
    /// the lines it would draw now (Figure::linesGeneration), and a host that
    /// holds them draws them again rather than asking for them again. 0, the
    /// default, says the source cannot tell: then every frame is drawn whole,
    /// which is what a source that reads on a thread of its own wants.
    [[nodiscard]] virtual std::uint64_t generation() const { return 0; }
    /// The same for one line: a number that changes when that line's samples,
    /// time or name could change its picture, and stays put while another line
    /// is added or removed. The default is generation(), so a source that
    /// cannot tell one line from another still draws every line again.
    [[nodiscard]] virtual std::uint64_t lineGeneration(int line) const
    {
        (void)line;
        return generation();
    }
    /// A number that stays with this line while others are added or removed.
    /// The default is the line's number, which is enough while none is taken
    /// out; a Plot gives each line one that does not move.
    [[nodiscard]] virtual std::uint64_t lineId(int line) const
    {
        return static_cast<std::uint64_t>(line) + 1;
    }

    /// Whether what is asked of this line below may be asked on another thread
    /// while others are asked about, each of one line alone. A figure of many
    /// lines then draws them on as many threads as there are. No, for a source
    /// that does not say so.
    [[nodiscard]] virtual bool concurrent(int line) const
    {
        (void)line;
        return false;
    }

    // --- the picture -----------------------------------------------------------
    /// The line as it is drawn now, folded for the view and the pane, with the
    /// element of each extreme. Its arrays are the source's and must stay
    /// valid until the source is next asked something that is not const.
    [[nodiscard]] virtual PlotLine drawLine(int line) const = 0;
    /// The x axis that line is drawn against, on the same terms.
    [[nodiscard]] virtual PlotAxis drawAxis(int line) const = 0;
    /// The line on the columns of `grid`, for a line drawn as bars -- or nothing,
    /// and the figure then strokes it as usual, when a column inside the line
    /// would have to be cut finer than what is held. An inner column that holds
    /// no element is NaN and stays empty; the occupied columns keep their bars.
    /// With `grid.partial` a column finer than what is held is NaN like any
    /// other with nothing to draw, and only a line that has no columns at all
    /// is refused.
    ///
    /// A question and not news: it may be asked for a picture's grid as well as
    /// the pane's, and must read nothing to answer. A source with no way of
    /// answering it says nothing, which is every source until it chooses to.
    [[nodiscard]] virtual DrawnColumns drawColumns(int line, const ColumnGrid& grid) const
    {
        (void)line;
        (void)grid;
        return {};
    }

    /// The stretches of a line drawn dashed, each from the x of its first
    /// element to the x of its last -- widened by a quarter of the way to the
    /// element beside it on either side, so that a point drawn at an element's
    /// x is inside however that x came back from the pane -- in no order. A
    /// segment of its stroke is dashed when both its ends are in one. None,
    /// for a source that dashes nothing.
    [[nodiscard]] virtual std::vector<Span> dashedStretches(int line) const
    {
        (void)line;
        return {};
    }

    /// Element `element` of a line or a scatter, as its x and its value in
    /// the data's units: what a focus is drawn at. None where the source does
    /// not hold the element whole -- a line held coarser than one element a
    /// bucket and with no reader below it -- which draws no focus.
    [[nodiscard]] virtual std::optional<Point> sampleAt(int line, long long element) const
    {
        (void)line;
        (void)element;
        return std::nullopt;
    }

    /// A scatter's labels, one a point by element, an empty one for a point
    /// with none; null for a line with no labels, which is every line of a
    /// source that labels nothing. Valid until the source is next asked
    /// something that is not const.
    [[nodiscard]] virtual const std::vector<std::string>* pointLabels(int line) const
    {
        (void)line;
        return nullptr;
    }

    // --- points ------------------------------------------------------------------
    /// Which kind of line this is. Every line of a source that has no scatters
    /// is a line.
    [[nodiscard]] virtual LineKind kind(int line) const
    {
        (void)line;
        return LineKind::Line;
    }
    /// What a scatter's points or a map's tiles are coloured by, as an extent:
    /// the colour axis is drawn against these, as the y axis is against
    /// `extent`. Asked once per line per frame; not finite for one with no
    /// values.
    [[nodiscard]] virtual LineExtent valueExtent(int line) const
    {
        (void)line;
        return {};
    }
    /// A scatter's points, in a tree over the scales asked, or null for a line
    /// that is not one. The tree is the source's and stays valid until the
    /// source is next asked something that is not const.
    ///
    /// A question and not news, as drawColumns is: it may order the points
    /// again for scales it was not ordered for, which is arithmetic over what
    /// is held, and reads nothing.
    [[nodiscard]] virtual const PointTree* drawPoints(int line, bool xLog, bool yLog) const
    {
        (void)line;
        (void)xLog;
        (void)yLog;
        return nullptr;
    }
    /// A path's points, or nothing for a line that is not one. Held whole: a
    /// contour is a few thousand points, and a frame walks them all.
    [[nodiscard]] virtual std::optional<PathPoints> drawPath(int line) const
    {
        (void)line;
        return std::nullopt;
    }
    /// A histogram's bins, or nothing for a line that is not one.
    [[nodiscard]] virtual std::optional<BinCounts> drawBins(int line) const
    {
        (void)line;
        return std::nullopt;
    }
    /// A map's grid and values, or nothing for a line that is not one.
    [[nodiscard]] virtual std::optional<GridValues> drawGrid(int line) const
    {
        (void)line;
        return std::nullopt;
    }
    /// A band where the columns of `grid` show it, in order along x: a station
    /// a sample where a column holds a sample or two, a column's fold where it
    /// holds more, and the sample beyond each end of the columns, so the band
    /// reaches past the pane. Nothing for a line that is not one.
    [[nodiscard]] virtual std::vector<BandStation> drawBand(int line, const ColumnGrid& grid) const
    {
        (void)line;
        (void)grid;
        return {};
    }
};

} // namespace plotcore
