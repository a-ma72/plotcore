// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "Tags.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace plotcore {

namespace {

// Half the height of a tag's smallest letter: fine enough that two tags stand
// beside each other closely, and a pane is still a few ten thousand cells.
constexpr double kCell = 4.0;

// As many tags as a pane can be read with, and as many as are tried for them:
// a pane of ten thousand points costs what a few hundred do.
constexpr std::size_t kMostTags = 200;
constexpr int kMostTried = 600;

// How much of the pane the lanes at its top may take.
constexpr double kLanes = 1.0 / 3.0;

// How far a point's tag may stand from it, nearest first.
constexpr std::array<double, 4> kSteps{8.0, 22.0, 40.0, 64.0};

// The least from one place a tag is tried at to the next, which a host that
// measures its text at nothing would otherwise never get past.
constexpr double kLeastStep = 1.0;

// As many cells as a pane has either way: one wider than that many times kCell
// has larger ones, and is not read with a magnifying glass.
constexpr double kMostCells = 4096.0;

// The narrowest note worth writing after its label.
constexpr double kNote = 32.0;

double channel(double c)
{
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

// A tag's text as it is set, and how wide that makes it.
struct Set
{
    std::string label;
    std::string note;
    double labelWidth = 0.0;
    double width = 0.0;
};

Set set(const Tag& tag, const TagStyle& style, bool noted)
{
    const double room = std::max(0.0, tag.widest - 2.0 * style.pad);
    Set out;
    out.label = style.elided(tag.label, room);
    out.labelWidth = std::ceil(style.width(out.label));
    double inner = out.labelWidth;
    const double left = room - inner - style.pad;
    if (noted && !tag.note.empty() && left >= kNote) {
        out.note = style.elided(tag.note, left);
        inner += style.pad + std::ceil(style.width(out.note));
    }
    out.width = inner + 2.0 * style.pad;
    return out;
}

// The places a tag of this size is tried at, best first.
std::vector<PaneRect> places(const Tag& tag, const PaneRect& a, double w, double h, double gap)
{
    std::vector<PaneRect> out;
    const PaneRect& of = tag.of;
    const double right = of.x + of.width;
    const double bottom = of.y + of.height;
    switch (tag.place) {
    case Tag::Place::Top: {
        // Off the start of a stretch, or of a rule to its right; off the end,
        // which is to the left of a rule. Then a lane down.
        const double step = std::max(h + gap, kLeastStep);
        const int lanes = std::max(1, static_cast<int>(std::min(a.height * kLanes / step, 1e4)));
        for (int lane = 0; lane < lanes; ++lane) {
            const double y = a.y + gap + lane * step;
            out.push_back({of.x, y, w, h});
            out.push_back({right - w, y, w, h});
        }
        break;
    }
    case Tag::Place::Right: {
        // On a rule, or under it; inside a stretch, at its top or its bottom.
        const bool rule = of.height <= 0.0;
        const double first = rule ? of.y - h : of.y;
        const double second = rule ? of.y : bottom - h;
        const double step = std::max(w + gap, kLeastStep);
        for (double x = a.x + a.width - gap - w; x >= a.x + a.width / 3.0; x -= step) {
            out.push_back({x, first, w, h});
            out.push_back({x, second, w, h});
        }
        break;
    }
    case Tag::Place::Within:
        if (w + 2.0 * gap <= of.width && h + 2.0 * gap <= of.height) {
            out.push_back({of.x + gap, of.y + gap, w, h});
            out.push_back({right - gap - w, of.y + gap, w, h});
            out.push_back({of.x + gap, bottom - gap - h, w, h});
            out.push_back({right - gap - w, bottom - gap - h, w, h});
        }
        out.push_back({of.x, of.y - gap - h, w, h});
        out.push_back({of.x, bottom + gap, w, h});
        out.push_back({right + gap, of.y, w, h});
        out.push_back({of.x - gap - w, of.y, w, h});
        break;
    case Tag::Place::Around: {
        const double cx = of.x + of.width / 2.0;
        const double cy = of.y + of.height / 2.0;
        for (const double d : kSteps) {
            const double slant = d * 0.7;
            const double above = of.y - h;
            out.push_back({cx - w / 2.0, above - d, w, h});
            out.push_back({right + slant, above - slant, w, h});
            out.push_back({of.x - slant - w, above - slant, w, h});
            out.push_back({right + d, cy - h / 2.0, w, h});
            out.push_back({of.x - d - w, cy - h / 2.0, w, h});
            out.push_back({cx - w / 2.0, bottom + d, w, h});
            out.push_back({right + slant, bottom + slant, w, h});
            out.push_back({of.x - slant - w, bottom + slant, w, h});
        }
        break;
    }
    }
    return out;
}

// The best of `at` that is free. For a point that is the one clear of the
// lines, then the nearest, then the first asked for; for anything else, whose
// places are few and in order, the first.
std::optional<PaneRect> best(const Tag& tag, const std::vector<PaneRect>& at, const TagCells& cells)
{
    if (tag.place != Tag::Place::Around) {
        for (const TagCells::Taken by : {TagCells::Taken::Mark, TagCells::Taken::Tag}) {
            for (const PaneRect& box : at) {
                if (cells.free(box, by)) {
                    return box;
                }
            }
        }
        return std::nullopt;
    }
    constexpr std::size_t kSides = 8;
    std::optional<PaneRect> found;
    double least = 0.0;
    for (std::size_t i = 0; i < at.size(); ++i) {
        // Half a step for touching a line at all, so any other side of the
        // point is better; a tag wholly on one, three steps more.
        const double far = static_cast<double>(i / kSides) + static_cast<double>(i % kSides) * 0.05;
        if (found && far >= least) {
            break;
        }
        if (!cells.free(at[i], TagCells::Taken::Mark)) {
            continue;
        }
        const double on = cells.onLines(at[i]);
        const double cost = far + (on > 0.0 ? 0.5 + 3.0 * on : 0.0);
        if (!found || cost < least) {
            found = at[i];
            least = cost;
        }
    }
    return found;
}

void draw(const Tag& tag, const Set& set, const PaneRect& box, const TagStyle& style,
          std::vector<Mark>& out)
{
    if (tag.place == Tag::Place::Around && tag.leaderWidth > 0.0) {
        // From the edge of the mark towards it to the nearest of the tag.
        const double cx = tag.of.x + tag.of.width / 2.0;
        const double cy = tag.of.y + tag.of.height / 2.0;
        const double tx = std::clamp(cx, box.x, box.x + box.width);
        const double ty = std::clamp(cy, box.y, box.y + box.height);
        const double length = std::hypot(tx - cx, ty - cy);
        const double reach = std::max(tag.of.width, tag.of.height) / 2.0;
        if (length > reach) {
            Mark line;
            line.kind = Mark::Kind::Segment;
            line.layer = Mark::Layer::Data;
            line.clipped = true;
            line.from = {cx + (tx - cx) * reach / length, cy + (ty - cy) * reach / length};
            line.to = {tx, ty};
            line.stroke = tag.leader;
            line.width = tag.leaderWidth;
            out.push_back(line);
        }
    }
    Mark ground;
    ground.kind = Mark::Kind::Box;
    ground.layer = Mark::Layer::Data;
    ground.clipped = true;
    ground.from = {box.x, box.y};
    ground.to = {box.x + box.width, box.y + box.height};
    ground.fill = tag.ground;
    ground.radius = style.radius;
    out.push_back(ground);
    const auto write = [&](const std::string& text, double x, Rgba ink) {
        Mark mark;
        mark.kind = Mark::Kind::Text;
        mark.layer = Mark::Layer::Data;
        mark.clipped = true;
        mark.text.text = mark.text.base = text;
        mark.from = mark.text.at = {x, box.y + box.height / 2.0};
        mark.text.down = TextItem::Align::Middle;
        mark.text.role = TextRole::Note;
        mark.text.colour = ink;
        out.push_back(std::move(mark));
    };
    write(set.label, box.x + style.pad, tag.ink);
    if (!set.note.empty()) {
        Rgba quiet = tag.ink;
        quiet.alpha *= 0.8;
        write(set.note, box.x + 2.0 * style.pad + set.labelWidth, quiet);
    }
}

} // namespace

TagCells::TagCells(const PaneRect& area)
    : area_(area), cellX_(std::max(kCell, area.width / kMostCells)),
      cellY_(std::max(kCell, area.height / kMostCells)),
      across_(std::max(1, static_cast<int>(std::ceil(area.width / cellX_)))),
      down_(std::max(1, static_cast<int>(std::ceil(area.height / cellY_)))),
      cells_(static_cast<std::size_t>(across_) * static_cast<std::size_t>(down_), 0)
{}

TagCells::Range TagCells::range(const PaneRect& box) const
{
    const auto cell = [](double at, double size, int most) {
        return static_cast<int>(std::clamp(std::floor(at / size), -1.0, static_cast<double>(most)));
    };
    Range out;
    out.left = std::max(0, cell(box.x - area_.x, cellX_, across_));
    out.top = std::max(0, cell(box.y - area_.y, cellY_, down_));
    out.right = std::min(across_ - 1, cell(box.x + box.width - area_.x, cellX_, across_));
    out.bottom = std::min(down_ - 1, cell(box.y + box.height - area_.y, cellY_, down_));
    return out;
}

void TagCells::take(const PaneRect& box, Taken by)
{
    const Range r = range(box);
    for (int y = r.top; y <= r.bottom; ++y) {
        for (int x = r.left; x <= r.right; ++x) {
            cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(across_) +
                   static_cast<std::size_t>(x)] |= static_cast<unsigned char>(by);
        }
    }
}

