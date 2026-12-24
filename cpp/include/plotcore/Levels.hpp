// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// How a line is folded into buckets, how a fold is folded again, and which
// runs of it to hold.
//
// The arithmetic both plots reduce a line with, in one place because there were
// two of it. DatasetTableModel::sampleFrom walked a read buffer and took the
// extremes of each bucket out of it; CustomPlot::readLine did the same thing
// from its own loop over its own reads, and the two agreed about the values
// only because tests/test_customplot.cpp compared them element for element on
// every change. Agreement asserted after the fact is agreement that has to be
// re-asserted after the next change; this is the same arithmetic called twice
// instead.
//
// Everything here is doubles and a vector. No Qt, no HDF5, no window -- so
// tests/test_plotlevels.cpp asserts all of it with nothing open, which is the
// arrangement Projection.hpp already argues for.
//
// One property of an envelope is load-bearing enough to state on its own, and
// coarsenEnvelope() below is built entirely out of it:
//
//   **An envelope can be coarsened exactly, and only coarsened.**
//
// The smallest and the largest of a run are the smallest and the largest of
// the smallests and largests of its parts, so merging adjacent buckets loses
// nothing at all. Splitting one does not work the other way: a bucket's two
// extremes say nothing about which half of it they came from. That asymmetry
// is the whole shape of gui::LinePyramid -- read at the finest bucket the
// budget affords, once, and derive every coarser view from it in memory
// rather than reading the file again.
//
// The second is what a bucket is, and it was wrong until jonassattler/
// H5Scope#30 drew it:
//
//   **A bucket is its elements and the stroke out of it.**
//
// A fold hands over each bucket's two extremes in the order they occurred, and
// the stroke joins one bucket's later extreme straight to the next bucket's
// earlier one. That joining segment is not the line. The line leaves bucket k
// at its last element and enters bucket k+1 at its first, and a bucket's edge
// sits *on* that first element -- bucket b is elements [b * size, (b + 1) *
// size), so the stroke between the two lies wholly in bucket k's column. Folded
// out of the elements alone, that column was drawn short: a rise one sample
// past a boundary stood in the next column, and the segment drawn in its place
// ran from a high of one bucket to a low of the next, across nothing the data
// had. The rule, as the issue put it: the exit and the entry of two
// consecutive buckets change the span of the left one, and only that one.
//
// So every fold of the elements takes in each bucket's **seam**: the first
// element of the bucket after it, at its own position, when both it and the
// bucket's own last element are finite -- a chord through a NaN is a line
// across a gap, which is the one thing a gap must not be. The seam is still an
// element, so a value of an envelope is still the element at its position. It
// is not interpolated at the edge, as a fold over pixel columns with edges
// between the samples would do (the issue's fold.py): on a logarithmic pane,
// whose columns do fall between samples, the left column takes the whole chord
// and its last point stands at that next element, just inside the next column.
//
// The first property survives it, and that is why the seam belongs in the
// fold rather than in the drawing. The seamed extremes of a union are the
// seamed extremes of its parts: the last part's seam is the union's, and every
// other part's seam is an element the union holds anyway. So coarsening a
// seamed envelope is exact -- *provided it adds no seam of its own*, which
// would join a bucket to the next bucket's earlier extreme rather than to its
// first element. coarsenEnvelope() below folds pairs plainly for that reason.

#include "plotcore/Projection.hpp"

#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace plotcore {

/// Most elements one read of a line pulls in one hyperslab.
///
/// The walk reads the elements it thins away rather than seeking past them --
/// contiguous is cheap, seeking is not -- and this is the ceiling on what that
/// buffers. It is also the whole cost model of the layer above: a run of `span`
/// elements costs `ceil(span / kReadRun)` reads **whatever bucket it is folded
/// into**, because the folding happens in memory over a buffer that was read
/// anyway. Resolution is free; span is what costs.
///
/// It lives here rather than in DatasetTableModel, which is where it was
/// written, because both plots now read by it and only one of them could reach
/// a private constant of a table model.
inline constexpr long long kReadRun = 1 << 16;

/// The two extremes of a run, and where each of them occurred.
///
/// Lifted out of DatasetTableModel.cpp, where it was a local struct, without
/// changing a line of the arithmetic.
struct Extremes
{
    double lowest = 0.0;
    double highest = 0.0;
    long long lowAt = -1;
    long long highAt = -1;

    /// Whether anything in the run was finite. A run of NaN has no extremes,
    /// which is a gap, which is what it is.
    [[nodiscard]] bool found() const { return lowAt >= 0; }

    /// The two, **in the order they occurred**. A bucket of two elements *is*
    /// its two elements, and emitting them smallest-first would turn every
    /// descending pair in the line the other way up.
    [[nodiscard]] double first() const { return lowAt <= highAt ? lowest : highest; }
    [[nodiscard]] double second() const { return lowAt <= highAt ? highest : lowest; }

    /// Where each of those occurred: the earlier one, then the later one, in
    /// the order `first()` and `second()` name the values.
    [[nodiscard]] long long firstAt() const { return lowAt <= highAt ? lowAt : highAt; }
    [[nodiscard]] long long secondAt() const { return lowAt <= highAt ? highAt : lowAt; }
};

