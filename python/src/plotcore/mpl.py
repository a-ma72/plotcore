# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-License-Identifier: BSD-3-Clause

"""A figure drawn by matplotlib.

The axes are matplotlib's: its ticks, its logarithm, its fonts, with the limits
taken from the figure's view. The lines are not -- they are the folds plotcore
reduced each line to, handed over in the data's own units, so a spike one
sample wide is still there and a gap is still a gap. A line on an axis of its
own is drawn on a twin axis with that axis's window; one that is only moved or
scaled is drawn on a twin axis with no spine, for the reason the figure gives
it none.

The frame is matplotlib's, which is this host's one decision; what answers the
reader -- the crosshair and its reading, the band, why the pane cannot draw --
is the scene's overlay, painted as the scene lays it out. A scatter is drawn
from the points the figure kept, at their values: a collection of dots, each
in its colour, or -- when it is dense -- the figure's own image of the pane;
and its colour bar is matplotlib's, beside the axes, over the figure's map.

`draw()` paints once, for a picture. `View` keeps a matplotlib figure live: a
scroll, a drag and a band go through the plotcore figure's own gestures, so
matplotlib zooms the line rather than the pane of it that was last drawn.

    pip install plotcore[matplotlib]
"""

from __future__ import annotations

from typing import List, Optional, Tuple

import numpy as np

try:
    from matplotlib.cm import ScalarMappable
    from matplotlib.collections import LineCollection, PolyCollection
    from matplotlib.colors import LinearSegmentedColormap, LogNorm, Normalize
    from matplotlib.lines import Line2D
    from matplotlib.markers import MarkerStyle
    from matplotlib.patches import Patch, Rectangle
    from matplotlib.path import Path
    from matplotlib.ticker import MultipleLocator, NullLocator
except ImportError as error:  # pragma: no cover
    raise ImportError("plotcore.mpl needs matplotlib: pip install plotcore[matplotlib]") from error

from . import palette
from .figure import Button, Figure, Modifiers
from .scene import (
    FORM_AREAS,
    FORM_BARS,
    FORM_IMAGE,
    FORM_RUNS,
    FORM_VALUES,
    MARKER_SQUARE,
    Align,
    Layer,
    LineKind,
    MarkerShape,
    MarkKind,
    Scene,
    TextRole,
)

# What a scene is asked for here: values to draw at, the scatter's image, which
# is drawn as it is rather than as dots matplotlib would draw again, and a
# histogram's area as rings of values to fill.
_FORMS = FORM_RUNS | FORM_VALUES | FORM_BARS | FORM_IMAGE | FORM_AREAS

# How far apart the spines of axes of their own sit, in points.
_SPINE = 48

_CORNERS = {
    "top-left": "upper left",
    "top-right": "upper right",
    "bottom-left": "lower left",
    "bottom-right": "lower right",
}


def _joined(runs: List[np.ndarray]) -> Tuple[np.ndarray, np.ndarray]:
    """Every run of a line in one array, with a NaN between two runs so
    matplotlib does not stitch across a gap."""
    if not runs:
        return np.zeros(0), np.zeros(0)
    parts = []
    for i, run in enumerate(runs):
        if i:
            parts.append(np.array([[np.nan, np.nan]]))
        parts.append(run)
    joined = np.concatenate(parts)
    return joined[:, 0], joined[:, 1]


def _scale(axis_setter, logarithmic: bool, base: float, low: float, high: float) -> None:
    if logarithmic and low > 0.0 and high > low:
        axis_setter("log", base=base)
    else:
        axis_setter("linear")