void TagCells::line(Point from, Point to)
{
    if (!std::isfinite(from.x()) || !std::isfinite(from.y()) || !std::isfinite(to.x()) ||
        !std::isfinite(to.y())) {
        return;
    }
    // A stroke reaches past the pane by a little at the most, so its steps
    // are few; one that does not is not worth following.
    const double length = std::max(std::abs(to.x() - from.x()), std::abs(to.y() - from.y()));
    const int steps =
        static_cast<int>(std::min(4096.0, std::ceil(length / std::min(cellX_, cellY_))));
    for (int i = 0; i <= steps; ++i) {
        const double t = steps == 0 ? 0.0 : static_cast<double>(i) / steps;
        const double x = (from.x() + (to.x() - from.x()) * t - area_.x) / cellX_;
        const double y = (from.y() + (to.y() - from.y()) * t - area_.y) / cellY_;
        if (x >= 0.0 && y >= 0.0 && x < across_ && y < down_) {
            cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(across_) +
                   static_cast<std::size_t>(x)] |= static_cast<unsigned char>(Taken::Line);
        }
    }
}

bool TagCells::free(const PaneRect& box, Taken by) const
{
    if (!(box.x >= area_.x) || !(box.y >= area_.y) ||
        !(box.x + box.width <= area_.x + area_.width) ||
        !(box.y + box.height <= area_.y + area_.height)) {
        return false;
    }
    const int least = static_cast<int>(by);
    const Range r = range(box);
    for (int y = r.top; y <= r.bottom; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(across_);
        for (int x = r.left; x <= r.right; ++x) {
            if (cells_[row + static_cast<std::size_t>(x)] >= least) {
                return false;
            }
        }
    }
    return true;
}