/// The extremes of `values[from, to)`, skipping whatever is not finite.
[[nodiscard]] Extremes extremesOf(const double* values, long long from, long long to);

/// Take a run's seam into `found`: the stroke from `exit`, the run's last
/// element, to `entry`, the element after it at `entryAt`. See the header.
///
/// Both must be finite and the run must have extremes, or there is no stroke
/// and `found` is left as it is. The entry comes after everything in the run,
/// so it takes an extreme only by passing it -- an equal value already has an
/// earlier occurrence, and the first occurrence is the one an envelope names.
void joinSeam(Extremes& found, double exit, double entry, long long entryAt);

/// The same, for a bucket already folded: `pair` its two values in the order
/// they occurred and `pairAt`, or null, the element each is.
///
/// What a fold that arrives in reads needs. A read ends on a bucket boundary,
/// so its last bucket's seam is the first element of the *next* read, which is
/// not in hand until that read lands; the bucket is folded now and its seam
/// joined then. Occurrence order is enough to do it without positions: the
/// entry is later than both, so it becomes the second of the pair if it
/// passes either.
void joinSeam(double* pair, double* pairAt, double exit, double entry, double entryAt);

/// A read length cut back to a whole number of buckets, so that no read ever
/// stops inside one.
///
/// Without it the walk is still correct -- a bucket a read stopped inside is
/// left for the next one -- but the elements between the bucket's start and
/// that stopping point are then read twice, and "an envelope reads every
/// element exactly once" is a count tests/test_cost.cpp holds both plots to.
/// A bucket wider than a whole read is the one case that cannot be cut back.
[[nodiscard]] long long wholeBuckets(long long length, long long bucket);

/// Fold `count` values into `ceil(count / bucket)` pairs, appended to `out`.
///
/// Two values per bucket, in the order they occurred, and a pair of NaN for a
/// bucket with nothing finite in it. A bucket of one element yields that
/// element twice, which is what the renderer expects of a run it can draw
/// sample for sample.
///
/// Each bucket takes in its seam (see the header): the first element of the
/// bucket after it, which for every bucket but the last is in `values`. The
/// last one's is `next`, the element after `values[count - 1]` in the line --
/// NaN where there is none, or where the caller has not read it, and then the
/// last bucket is its elements alone.
void reduceBuckets(const double* values, long long count, long long bucket,
                   std::vector<double>& out,
                   double next = std::numeric_limits<double>::quiet_NaN());

/// The same fold, and the element each value of it is.
///
/// `positions` receives one index per value appended to `out`, in the same
/// order: the element `extremesOf` found the extreme at, counted from `origin`,
/// which is the index of `values[0]` in the line. reduceBuckets() finds the same
/// two and throws away where they were, which is what drew every extreme at its
/// bucket's start or middle rather than at itself.
///
/// A position is always an element, so a value here is always the element at
/// its position -- there is nothing in between two samples that could be one.
/// A bucket with nothing finite in it is a pair of NaN at the bucket's start,
/// which is a gap and is not drawn. A bucket's seam is an element too, the
/// first of the next bucket, so a pair's second position can be the next
/// pair's first: positions ascend, and two of them may be equal.
///
/// `next` is reduceBuckets()'s, and it stands at `origin + count`.
void reduceBucketsLocated(const double* values, long long count, long long bucket, long long origin,
                          std::vector<double>& out, std::vector<double>& positions,
                          double next = std::numeric_limits<double>::quiet_NaN());

/// The same, written straight into `out` and `positions`, for the reason
/// reduceBucketsInto() is: the pyramid folds slices of a buffer it has sized,
/// on several threads at once.
void reduceBucketsLocatedInto(const double* values, long long count, long long bucket,
                              long long origin, double* out, double* positions,
                              double next = std::numeric_limits<double>::quiet_NaN());

/// The same fold, written straight into `out`.
///
/// Exactly `2 * ceil(count / bucket)` doubles, and the caller has made room for
/// them. It is here because the pyramid folds into slices of a buffer it has
/// already sized -- one level's worth at a time, on several threads at once --
/// and appending to a vector per piece and copying it into place afterwards was
/// a second pass over every element of the line at every level of the ladder.
void reduceBucketsInto(const double* values, long long count, long long bucket, double* out,
                       double next = std::numeric_limits<double>::quiet_NaN());

