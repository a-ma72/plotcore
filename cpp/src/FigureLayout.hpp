// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// The figure's own working, which Figure.hpp names and does not lay out: what
// Figure.cpp and FigureKinds.cpp both draw from, and nothing a host sees.

#include "Tags.hpp"
#include "plotcore/Figure.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace plotcore {

/// The colour axis's map: the ramp named, or viridis for a name that is not
/// one, its stops turned round when it is reversed.
[[nodiscard]] std::vector<Rgba> colourStops(const FigureSettings& settings);

/// The device pixels to a logical one that an image over `area` is made at:
/// `ratio`, or as many as keep it to an image that memory has room for, in a
/// figure larger than any screen.
[[nodiscard]] double imageRatio(const PaneRect& area, double ratio);

// --- a map's tiles -------------------------------------------------------------

/// Where a map's tiles meet along one axis.
struct GridEdges
{
    /// The node the first tile is round: on a logarithmic axis the first
    /// positive one, as a node at or below zero has no place there.
    std::size_t first = 0;
    /// One more than the tiles, ascending; none for no tile.
    std::vector<double> edges;
};

/// The edges of the tiles round `nodes`: half way between each node and the
/// next as the axis places them -- on a logarithmic axis, their geometric
/// mean -- and as far past an outer node as the half step beside it, or half
/// a unit (half a decade) for a node alone. What the figure draws, reads and
/// picks a map by, so that each sees the same tiles.
[[nodiscard]] GridEdges gridEdges(std::span<const double> nodes, bool logarithmic);

// --- one line's own y ---------------------------------------------------------

/// The window a line is drawn in, when it is not the common one: in the
/// values, and on which scale.
struct Figure::LineWindow
{
    bool own = false;
    /// Whether it is numbered beside the pane: a line asked onto an axis of
    /// its own, or stacked. A moved or scaled line is not -- see Figure.hpp.
    bool axis = false;
    double low = 0.0;
    double high = 1.0;
    bool logarithmic = false;
    bool fixed = false;
    /// The window the line's scale and shift are measured against, in the
    /// axis's positions: the common axis's whole, the line's own padded
    /// extent, or its band.
    double baseLow = 0.0;
    double baseHigh = 1.0;
    /// Whether the line is on an x axis of its own, and the window of that,
    /// which is on the figure's own scale of x.
    bool ownX = false;
    double xLow = 0.0;
    double xHigh = 1.0;
};

/// What a scene's lines leave behind for the rest of it: what the reading
/// picks from, the legend's rows before they are laid out, and the marks the
/// lines found places for -- as the last scene that drew its lines left them,
/// at its lines generation and in the forms it was asked for. The lines'
/// own buffers (`projected` points into the source's folds) stay what they
/// were while the lines generation does: nothing folds them again but a
/// change that moves it.
struct Figure::HeldLines
{
    std::uint64_t generation = 0;
    std::uint64_t viewStamp = 0;
    /// The pane and the common view the lines were drawn in. One line's
    /// setting can move either -- an axis of its own widens the gutter, a
    /// line that leaves the common axis changes what that one fits -- and
    /// then every line is drawn again, whatever its own stamp says.
    PaneRect area;
    std::array<double, 4> view{};
    SceneOptions geometry;
    std::vector<PlotLine> projected;
    std::vector<PlotAxis> axes;
    std::vector<LineWindow> windows;
    std::vector<LegendEntry> legend;
    std::vector<std::pair<Point, double>> selectionMarks;
    std::vector<int> inked;
    std::vector<Labelled> labelled;
    /// Where the lines run, while a tag asked.
    std::optional<TagCells> busy;
    /// One line's drawing, kept while that line, its settings and the view
    /// are what they were. Found by the line's id, which stays when others
    /// are added or removed.
    struct One
    {
        std::uint64_t id = 0;
        std::uint64_t dataGeneration = 0;
        std::uint64_t lineStamp = 0;
        PlotLine projected;
        PlotAxis axis;
        LineWindow window;
        /// The colour it was drawn in, which the lines around it decide too.
        Rgba colour;
        std::vector<DrawnLine> drawn;
        LegendEntry legend;
        std::optional<ColumnMemory> columns;
        TransformCopy transform;
    };
    std::vector<One> ones;
};

/// Everything the frame is laid out from.
struct Figure::Layout
{
    PaneRect area;
    TickSet leftTicks;
    TickSet footTicks;
    TickSet xTicks;
    TickSet yTicks;
    bool common = true;
    /// The same of x: whether any line is read against the common one.
    bool commonX = true;
    double tickHeight = 0.0;
    double minorHeight = 0.0;
    double nameHeight = 0.0;
    double titleHeight = 0.0;
    double sideWidth = 0.0;
    double commonWidth = 0.0;
    double footHeight = 0.0;
    /// Whether the side left of the pane and the foot are numbered, and what
    /// each is named: by what is common, what is flipped, and which axes
    /// the frame draws.
    bool leftNumbered = false;
    bool footNumbered = false;
    std::string leftName;
    std::string footName;

    /// The colour axis, while its bar is drawn: what it runs between, its
    /// numbers, and how wide the column right of the pane is that holds it.
    bool colourBar = false;
    double colourLow = 0.0;
    double colourHigh = 1.0;
    TickSet colourTicks;
    double colourWidest = 0.0;

    /// The lines on the common axis whose colours are shown beside it, from
    /// the pane outwards, and how much room that takes.
    std::vector<int> valueBars;
    double valueBarsWidth = 0.0;

    struct Side
    {
        int line = -1;
        int group = 0;
        int order = 0;
        /// Whether it is the line's x axis; what it runs between, on which
        /// scale, and whether it is written as a clock.
        bool ofX = false;
        Span window;
        bool logarithmic = false;
        double base = 10.0;
        bool clock = false;
        Rgba colour;
        std::string label;
        TickSet ticks;
        double at = 0.0;
        double extent = 0.0;
        double widest = 0.0;
        /// How wide what stands beside the pane is: a rule in the line's
        /// colour, or, of one coloured by its values, the bar of them.
        double rule = 0.0;
        bool bar = false;
    };
    std::vector<Side> sides;
};

} // namespace plotcore