double TagCells::onLines(const PaneRect& box) const
{
    const Range r = range(box);
    int on = 0;
    int all = 0;
    for (int y = r.top; y <= r.bottom; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(across_);
        for (int x = r.left; x <= r.right; ++x) {
            on += cells_[row + static_cast<std::size_t>(x)] & static_cast<int>(Taken::Line);
            ++all;
        }
    }
    return all > 0 ? static_cast<double>(on) / all : 0.0;
}

std::vector<PlacedTag> placeTags(std::span<const Tag> tags, const PaneRect& area, TagCells& cells,
                                 const TagStyle& style, std::vector<Mark>& out)
{
    std::vector<PlacedTag> placed;
    int tried = 0;
    const auto place = [&](const Tag& tag) {
        // The smallest tag there is, before anything is measured: where the
        // marks are dense that is all most of them cost.
        if (!best(tag, places(tag, area, style.height, style.height, style.gap), cells)) {
            return;
        }
        ++tried;
        for (const bool noted : {true, false}) {
            const Set text = set(tag, style, noted);
            if (noted && !tag.note.empty() && text.note.empty()) {
                continue; // no room for a note in the tag: the same as without
            }
            const std::optional<PaneRect> box =
                best(tag, places(tag, area, text.width, style.height, style.gap), cells);
            if (box) {
                cells.take(*box, TagCells::Taken::Tag);
                draw(tag, text, *box, style, out);
                placed.push_back({tag.id, *box});
                return;
            }
            if (tag.note.empty()) {
                return;
            }
        }
    };
    for (const bool points : {false, true}) {
        for (const Tag& tag : tags) {
            if (placed.size() >= kMostTags || tried >= kMostTried) {
                return placed;
            }
            if ((tag.place == Tag::Place::Around) == points) {
                place(tag);
            }
        }
    }
    return placed;
}

Rgba inkOn(Rgba ground)
{
    const double light = 0.2126 * channel(ground.red) + 0.7152 * channel(ground.green) +
                         0.0722 * channel(ground.blue);
    // Where black and white are read equally well.
    return light > 0.179 ? Rgba::of(0.0, 0.0, 0.0) : Rgba::of(1.0, 1.0, 1.0);
}

} // namespace plotcore