/// Merge every `factor` buckets of an existing envelope into one, appending
/// `ceil(buckets / factor)` pairs to `out`.
///
/// `pairs` is a min/max envelope as reduceBuckets() writes one. The result
/// is **exactly** what reduceBuckets() would have produced from the original
/// elements at `factor` times the bucket -- not an approximation of it -- and
/// that is the claim the whole cache rests on, so it is worth writing down why.
///
/// An extreme of a union is an extreme of the extremes, so the values are
/// right. The *order* is right for a less obvious reason: every element of
/// bucket k precedes every element of bucket k+1, and each pair is already in
/// occurrence order, so the pair buffer is itself a sequence in occurrence
/// order. Folding it with a bucket of `2 * factor` therefore asks exactly the
/// question reduceBuckets() asks of the elements -- which is why this is one
/// line rather than a second implementation to keep in step.
///
/// The seams come up with the values, and this adds none. A coarse bucket's
/// seam is its last part's, already in that part's pair; every other part's
/// seam is the first element of the part after it, which the union holds
/// anyway. A seam joined here would be the next *pair's* first value -- the
/// earlier extreme of the next bucket, which is not where the line goes next.
/// So the pairs are folded plainly, never through reduceBuckets().
void coarsenEnvelope(const double* pairs, long long buckets, long long factor,
                     std::vector<double>& out);

/// The same merge, written straight into `out`. See reduceBucketsInto.
void coarsenEnvelopeInto(const double* pairs, long long buckets, long long factor, double* out);

/// The same merge, carrying where each extreme is: `pairAt` holds the element
/// of each value in `pairs`, and `outAt` receives the element of each value
/// written to `out`. The extreme of a union is copied up from one of its
/// parts, so its element is that part's -- the merge already finds which one,
/// and this keeps it rather than throwing it away.
void coarsenEnvelopeLocatedInto(const double* pairs, const double* pairAt, long long buckets,
                                long long factor, double* out, double* outAt);

// ---------------------------------------------------------------------------
// Which runs to hold, which to draw from, and which to read next
// ---------------------------------------------------------------------------
//
// The rest of this file is the policy over a set of runs, and it is here for
// the reason the reduction above is: there were two of it. DatasetPlot had
// detailFor/paneBuckets/detailBuckets/heldLevels/drawnLevel/levelServes/
// served/detailWanted/trimLevels, CustomPlot had closerFor/bucketBudget/
// closerBuckets/heldLevels/drawnLevel/closerSuffices/served/closerWanted/
// trimLevels, and the two were the same algorithms written out twice with the
// same nine constants copied between them. The headers said so in prose -- "the
// plot tab's numbers, for the plot tab's reasons" -- which is a comment where a
// shared symbol belongs, and it is why a change to the zoom had to be made
// twice or be wrong in one of the two tabs.
//
// Free functions over plain structs rather than a class the models own, on
// PlotProjection's argument: this is arithmetic, and arithmetic with no state
// of its own can be asserted with nothing open. The runs themselves stay where
// they were -- the *values* are keyed differently in the two models and are
// borrowed by the renderer on terms only their owner knows -- so what crosses
// this boundary is the windows and nothing else.

/// One run in hand, as the policy sees it.
struct HeldLevel
{
    PlotWindow window;

    /// Whether this run holds everything its owner would need to draw from it.
    ///
    /// A question about the lines rather than the window, which is why it is
    /// answered outside this file -- by RunLadder, for every host. The viewer's
    /// two plots once answered it differently: DatasetPlot holds one run for
    /// the whole drawn set, so a run read before a line was ticked back on is a
    /// run it cannot draw; CustomPlot holds a run per entry, where the only
    /// question is whether it came back at all. The ladder asks both.
    bool complete = false;
};

/// What the reader is looking at, in the line's own element positions.
struct LevelView
{
    /// Elements in the line the runs are runs of.
    long long length = 0;
    /// The visible range. Clamped to the data by the functions below, because a
    /// pane showing the end of a line shows some empty axis past it and a run
    /// reaching the last element covers everything there is to draw out there.
    double low = 0.0;
    double high = 0.0;
    /// Buckets the pane itself needs, which is a bucket per column.
    int paneBuckets = 0;
    /// ...and buckets the run the reader is *on* is read into, which is finer
    /// while the budget affords it. See DatasetPlot::detailBuckets.
    int detailBuckets = 0;
    /// Octaves read out ahead of the reader.
    int prefetchOctaves = 2;

    [[nodiscard]] bool usable() const { return length > 0 && paneBuckets > 0 && high > low; }
};

/// Where the reader is zooming, when they are zooming.
///
/// The pointer's position is the one thing the surface always knew and never
/// said: a wheel event carries where it happened, the axis arithmetic uses it
/// to decide what stays still under the pointer, and then only the resulting
/// range crossed into the model. So the runs read ahead of a zoom were centred
/// on the *view*, and a reader zooming into one corner of the pane walked off
/// them after a step or two and waited for the file each time.
struct PlotFocus
{
    /// Where the pointer is, in the line's own element positions.
    double position = 0.0;
    /// Whether the reader is zooming in. A factor above one is in.
    bool inward = true;
    /// Whether there is a focus at all. A pan, a resize or a keyboard step
    /// leaves this false, and everything below falls back to the view's own
    /// centre -- which is what it did before there was a focus to have.
    bool active = false;
};

