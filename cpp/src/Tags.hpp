// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// The labels of references that are set as tags, and where each finds room.
//
// A label written beside its rule is fine for a bound and a nominal value,
// and it is all a label was. Ten peaks of a spectrum are ten labels, and two
// peaks beside one another wrote theirs through each other, over the line they
// were about. A tag has a ground of its own, so it is read over anything, and
// a place that is looked for: the tags of rules and stretches along x stand in
// lanes at the top of the pane, those along y at its right edge, and a point's
// beside it with a line to it, wherever there is the most air.
//
// What finds no room is left out, and its mark stays: a tag over another is
// two that cannot be read, where a mark without one still says where it is,
// and the reader zooms in. Whoever is asked for first has the first choice, so
// a host puts what matters most first.
//
// Everything is measured on a grid of small cells rather than against the
// other tags: what is asked is only whether a box is free, and a pane of
// thousands of marks answers it in the time a pane of two does.

#include "plotcore/Figure.hpp"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace plotcore {

/// A label to be placed as a tag, in pane pixels.
struct Tag
{
    /// Where it is looked for a place.
    enum class Place
    {
        /// In lanes at the top of the pane, at either end of `of`.
        Top,
        /// At the right edge of the pane, on `of`'s upper or lower side.
        Right,
        /// In a corner of `of`, or beside it when it is the smaller.
        Within,
        /// Around `of`, with a line to it.
        Around,
    };

    int id = -1;
    std::string label;
    /// After the label and quieter; the first to be cut, and left out where
    /// there is room for the label only.
    std::string note;
    Place place = Place::Around;
    /// What it is the tag of, as much of it as the pane shows: a rule is a box
    /// of no width, or of no height.
    PaneRect of;
    Rgba ground;
    Rgba ink;
    /// The line from a point to its tag.
    Rgba leader;
    double leaderWidth = 1.0;
    /// How wide it may be.
    double widest = 0.0;
};

/// The pane in cells of a few pixels: what is taken, and where the lines run.
class TagCells
{
public:
    explicit TagCells(const PaneRect& area);

    enum class Taken : unsigned char
    {
        /// A line runs through it: a tag stands elsewhere if it can.
        Line = 1,
        /// A mark is on it, which only the tag of a rule may cover.
        Mark = 2,
        /// A tag or the legend is on it, which nothing may.
        Tag = 4,
    };

    void line(Point from, Point to);
    void take(const PaneRect& box, Taken by);
    /// Whether `box` lies in the pane and on nothing of `by` or above.
    [[nodiscard]] bool free(const PaneRect& box, Taken by) const;
    /// How much of `box` lies on lines, from 0 to 1.
    [[nodiscard]] double onLines(const PaneRect& box) const;

private:
    struct Range
    {
        int left = 0;
        int top = 0;
        int right = -1;
        int bottom = -1;
    };
    [[nodiscard]] Range range(const PaneRect& box) const;

    PaneRect area_;
    /// How wide and how tall a cell is, in pixels.
    double cellX_ = 0.0;
    double cellY_ = 0.0;
    int across_ = 0;
    int down_ = 0;
    std::vector<unsigned char> cells_;
};

/// How tags are set.
struct TagStyle
{
    double height = 0.0;
    double gap = 2.0;
    double pad = 6.0;
    double radius = 0.0;
    std::function<double(const std::string&)> width;
    std::function<std::string(const std::string&, double)> elided;
};

/// A tag where it found room.
struct PlacedTag
{
    int id = -1;
    PaneRect box;
};

/// Place `tags`, those of rules, stretches and boxes before those of points
/// and each in the order given, and append their marks to `out`.
std::vector<PlacedTag> placeTags(std::span<const Tag> tags, const PaneRect& area, TagCells& cells,
                                 const TagStyle& style, std::vector<Mark>& out);

/// Black or white, whichever is read on `ground`.
[[nodiscard]] Rgba inkOn(Rgba ground);

} // namespace plotcore