def _paint(figure: Figure, scene: Scene, ax, extra: list) -> None:
    """Draw `scene` onto `ax`, adding any twin axes made to `extra`."""
    settings = figure.settings
    flipped = settings["flipped"]
    chrome = scene.chrome
    x0, x1, y0, y1 = scene.view
    x_log, y_log = settings["xLog"], settings["yLog"]
    x_base, y_base = settings["xLogBase"], settings["yLogBase"]

    pane = None if settings["paper"] else settings["paneColour"]
    ax.set_facecolor((pane or chrome.ground)[:3])
    ax.figure.set_facecolor(chrome.ground[:3])
    for spine in ax.spines.values():
        spine.set_color(chrome.axis_rule[:3])
    ax.tick_params(colors=chrome.ink[:3], which="both")

    # The common axes: x along the foot, or up the side when flipped.
    along, across = (ax.set_ylim, ax.set_xlim) if flipped else (ax.set_xlim, ax.set_ylim)
    along_scale, across_scale = ((ax.set_yscale, ax.set_xscale) if flipped
                                 else (ax.set_xscale, ax.set_yscale))
    along_scale("linear")
    across_scale("linear")
    along(x0, x1)
    across(y0, y1)
    _scale(along_scale, x_log, x_base, x0, x1)
    common = any(not line.own for line in scene.lines) or not scene.lines
    if common:
        _scale(across_scale, y_log, y_base, y0, y1)
    (ax.xaxis if flipped else ax.yaxis).set_visible(common)
    common_x = any(not line.own_x for line in scene.lines) or not scene.lines
    (ax.yaxis if flipped else ax.xaxis).set_visible(common_x)
    # An axis the frame leaves out keeps its grid and loses its numbers, its
    # ticks and its name: a bare frame leaves out both.
    full = settings["frame"] == "full"
    show_x, show_y = full and settings["xAxis"], full and settings["yAxis"]
    for shown, axis in ((show_x, ax.yaxis if flipped else ax.xaxis),
                        (show_y, ax.xaxis if flipped else ax.yaxis)):
        if axis is ax.xaxis:
            axis.set_tick_params(which="both", labelbottom=shown, bottom=shown)
        else:
            axis.set_tick_params(which="both", labelleft=shown, left=shown)

    grid = settings["grid"]
    ax.grid(False)
    if grid != "none":
        rule = dict(color=chrome.rule_major[:3], linewidth=0.8)
        ax.grid(True, which="both" if grid == "dense" else "major", **rule)
        if grid == "dense":
            ax.minorticks_on()
            ax.grid(True, which="minor", color=chrome.rule_minor[:3], linewidth=0.5)
        if grid == "custom":
            for step, axis in ((settings["gridStepX"], ax.yaxis if flipped else ax.xaxis),
                               (settings["gridStepY"], ax.xaxis if flipped else ax.yaxis)):
                if step > 0 and axis.get_scale() == "linear":
                    axis.set_major_locator(MultipleLocator(step))
    # An axis the host named: its ticks and its words, and nothing between.
    for name, axis in (("x", ax.yaxis if flipped else ax.xaxis),
                       ("y", ax.xaxis if flipped else ax.yaxis)):
        named = figure._ticks.get(name)
        if not named and name == "x" and settings["xClock"] and not x_log:
            # Written as a clock, at the steps a clock is read in.
            extent = scene.area.height if flipped else scene.area.width
            named = tuple(zip(*figure.ticks_between("x", x0, x1, extent)))
        if named:
            axis.set_ticks(named[0], named[1])
            axis.set_minor_locator(NullLocator())

    handles = []
    slots = {}
    names = {entry.line: entry.name for entry in scene.legend}
    entries = {entry.line: entry for entry in scene.legend}
    points = 72.0 / ax.figure.dpi
    area = scene.area
    edge = None
    for line in scene.lines:
        if line.casing:
            # The edge around the line that comes next, drawn on its axes.
            edge = line
            continue
        if line.kind == LineKind.GRID:
            # Its image, as a dense scatter's is painted; a map is never
            # anything else. It is the ground, under every area -- a
            # collection, at 1 -- and every line. Its swatch is the middle of
            # the colour axis's map.
            _points(scene, line, ax, area, points, flipped, zorder=0.9)
            if line.line in entries:
                stops = _ramp(figure)
                swatch = Patch(facecolor=stops[len(stops) // 2], edgecolor="none",
                               label=names[line.line])
                handles.append(swatch)
            continue
        if line.kind == LineKind.POINTS:
            target = _axes_of(figure, line, ax, extra, slots, flipped, y_base, x_base, x_log)
            _points(scene, line, ax if line.image is not None else target, area, points, flipped)
            if line.line in entries:
                # The swatch is the scatter's marker in the legend's colour --
                # ink where its points are coloured by value or their own --
                # which no collection of the points is.
                swatch = _scattered(ax, [], [], line, [entries[line.line].colour], points)
                swatch.set_label(names[line.line])
                handles.append(swatch)
            continue
        xs, ys = _joined(line.values)
        if flipped:
            xs, ys = ys, xs
        target = _axes_of(figure, line, ax, extra, slots, flipped, y_base, x_base, x_log)
        if line.ring_values and line.fill[3] > 0.0:
            # Under every line, as a collection is below matplotlib's lines;
            # each stretch one ring, so no seam shows between its bars.
            rings = [ring[:, ::-1] if flipped else ring for ring in line.ring_values]
            target.add_collection(
                PolyCollection(rings, facecolors=[line.fill[:3]], alpha=line.fill[3],
                               edgecolors="none"),
                autolim=False,
            )
        if edge is not None:
            ex, ey = _joined(edge.values)
            target.plot(*((ey, ex) if flipped else (ex, ey)), color=edge.colour[:3],
                        alpha=edge.colour[3], linewidth=edge.width, solid_capstyle="butt")
            _bars(target, edge, area, flipped)
            edge = None
        if len(line.shades):
            # A colour a height, which matplotlib has no stroke for: pieces so
            # short that each is as good as one colour.
            pieces, inks = _shaded(line, area)
            target.add_collection(
                LineCollection(pieces[:, :, ::-1] if flipped else pieces, colors=inks,
                               linewidths=line.width, capstyle="butt", zorder=2),
                autolim=False,
            )
            _bars(target, line, area, flipped)
            if len(line.markers):
                at = np.column_stack([(line.markers[:, 0] - area.x) / area.width,
                                      1.0 - (line.markers[:, 1] - area.y) / area.height])
                _scattered(target, at[:, 0], at[:, 1], line, line.marker_colours, points,
                           transform=target.transAxes, zorder=2)
            if line.line in names:
                middle = line.shade_colours[len(line.shades) // 2]
                handles.append(Line2D([], [], color=middle[:3], alpha=middle[3],
                                      linewidth=line.width, label=names[line.line]))
            continue
        marker, across, stroked = _marker(line.marker_shape, line.marker_filled,
                                          line.marker_radius, line.marker_edge)
        drawn, = target.plot(
            xs, ys, color=line.colour[:3], alpha=line.colour[3], linewidth=line.width,
            solid_capstyle="butt",
            # Marked where the scene marked it: the figure's setting, or the
            # line's own.
            marker=marker if len(line.markers) else None,
            markersize=1.5 * line.marker_radius * across / (2.0 * line.marker_radius),
            markerfacecolor="none" if stroked else line.colour[:3],
            markeredgewidth=line.marker_edge * points if stroked else 0.0,
        )
        _bars(target, line, area, flipped)
        if line.line in names:
            handle = drawn
            # The line is already cut into its dashes, which matplotlib's swatch
            # would draw whole: the swatch is a stand-in in the line's pattern.
            own = figure.line(line.line)
            if own.settings["dash"] != "solid" or own.has_dashes:
                handle = Line2D([], [], color=line.colour[:3], alpha=line.colour[3],
                                linewidth=line.width,
                                linestyle=":" if own.settings["dash"] == "dotted" else "--")
            if line.kind == LineKind.BINS:
                # A bar, as the scene's own swatch is: filled as the bars are,
                # edged as their outline is.
                handle = Patch(facecolor=line.fill, edgecolor=line.colour,
                               linewidth=line.width)
            elif line.kind == LineKind.BAND:
                # A piece of the band, filled as it is and edged by nothing.
                handle = Patch(facecolor=line.fill, edgecolor="none")
            handle.set_label(names[line.line])
            handles.append(handle)

    if settings["title"] and full:
        ax.set_title(settings["title"], color=chrome.ink[:3])
    x_label, y_label = settings["xLabel"], settings["yLabel"]
    (ax.set_ylabel if flipped else ax.set_xlabel)(x_label if show_x else "", color=chrome.ink[:3])
    if common:
        (ax.set_xlabel if flipped else ax.set_ylabel)(y_label if show_y else "",
                                                      color=chrome.ink[:3])
    if scene.colour_axis is not None and full:
        _colour_bar(figure, scene, ax, extra)
    if handles and settings["legend"]:
        legend = ax.legend(handles=handles, loc=_CORNERS.get(settings["legendCorner"], "best"),
                           facecolor=chrome.ground[:3], edgecolor=chrome.axis_rule[:3],
                           labelcolor=chrome.ink[:3])
        legend.set_zorder(10)
    _overlay(figure, scene, ax)


def _axes_of(figure: Figure, line, ax, extra: list, slots: dict, flipped: bool,
             y_base: float, x_base: float, x_log: bool):
    """The axes `line` is drawn on: `ax`, or for a line on an axis of its own a
    twin with that window, its spine as many places out as `slots` has of
    others on its side."""
    ink = line.colour[:3]

    def twinned(from_, upright: bool, low, high, log, base, numbered, name):
        # `upright` where the axis stands beside the pane and does not lie on it.
        twin = from_.twinx() if upright else from_.twiny()
        extra.append(twin)
        scale = twin.set_yscale if upright else twin.set_xscale
        scale("linear")
        (twin.set_ylim if upright else twin.set_xlim)(low, high)
        _scale(scale, log, base, low, high)
        side = "right" if upright else "top"
        spine, axis = twin.spines[side], twin.yaxis if upright else twin.xaxis
        spine.set_visible(numbered)
        axis.set_visible(numbered)
        if numbered:
            spine.set_position(("outward", _SPINE * slots.get(side, 0)))
            spine.set_color(ink)
            twin.tick_params(axis="y" if upright else "x", colors=ink)
            if name:
                (twin.set_ylabel if upright else twin.set_xlabel)(name, color=ink)
            slots[side] = slots.get(side, 0) + 1
        return twin

    target = ax
    if line.own:
        target = twinned(target, not flipped, line.y_low, line.y_high, line.y_log, y_base,
                         line.numbered, figure.line(line.line).settings["axisLabel"])
    if line.own_x:
        # Of that twin, whose own axis it goes on being drawn against.
        target = twinned(target, flipped, line.x_low, line.x_high, x_log, x_base,
                         figure.settings["frame"] == "full",
                         figure.line(line.line).settings["xAxisLabel"])
    return target


# How long a piece of a line is, in the figure's pixels, that is drawn in one
# colour where the line has a colour a height.
_PIECE = 3.0


def _heights(line, area, values: np.ndarray) -> np.ndarray:
    """Where the figure has these values of `line`: pixels down its pane, or
    across it where its colours are."""
    low, high = line.y_low, line.y_high
    if line.y_log and low > 0.0:
        low, high, values = np.log(low), np.log(high), np.log(values)
    part = (values - low) / (high - low)
    return (area.x + part * area.width if line.shades_across
            else area.y + (1.0 - part) * area.height)


def _split(line, area, ends: np.ndarray) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Each stretch between two values, an N by 2 array, in pieces of _PIECE:
    which it is a piece of, the two parts of the way it goes from and to, and
    its colour."""
    at = _heights(line, area, ends)
    count = np.maximum(np.ceil(np.abs(at[:, 1] - at[:, 0]) / _PIECE), 1.0)
    count = np.where(np.isfinite(count), count, 1.0).astype(np.int64)
    of = np.repeat(np.arange(len(ends)), count)
    step = np.arange(len(of)) - np.repeat(np.cumsum(count) - count, count)
    parts = np.column_stack([step, step + 1]) / count[of][:, None]
    middle = at[of, 0] + parts.mean(axis=1) * (at[of, 1] - at[of, 0])
    return of, parts, line.colours_at(middle)


def _between(line, ends: np.ndarray, of: np.ndarray, parts: np.ndarray) -> np.ndarray:
    """The values those parts of the way are at: evenly on the line's axis."""
    if line.y_log:
        ends = np.log(ends)
    ends = ends[of]
    values = ends[:, :1] + parts * (ends[:, 1:] - ends[:, :1])
    return np.exp(values) if line.y_log else values


def _shaded(line, area) -> Tuple[np.ndarray, np.ndarray]:
    """A line of a colour a height as pieces of one colour each, at its values."""
    runs = [np.stack([run[:-1], run[1:]], axis=1) for run in line.values if len(run) > 1]
    if not runs:
        return np.zeros((0, 2, 2)), np.zeros((0, 4))
    stretches = np.concatenate(runs)
    of, parts, inks = _split(line, area, stretches[:, :, 1])
    x = stretches[of, 0, 0][:, None] + parts * (stretches[of, 1, 0] - stretches[of, 0, 0])[:, None]
    return np.stack([x, _between(line, stretches[:, :, 1], of, parts)], axis=2), inks


def _bars(target, line, area, flipped: bool) -> None:
    """A line's bars, one a column of the figure's pane, at their values."""
    if not len(line.bar_values):
        return
    # Filled without antialiasing, because matplotlib's pixels are not
    # the figure's: the bars are a column of the figure's pane wide and
    # do not land on Agg's pixels, and two neighbours blended at their
    # shared edge would each leave it part covered.
    corners = line.bar_values.reshape(-1, 2, 2)
    x0, y0, x1, y1 = corners[:, 0, 0], corners[:, 0, 1], corners[:, 1, 0], corners[:, 1, 1]
    inks = {"facecolors": [line.colour[:3]], "alpha": line.colour[3]}
    if len(line.shades):
        ends = np.column_stack([y0, y1])
        of, parts, colours = _split(line, area, ends)
        x0, x1 = x0[of], x1[of]
        y0, y1 = _between(line, ends, of, parts).T
        inks = {"facecolors": colours}
    polygons = np.stack([np.column_stack([x0, y0]), np.column_stack([x1, y0]),
                         np.column_stack([x1, y1]), np.column_stack([x0, y1])], axis=1)
    target.add_collection(
        PolyCollection(polygons[:, :, ::-1] if flipped else polygons, edgecolors="none",
                       antialiaseds=False, **inks),
        autolim=False,
    )


def _marker(shape: MarkerShape, filled: bool, r: float, e: float):
    """A marker as matplotlib takes one: the style, how wide it is across in
    pixels, and whether it is stroked. matplotlib scales a path so that its
    farthest coordinate is half the size it is drawn at, so each shape is given
    as itself and drawn at twice its reach -- the geometry plotcore says
    (Markers.hpp), with a band or bars `e` wide inside the outline."""
    inset = 0.0 if filled else e / 2.0
    side = r * MARKER_SQUARE - inset
    if shape == MarkerShape.CIRCLE:
        return "o", 2.0 * (r - inset), not filled
    if shape == MarkerShape.SQUARE:
        corners = [(-side, -side), (side, -side), (side, side), (-side, side), (-side, -side)]
        return MarkerStyle(Path(corners, closed=True)), 2.0 * side, not filled
    if shape == MarkerShape.DIAMOND:
        d = side * np.sqrt(2.0)
        corners = [(0.0, -d), (d, 0.0), (0.0, d), (-d, 0.0), (0.0, -d)]
        return MarkerStyle(Path(corners, closed=True)), 2.0 * d, not filled
    bars = ([(-r, 0.0), (r, 0.0), (0.0, -r), (0.0, r)] if shape == MarkerShape.PLUS
            else [(-r, -r), (r, r), (-r, r), (r, -r)])
    codes = [Path.MOVETO, Path.LINETO, Path.MOVETO, Path.LINETO]
    return MarkerStyle(Path(bars, codes), capstyle="butt"), 2.0 * r, True


def _scattered(ax, xs, ys, line, colours, points: float, **more):
    """`xs`, `ys` as the scatter `line`'s markers, in `colours`."""
    marker, across, stroked = _marker(line.marker_shape, line.marker_filled, line.marker_radius,
                                      line.marker_edge)
    if stroked:
        return ax.scatter(xs, ys, s=(across * points) ** 2, marker=marker, facecolors="none",
                          edgecolors=colours, linewidths=line.marker_edge * points, **more)
    return ax.scatter(xs, ys, s=(across * points) ** 2, marker=marker, c=colours,
                      edgecolors="none", **more)


def _points(scene: Scene, line, ax, area, points: float, flipped: bool, zorder: float = 2):
    """A scatter onto `ax`: its image in the axes' own box, which is the pane, or
    its dots at their values, each in its colour -- the collection, for the
    legend, or None."""
    if line.image is not None and area.width > 0 and area.height > 0:
        # Premultiplied, and matplotlib wants it straight.
        rgba = line.image.pixels.astype(np.float64) / 255.0
        alpha = rgba[:, :, 3:4]
        rgba[:, :, :3] = np.divide(rgba[:, :, :3], alpha, out=np.zeros_like(rgba[:, :, :3]),
                                   where=alpha > 0)
        r = line.image.rect
        left = (r.x - area.x) / area.width
        right = (r.x + r.width - area.x) / area.width
        top = 1.0 - (r.y - area.y) / area.height
        bottom = 1.0 - (r.y + r.height - area.y) / area.height
        ax.imshow(np.clip(rgba, 0.0, 1.0), extent=(left, right, bottom, top),
                  transform=ax.transAxes, interpolation="nearest", aspect="auto", zorder=zorder)
        return None
    if not len(line.markers) or not len(line.marker_values):
        return None
    xs, ys = line.marker_values[:, 0], line.marker_values[:, 1]
    if flipped:
        xs, ys = ys, xs
    colours = line.marker_colours if len(line.marker_colours) else [line.colour]
    return _scattered(ax, xs, ys, line, colours, points, zorder=2)


def _ramp(figure: Figure) -> list:
    """The colours of the colour axis, from low to high unless it is reversed."""
    name = figure.settings["colourMap"]
    return figure.colour_stops or palette(name) or palette("viridis")


def _colour_bar(figure: Figure, scene: Scene, ax, extra: list) -> None:
    """The colour axis as matplotlib draws one, beside the axes: on an inset,
    so the axes keep the box that is the figure's pane."""
    settings = figure.settings
    stops = _ramp(figure)
    if settings["colourReversed"]:
        stops = list(reversed(stops))
    axis = scene.colour_axis
    norm = (LogNorm(axis.low, axis.high) if axis.log and axis.low > 0
            else Normalize(axis.low, axis.high))
    mappable = ScalarMappable(norm=norm, cmap=LinearSegmentedColormap.from_list(
        "plotcore", [s[:3] for s in stops]))
    bar = ax.inset_axes([1.02, 0.0, 0.03, 1.0])
    extra.append(bar)
    drawn = ax.figure.colorbar(mappable, cax=bar)
    ink = scene.chrome.ink[:3]
    drawn.ax.tick_params(colors=ink)
    drawn.outline.set_edgecolor(scene.chrome.axis_rule[:3])
    if settings["colourLabel"]:
        drawn.set_label(settings["colourLabel"], color=ink)


_ROLES = {
    TextRole.TICK: "tickPixels",
    TextRole.TICK_MINOR: "tickMinorPixels",
    TextRole.TITLE: "titlePixels",
    TextRole.AXIS_NAME: "axisNamePixels",
    TextRole.LEGEND: "legendPixels",
    TextRole.NOTE: "notePixels",
}
_ACROSS = {Align.START: "left", Align.MIDDLE: "center", Align.END: "right"}
_DOWN = {Align.START: "top", Align.MIDDLE: "center", Align.END: "bottom"}


def _overlay(figure: Figure, scene: Scene, ax) -> None:
    """Paint the scene's overlay onto `ax`, whose box is the scene's pane: a
    pane pixel is a share of the axes, and a size in pixels is one in points
    at the figure's dpi."""
    area = scene.area
    if area.width <= 0 or area.height <= 0:
        return
    style = figure.style
    points = 72.0 / ax.figure.dpi

    def at(x: float, y: float) -> Tuple[float, float]:
        return (x - area.x) / area.width, 1.0 - (y - area.y) / area.height

    def paint(mark, order: float) -> None:
        if mark.kind == MarkKind.SEGMENT:
            (ax0, ay0), (ax1, ay1) = at(mark.x0, mark.y0), at(mark.x1, mark.y1)
            ax.plot([ax0, ax1], [ay0, ay1], transform=ax.transAxes, color=mark.stroke[:3],
                    alpha=mark.stroke[3], linewidth=mark.width * points,
                    clip_on=mark.clipped, zorder=order)
        elif mark.kind == MarkKind.BOX:
            # Edged inside its bounds: the edge's line is half its width in.
            half = mark.width / 2.0
            (left, top), (right, bottom) = (at(mark.x0 + half, mark.y0 + half),
                                            at(mark.x1 - half, mark.y1 - half))
            ax.add_patch(Rectangle(
                (left, bottom), right - left, top - bottom, transform=ax.transAxes,
                facecolor=mark.fill if mark.fill[3] > 0 else "none",
                edgecolor=mark.stroke if mark.width > 0 else "none",
                linewidth=mark.width * points, linestyle="--" if mark.dashed else "-",
                clip_on=mark.clipped, zorder=order))
        elif mark.kind == MarkKind.CIRCLE:
            x, y = at(mark.x0, mark.y0)
            ax.plot([x], [y], "o", transform=ax.transAxes,
                    markerfacecolor=mark.fill if mark.fill[3] > 0 else "none",
                    markeredgecolor=mark.stroke, markeredgewidth=mark.width * points,
                    markersize=2.0 * mark.radius * points, clip_on=mark.clipped,
                    zorder=order)
        elif mark.kind == MarkKind.TEXT:
            x, y = at(mark.x0, mark.y0)
            ax.text(x, y, mark.text, transform=ax.transAxes, color=mark.colour[:3],
                    alpha=mark.colour[3], rotation=-mark.turn, rotation_mode="anchor",
                    ha=_ACROSS[mark.across], va=_DOWN[mark.down],
                    fontsize=style[_ROLES[mark.role]] * points, clip_on=mark.clipped,
                    zorder=order)

    # What the host drew in the data's units, under the lines (matplotlib's
    # are at 2) or over them and under the legend (at 5); then the overlay over
    # everything.
    for z, mark in enumerate(m for m in scene.under if m.layer == Layer.DATA):
        paint(mark, 1.5 + z * 1e-6)
    for z, mark in enumerate(m for m in scene.over if m.layer == Layer.DATA):
        paint(mark, 4 + z * 1e-6)
    for z, mark in enumerate(m for m in scene.over if m.layer == Layer.OVERLAY):
        paint(mark, 20 + z * 1e-3)


def _pixels_of(ax) -> Tuple[int, int]:
    """The axes' own box, in display pixels."""
    box = ax.get_window_extent()
    return max(1, int(round(box.width))), max(1, int(round(box.height)))


def draw(figure: Figure, ax=None, *, size: Optional[Tuple[int, int]] = None,
         images: bool = True):
    """Draw `figure` once onto the matplotlib axes `ax` (a new figure's when
    None) and return the axes. The lines are folded for `size` pixels, or for
    the axes' own size. With `images` off, a dense scatter is every dot it
    draws rather than its image: vector all the way, for a PDF that will be
    larger for it."""
    if ax is None:
        import matplotlib.pyplot as plt

        _, ax = plt.subplots()
    width, height = size if size is not None else _pixels_of(ax)
    figure.set_size(width, height)
    scene = figure.scene(forms=_FORMS if images else _FORMS & ~FORM_IMAGE)
    _paint(figure, scene, ax, [])
    return ax


class View:
    """A live matplotlib figure over a plotcore figure.

    Matplotlib's own navigation is off: a scroll, a drag and a band are the
    plotcore figure's gestures, mapped from the axes' box onto its pane."""

    def __init__(self, figure: Figure, mpl_figure=None):
        if mpl_figure is None:
            import matplotlib.pyplot as plt

            mpl_figure = plt.figure()
        self.figure = figure
        self.mpl = mpl_figure
        self.ax = mpl_figure.add_subplot(111)
        self.ax.set_navigate(False)
        self._extra: list = []
        self._scene: Optional[Scene] = None
        canvas = mpl_figure.canvas
        canvas.mpl_connect("scroll_event", self._scroll)
        canvas.mpl_connect("button_press_event", self._press)
        canvas.mpl_connect("motion_notify_event", self._motion)
        canvas.mpl_connect("button_release_event", self._release)
        canvas.mpl_connect("axes_leave_event", self._leave)
        canvas.mpl_connect("resize_event", lambda _event: self.redraw())

    # --- drawing ------------------------------------------------------------

    def redraw(self) -> None:
        for twin in self._extra:
            twin.remove()
        self._extra.clear()
        self.ax.cla()
        self.ax.set_navigate(False)
        self.mpl.canvas.draw_idle()
        width, height = _pixels_of(self.ax)
        # The figure's pane is laid out at the axes' size, so a pixel of a
        # gesture is a pixel of the line and a band's minimum is a band's.
        self.figure.set_size(width, height)
        self._scene = self.figure.scene(forms=_FORMS)
        _paint(self.figure, self._scene, self.ax, self._extra)
        self.mpl.canvas.draw_idle()

    # --- gestures ---------------------------------------------------------------

    def _pane(self, event) -> Optional[Tuple[float, float]]:
        """Where a matplotlib event falls on the figure's pane, or None when
        it is outside the axes."""
        if self._scene is None or event.x is None or event.y is None:
            return None
        # The figure may be drawn elsewhere too -- a Qt window over the same
        # one -- and a gesture is read against the pane it was laid out at.
        self.figure.set_size(*_pixels_of(self.ax))
        box = self.ax.get_window_extent()
        if not (box.width > 0.0 and box.height > 0.0):
            return None  # a window drawn up to nothing has no place in it
        across = (event.x - box.x0) / box.width
        down = (box.y1 - event.y) / box.height
        area = self._scene.area
        return area.x + across * area.width, area.y + down * area.height

    @staticmethod
    def _modifiers(event) -> Modifiers:
        held = getattr(event, "modifiers", None)
        words = set(held) if held else set((event.key or "").replace("+", " ").split())
        out = Modifiers.NONE
        if "shift" in words:
            out |= Modifiers.SHIFT
        if words & {"ctrl", "control"}:
            out |= Modifiers.CONTROL
        if "alt" in words:
            out |= Modifiers.ALT
        return out

    @staticmethod
    def _button(event) -> Optional[Button]:
        return {1: Button.LEFT, 2: Button.MIDDLE, 3: Button.RIGHT}.get(int(event.button or 0))

    def _scroll(self, event) -> None:
        at = self._pane(event)
        if at is None or not self.figure.takes_wheel(self._modifiers(event)):
            return
        self.figure.wheel(at[0], at[1], 120.0 * event.step, self._modifiers(event))
        self.redraw()

    def _press(self, event) -> None:
        at = self._pane(event)
        button = self._button(event)
        if at is None or button is None:
            return
        if event.dblclick:
            self.figure.double_click(at[0], at[1], button)
        else:
            self.figure.press(at[0], at[1], button, self._modifiers(event))
        self.redraw()

    def _motion(self, event) -> None:
        at = self._pane(event)
        if at is None:
            return
        self.figure.move(at[0], at[1], self._modifiers(event))
        self.redraw()

    def _release(self, event) -> None:
        at = self._pane(event)
        button = self._button(event)
        if at is None or button is None:
            return
        self.figure.release(at[0], at[1], button, self._modifiers(event))
        self.redraw()

    def _leave(self, _event) -> None:
        self.figure.leave()
        self.redraw()

    def show(self) -> None:
        import matplotlib.pyplot as plt

        self.redraw()
        plt.show()


__all__ = ["View", "draw"]