/// Runs held at once, at most.
///
/// The run the pane is on, the ones read ahead of it in both directions, and
/// the ones the reader has already been through -- because a run is not thrown
/// away when the view leaves it, so zooming back along the way you came costs
/// nothing at all.
///
/// It was five, and five was not a judgement about zooming: it was what sixteen
/// megabytes could hold. A reader who zoomed in six octaves had evicted the way
/// back before they got there and paid for all of it again on the way out. The
/// real bound is memory, and memory is now gui::PlotBudget's to answer -- see
/// each plot's heldLevels(), which divides the share by what one run costs.
/// This is only the ceiling past which another octave is answering a question
/// nobody asks: sixteen of them spans more zoom than any dataset has.
inline constexpr int kHeldLevels = 16;

/// How many octaves in are read towards the focus before the reader asks.
///
/// Four, and it is nearly free: a run costs its span, and each octave in is
/// half the span of the one above it, so four of them together cost less than
/// the *single* octave out that kPrefetchOctaves already reads. That asymmetry
/// is the whole reason this number can be four and that one cannot.
inline constexpr int kFocusOctavesIn = 4;

// --- the numbers both plots work to ----------------------------------------
//
// One definition each, because there were two. Every one of these was written
// out twice with a comment beside the copy saying it had to match -- "the plot
// tab's numbers, for the plot tab's reasons" -- and a comment is not what keeps
// two numbers equal. A reader who puts /plotting/adc_10M on the Plot tab and
// the same slice in a custom tab is looking at one dataset, and the two
// pictures of it differing in any way they can see is a bug in whichever of
// them they are not looking at.

/// Columns assumed until the surface has measured itself. Two of these -- a
/// bucket answers with a low and a high -- is the two thousand points a line
/// used to be thinned to unconditionally.
inline constexpr int kDefaultColumns = 1024;

/// The most points a line is ever thinned to, however wide the pane.
///
/// Eight thousand buckets is a pane eight thousand *device* pixels across --
/// see PlotSurface.pushColumns, which measures in those rather than in logical
/// ones -- so it covers a maximised window on a 5K display and a 4K one at
/// double scaling. Past that there is nothing left to resolve for: a bucket
/// would be narrower than a pixel.
inline constexpr int kMaxPoints = 16384;

/// ...and the fewest, however many lines are sharing the budget. Below this a
/// line stops being a shape and starts being a sketch of one, and nothing is
/// saved that was worth the difference.
inline constexpr int kMinPoints = 256;

/// What the pane's width is rounded down to.
///
/// Down rather than up, and this is not arbitrary: the renderer summarises
/// again if it is handed more than two points per column, and it does so in
/// powers of two -- so a cap a hair above twice the pane costs *half* the
/// horizontal resolution rather than none of it. Staying under the pane keeps
/// the two in step, and a resize then re-reads once every sixty-four pixels
/// rather than once a pixel.
inline constexpr int kColumnQuantum = 64;

/// How long the view has to hold still before a closer look is read.
///
/// Long enough that a wheel spun through six octaves reads once rather than
/// six times, and short enough that it lands before a reader who has stopped to
/// look at something has finished looking at it. The picture does not wait for
/// it: what is already on screen keeps being drawn.
inline constexpr int kSettleMilliseconds = 150;

/// How long the pane has to hold still before it is re-thinned.
///
/// Longer than kSettleMilliseconds, because a window resize is a slower gesture
/// than a wheel spin and the cost at the end of it is higher: a zoom re-reads
/// one run of each line, a resize re-reads all of every one.
inline constexpr int kResizeMilliseconds = 200;

/// The pane width a plot reads against, and the one it has been asked for.
///
/// Both plots took the surface's width the same way -- rounded down to
/// kColumnQuantum, held until the drag that is changing it stops, taken at once
/// the first time because that is a measurement and not a gesture -- and each
/// carried its own copy of the three fields and the branches over them. This is
/// that arithmetic without the timer, which is the plot's: request() says what
/// to do with it and apply() is what the timer's end amounts to.
struct PaneColumns
{
    /// What the caller should do with its resize timer.
    enum class Step
    {
        Nothing, ///< the same width again: leave the timer as it is
        Cancel,  ///< dragged out and back inside one gesture: stop it
        Apply,   ///< the first measurement: stop it and apply now
        Wait,    ///< a gesture in progress: restart it, and apply when it fires
    };

    /// The width reads are made against.
    int applied = kDefaultColumns;
    /// The width the surface last asked for, rounded.
    int wanted = kDefaultColumns;
    /// Whether the surface has ever said how wide the pane is.
    bool measured = false;

    /// The surface's width, `columns` device pixels.
    Step request(int columns);
    /// Take the width asked for. False when it is the one already applied,
    /// which is not a change and costs no read.
    bool apply();
};

/// Where a reader is zooming, in the x the axis prints.
///
/// Kept in x rather than as a position, because everything that changes how a
/// position becomes an x -- a different start or step, a time base -- would
/// otherwise leave it pointing somewhere the reader never was. Each plot turns
/// it into a PlotFocus over its own lines.
struct ZoomFocus
{
    double x = 0.0;
    bool inward = true;
    bool active = false;

    /// A zoom by `factor` about `x`. A factor above one is in; anything not a
    /// finite positive factor at a finite x is no focus at all.
    void set(double atX, double factor);
    void clear() { active = false; }
};

/// How far out a run is read before the reader has asked for it.
///
/// The two directions of a zoom are not the same shape, and this is the one
/// that needs a read. Going *in* is free: a run costs its span, so the run the
/// reader is on is read an octave finer than the pane needs and the step down
/// lands on detail that came with it. Going *out* cannot be free that way,
/// because the next view is wider than the run in hand and no amount of
/// resolution inside it helps; what is needed is another run, twice as wide at
/// twice the bucket. That one costs twice the elements, which is why it is read
/// while the reader is looking rather than while they are waiting.
///
/// Two of them, so a double tap's worth of zooming out is already drawn. Each
/// costs one level of memory and its own span in reads; past two, the spans
/// double again and the whole-line summary is close enough to be the honest
/// answer. Compare kFocusOctavesIn, which can afford to be twice as deep
/// because it is going the cheap way.
inline constexpr int kPrefetchOctaves = 2;

/// The finest run in hand that covers what is on screen and can be drawn from,
/// or -1. Of two as fine, the one held last: the one the view as it is now
/// asked for.
///
/// The whole-line summary covers everything by construction and is what is
/// drawn when this finds nothing, which is why zooming past the runs held is a
/// correct picture immediately rather than half a line for a moment.
[[nodiscard]] int drawnLevel(std::span<const HeldLevel> held, const LevelView& view);

/// Whether some run in hand covers `low`..`high` at a bucket no coarser than
/// `bucket`, and can be drawn from.
///
/// The question the prefetch asks about an octave it is thinking of reading: a
/// run the reader zoomed *in* from is finer than the octave out of where they
/// are now and covers more of the line, so it answers for that octave and
/// reading it again would be a round trip spent on nothing.
[[nodiscard]] bool served(std::span<const HeldLevel> held, const LevelView& view, double low,
                          double high, long long bucket);

/// The run to read next: the one the pane is waiting for, then the octaves in
/// towards the focus, then the octaves out. Nothing when everything worth
/// holding is held.
[[nodiscard]] std::optional<PlotWindow> wantedLevel(std::span<const HeldLevel> held,
                                                    const LevelView& view, const PlotFocus& focus);

/// Which run to give up first when there are more than there is room for.
///
/// Octaves away from the bucket the pane is asking for, so the runs nearest the
/// reader are kept -- they are the ones about to be wanted, and the furthest
/// away are the ones the whole-line summary is closest to standing in for.
///
/// A focus changes that in one way, and it is the way the reader notices. Runs
/// finer than the one on screen are speculation about where the zoom was going;
/// once the pointer has moved somewhere they do not cover, they are speculation
/// about somewhere the reader is not, and they go before anything that is still
/// on the path. Coarser runs are not touched by this -- they are the way back
/// out, and the way back out is where the reader came from.
[[nodiscard]] std::size_t coldestLevel(std::span<const HeldLevel> held, const LevelView& view,
                                       const PlotFocus& focus);

// ---------------------------------------------------------------------------
// A logarithmic x axis: a bucket is still a column
// ---------------------------------------------------------------------------
//
// Everything above folds a line into buckets of equal *element* width, and on
// a linear axis that is the same thing as equal pixel width. On a logarithmic
// one it is not, and the difference is the whole of what went wrong there. A
// pane showing 1 to 1e6 gives each decade a sixth of its width, so the first
// decade -- nine elements of an index axis -- is a sixth of the pane and the
// last -- nine hundred thousand -- is another sixth. A bucket sized for the
// pane on average was about six hundred elements wide: the left half of the
// plot was one bucket, drawn as nothing at all where it started below the
// first drawable x, and as two or three straight strokes after that. Zooming
// never repaired it, because every run the zoom read was bucketed the same way
// and so was the renderer's own summary on top of it: whatever the reader
// looked at, the left of the pane was an order of magnitude coarser for every
// decade on screen.
//
// So on a logarithmic x axis a line is folded *per column*: one envelope for
// each pixel column's own run of elements, however many that is, out of the
// pyramid the line is already held in. It costs what a frame of the linear
// path costs -- a pyramid answers any run of elements from a handful of its
// buckets -- and it reads nothing.
//
// The columns are **aligned**, for the reason the linear buckets are (see
// PlotWindow): edges derived from the view would slide with every pixel of a
// pan, and the envelope each column selects would change under the pointer. So
// the edges are a fixed grid in the logarithm of x -- edge `k` sits at
// `2^(k / density)` -- and a pan moves which edges are on screen and nothing
// about what lies between them. The density is a power of two, so a zoom steps
// from one grid to the next an octave of density at a time.
//
// It applies to a window spanning at least an octave of x. Below that no
// column is more than twice as wide as another, the linear path's own margin
// covers the difference, and that path goes on reading below the pyramid's
// base where the fold cannot -- which is exactly where a reader zoomed that far
// in is.

/// The columns a line is folded at on a logarithmic x axis.
struct LogColumns
{
    /// Edges per octave of x. A power of two.
    long long density = 0;
    /// The first and last edge held, by index: edge `k` sits at
    /// `2^(k / density)`.
    long long first = 0;
    long long last = 0;

    [[nodiscard]] bool operator==(const LogColumns&) const = default;

    [[nodiscard]] double edge(long long k) const
    {
        return std::exp2(static_cast<double>(k) / static_cast<double>(density));
    }

    /// Whether the edges held reach from `low` to `high`, in x.
    [[nodiscard]] bool covers(double low, double high) const
    {
        return density > 0 && edge(first) <= low && edge(last) >= high;
    }
};

/// The columns a logarithmic x axis showing `low`..`high` across `columns`
/// pixel columns is folded at -- or nothing, when the window spans less than
/// an octave or is not a window on such an axis at all.
///
/// Between one and two edges per pixel column, and half a pane of margin either
/// side in the logarithm: a pan can go half a pane before it needs another
/// fold, and a zoom stays on this grid until the density it wants changes by
/// an octave. So at most four edges per column are ever folded.
[[nodiscard]] std::optional<LogColumns> logColumnsFor(double low, double high, int columns);

/// Whether `held` still serves `low`..`high`: the density the view wants and
/// a reach that covers it. What a model asks before it folds again.
[[nodiscard]] bool logColumnsServe(const LogColumns& held, double low, double high, int columns);

/// The grid a model's logarithmic fold was made on, and the axis it was made
/// against.
///
/// A fold is of one axis: every point's x was worked out from `start` and
/// `step` (and, on a custom tab, from which kind of axis it is), so moving the
/// axis is a fold that no longer says where anything is, and so is a pane that
/// now wants a different number of columns. Both plots kept these fields and
/// asked the same question of them; this is that question.
struct LogFoldGrid
{
    std::optional<LogColumns> columns;
    double start = 0.0;
    double step = 1.0;
    int buckets = 0;
    /// Which kind of x axis the fold was made against, for a model that has
    /// more than one way of turning a position into an x. Zero otherwise.
    int mode = 0;

    /// Whether this grid still serves a view of `low`..`high` over `buckets`
    /// columns, on an axis of `start`, `step` and `mode`.
    [[nodiscard]] bool serves(double atStart, double atStep, int atMode, int atBuckets, double low,
                              double high) const;
    /// Make this the grid for that view. `columns` is empty afterwards when
    /// the view has none -- under an octave, or not a window at all.
    void remake(double atStart, double atStep, int atMode, int atBuckets, double low, double high);
    void clear() { columns.reset(); }
};

/// The edges of `columns` as positions along a line whose position `p` sits at
/// `x = start + p * step`, ascending, into `out`.
///
/// The index and the stated range axes are both this map, and so is a custom
/// tab's line stretched over one of them with its step scaled. A negative step
/// draws the line right to left; the edges come out ascending all the same,
/// because a column is a run of positions whichever way the pane reads them.
void edgesAlong(const LogColumns& columns, double start, double step, std::vector<double>& out);

// ---------------------------------------------------------------------------
// One bar a column: the pane's device columns as a grid in x
// ---------------------------------------------------------------------------
//
// An envelope handed over as a stroke is a zigzag, up to a bucket's high and
// back down to the next one's low, and a zigzag a pixel wide does not fill what
// it zigzags over. Held against every sample of a noisy line stroked one by
// one, it left pale vertical slits through a band the data fills solid.
// FigureSettings::bars draws such a line as one bar per device column instead,
// from the smallest of the column to the largest.
//
// The seam is what makes that a picture of the same line and not of another.
// A column's extremes take in the stroke out of it (see the head of this file),
// so a bar holds the first element of the column after it, and that element is
// in the next bar too: two neighbours always share a value and always touch,
// and nothing has to join them. Folded without the seam, 240 of 899 neighbouring
// bars on a fast chirp did not touch.
//
// The grid is for bars what alignment is for buckets (see PlotWindow). Column
// `k` covers the same run of x whatever the reader is looking at, so a pan
// changes which columns are on screen, a whole device pixel at a time, and
// nothing about what is in them: the shape is the same numbers one place along,
// and only what a pan uncovers has to be folded. A y zoom folds nothing at all.
//
// It is not a grid of powers of two, which is where it parts from the buckets.
// A wheel notch is a factor of 1.25, so a column is rarely a power of two wide,
// and merging aligned buckets into columns makes columns of one bucket alternate
// with columns of two: on noise, bars 36% taller every other column at three
// samples a pixel and still 11% at ninety-six. So the width comes from the zoom,
// and extremesOver() answers a run of any width out of the pyramid already held.

/// The columns of a pane, as runs of x.
struct ColumnGrid
{
    /// Axis positions a column: x, or its logarithm on a logarithmic axis.
    double perColumn = 0.0;
    /// Added to `k * perColumn` before a logarithmic grid takes the power: a
    /// grid whose columns are a display grid's, inverse-mapped through a
    /// line's x factor and offset, is not aligned on a whole column of its
    /// own, and `first` is a whole number. Nought for every grid columnGridFor
    /// makes.
    double origin = 0.0;
    bool logarithmic = false;
    double base = 10.0;
    /// The grid's column at the pane's first device column.
    long long first = 0;
    /// Device columns the pane has.
    int count = 0;
    /// Whether a column finer than what is held is left as NaN, for a host
    /// that will stroke it, rather than refusing the whole line. An inner
    /// column with no element is empty either way. See LineSource::drawColumns.
    bool partial = false;

    /// The x where column `k` starts, and the one before it ends.
    [[nodiscard]] double edge(long long k) const;
    /// Which of this grid's columns, counted from `first`, an axis position
    /// is in. It may be outside them.
    [[nodiscard]] long long columnAt(double position) const
    {
        return static_cast<long long>(std::floor((position - origin) / perColumn)) - first;
    }
    /// Whether `other` is this grid moved along: the same columns, so what
    /// has been folded for one is true of the other.
    [[nodiscard]] bool sameColumns(const ColumnGrid& other) const
    {
        return perColumn == other.perColumn && origin == other.origin &&
               logarithmic == other.logarithmic && base == other.base && count == other.count &&
               partial == other.partial;
    }
    [[nodiscard]] bool operator==(const ColumnGrid&) const = default;
};

/// The grid of a pane of `columns` device columns showing `low`..`high`, or
/// nothing when that is no window on such an axis.
///
/// `columns` is the pane's width as measured, not rounded: it is what says how
/// wide a column is. The width of a column is rounded to twenty significant
/// bits, because a window's span is the difference of two doubles and comes out
/// a little different at each step of a pan, and two frames of one zoom have to
/// agree exactly for their columns to be the same columns. That moves a column
/// by less than a hundredth of a pixel across a pane of four thousand.
[[nodiscard]] std::optional<ColumnGrid> columnGridFor(double low, double high, bool logarithmic,
                                                      double base, double columns);

// ---------------------------------------------------------------------------
// Bars where a line fills its columns, a stroke where it is a line
// ---------------------------------------------------------------------------
//
// LineDrawing::Adaptive, and the ten-million chirp is why it exists: both other
// forms fail on that one line. Where it runs slowly a bar per column is a jagged
// staircase of what a stroke draws smooth; where a period is a few columns, bars
// are hard stripes of uneven length; and where it runs fast, a stroke's zigzag
// leaves slits in a band the data fills. So each column is asked which it is.
//
// **A column is a bar if it has a body in common with each neighbour.** Two
// dense neighbours with a body are bars whatever their heights: a dense
// oscillation fills one column and leaves the next shorter, and both belong to
// the same band. A short neighbour, or a column of at most one sample, still
// asks that neither towers over the other. Measured against every sample stroked, over
// the chirp, a noisy line, a clean one and a comb of spikes, the older pair of
// tests came out closer than either form alone: a mean difference of 3.69%
// against 4.78% for the stroke and 5.11% for bars. Asking instead how much of
// the taller neighbour is shared gives a noisy line a stroke wherever it runs
// steeply. Each half has a case it is for:
//
// - A random walk with a spike every 997 elements, at 1.6 columns a spike, has
//   columns as tall as can be beside columns a few pixels high. Drawn as bars
//   those are one-pixel stripes of full colour on black, and six times as many of
//   their pixels swing hard between two frames of a drag as a stroke's do. Height
//   alone would have kept them; the second half of the test does not.
// - A clean steep line has neighbours of about one height, which only touch. A
//   noisy one running as steeply has neighbours of about one height too, with the
//   noise in common. The first half tells them apart, in pixels, because a share
//   of the height cannot: it is small for both.
// - A level line with a little noise on it is all overlap, and is still a line:
//   what it has in common is under three strokes wide.
//
// Three things keep the answer from flickering, in the order they act.
//
// **Along the line, stretches have a minimum length.** A gap in a band too short
// to be anything is filled, which is what keeps a spike in the band: its column
// and its two neighbours fail the test, and are bars all the same. A burst of
// bars too short to be a band is dropped. Every border between the two forms is
// a visible change in the drawing, so they are not spent on a few columns. A gap
// is only filled at first between stretches at least as long as it is: at 1.2
// columns a spike, runs of two passing columns alternate with gaps of three, and
// filling those would make the stripes bars again. Whatever is left is then held
// to both limits, so no stretch of bars is shorter than `run` and no stroke
// between two of them narrower than `gap`, whatever the data does.
//
// **Across the pane's edge, nothing is decided by where the pane is.** A column's
// answer depends only on columns near it, over a reach ColumnRule::margin() says,
// and the columns folded reach that far past both edges. So a pan cannot change
// any column's answer, because the same columns are asked the same question; the
// pane's edge is not an edge of anything. Asked of the pane alone, a stretch
// running off the side would change as it was panned into view.
//
// **Over time, entering is harder than leaving.** A column keeps its answer until
// it is clearly the other (filledColumns), so a zoom that wobbles over a threshold
// does not flip it back and forth. What is remembered is that first answer and
// not the final one: the rules above then read the same input every frame, and a
// still view cannot creep.
//
// Where the two forms meet, the stroke ends *inside* the bar: its last point is
// an element of the bar's column, and a bar holds all of its column's elements,
// so the stroke reaches the bar at a value the bar has. Cutting the stroke at the
// column's edge would keep it out of the bar, and at a place that may be above or
// below it, which is a gap. That is the one place a line overlaps itself, by less
// than a column, and at part strength it shows as a slightly stronger dot.

/// What a column must have in common with each neighbour to start being a bar and
/// to go on being one, in widths of the stroke it would otherwise be. Under about
/// three a bar and a stroke are the same few pixels, and the stroke is the
/// smoother of the two.
inline constexpr double kBarEnterOverlap = 3.0;
inline constexpr double kBarLeaveOverlap = 2.0;

/// How tall the shorter of two neighbours must be, as a share of the taller, for
/// the same two. Two dense neighbours with a body at least `kBarRunPixels` tall
/// are bars without this test. See filledColumns.
inline constexpr double kBarEnterHeights = 0.5;
inline constexpr double kBarLeaveHeights = 0.35;

/// The shortest stretch of bars, and the widest gap in one that is left a gap,
/// in logical pixels.
inline constexpr double kBarRunPixels = 16.0;
inline constexpr double kBarGapPixels = 8.0;

/// A stretch's limits in the device columns of one pane.
struct ColumnRule
{
    int run = 16;
    int gap = 8;

    /// How far past a pane's edge a column's answer can reach. A stretch that
    /// touches the pane and is cut off this far away is longer than `run`
    /// either way, and a gap cut off that far away is wider than `gap`. A gap's
    /// answer also reads the stretches either side, and a gap left by a stretch
    /// that was dropped reads past that one too.
    [[nodiscard]] int margin() const { return 2 * run + 3 * gap + 2; }
};

[[nodiscard]] ColumnRule columnRuleFor(double pixelRatio);

/// What can be unusual about a column of a line. See filledColumns.
enum ColumnKind : unsigned char
{
    kColumnWhole = 0,
    /// It holds too little to draw and is NaN, which is not the same as nothing
    /// being there: the line goes on through it as a stroke.
    kColumnThin = 1,
    /// The line starts or ends inside it, so it holds what it holds and may be
    /// any height at all: a line ending two elements into a column ends on a bar
    /// of two elements.
    kColumnCut = 2,
};

/// Which columns pass the test, into `filled`, before any stretch is considered.
///
/// `tops` and `bottoms` are where each column's largest and smallest are, in
/// pixels down the pane, NaN for a column with nothing to draw; `strokeWidth`
/// is in the same pixels. `kinds` is each column's ColumnKind, or empty for none.
///
/// A neighbour with nothing drawn is no neighbour, so a band ending at a gap in
/// the data or at the end of the line is still a band; and neither is a column
/// that is cut, which takes the answer of the column beside it. Judged like any
/// other, the stub at the end of a line failed the column next to it, and left a
/// stroke one column long at the end of a solid band.
///
/// A thin neighbour is not the same as none. It shares nothing with what is
/// beside it. Under a sample a column every column has one, and asked as if they
/// were gaps, the columns left came out as fragments of bars.
///
/// `prior` is the answer each column last had, or empty: a column that had been
/// filled is held to the lower bars. Feeding `filled` back as `prior` over the
/// same columns gives the same answer: it cannot creep.
///
/// `samples` is how many elements each column holds, or empty. Two drawn
/// neighbours of more than one sample and a body at least `kBarRunPixels` tall
/// are filled whatever their heights: a dense oscillation whose columns jump
/// in height is a band. Overlap with those neighbours is still asked, so a
/// slow line whose columns only touch stays a stroke. A shorter column, or one
/// of at most one sample, keeps the height test, so a spike comb stays a
/// stroke.
void filledColumns(std::span<const double> tops, std::span<const double> bottoms,
                   std::span<const unsigned char> kinds, std::span<const unsigned char> prior,
                   double strokeWidth, std::vector<unsigned char>& filled,
                   std::span<const long long> samples = {});

/// `filled` as stretches, into `dense`: gaps of up to `rule.gap` columns between
/// two stretches at least as long as the gap filled, then stretches of under
/// `rule.run` columns dropped, then any gap of up to `rule.gap` left between two
/// that remain filled. A long dense band stays. The shortest length still drops
/// a short Adaptive island that only the height rule filled. A gap with a thin
/// column in it is not filled, because that column has no bar to fill it with
/// and the stroke would be left out of it.
void denseStretches(std::span<const unsigned char> filled, std::span<const unsigned char> kinds,
                    const ColumnRule& rule, std::vector<unsigned char>& dense);

/// What `from`'s columns answered, moved onto `to`'s, into `out`: each of `to`'s
/// columns takes the answer of the one at its middle. A column with no such
/// column has nothing to remember, and comes back zero, and so does every one
/// when the axes do not compare. What keeps a zoom's answers from starting afresh
/// at every notch, whose columns are all new ones in the same place.
void carriedColumns(const ColumnGrid& from, std::span<const unsigned char> answers,
                    const ColumnGrid& to, std::vector<unsigned char>& out);

} // namespace plotcore
