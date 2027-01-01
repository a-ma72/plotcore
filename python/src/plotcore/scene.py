# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-License-Identifier: BSD-3-Clause

"""One frame of a figure, as plain Python and numpy.

Copied out of the C scene in one go, so nothing here refers to memory the
library owns: a Scene outlives the call that made it, and the figure it was
taken from, and can be handed to another thread.
"""

from __future__ import annotations

import ctypes
import enum
from dataclasses import dataclass, field
from typing import List, Optional, Tuple

import numpy as np

from . import _native

Colour = Tuple[float, float, float, float]


class TextRole(enum.IntEnum):
    """The faces text is set in; a host maps each to a font."""

    TICK = 0
    TICK_MINOR = 1
    TITLE = 2
    AXIS_NAME = 3
    LEGEND = 4
    #: What is said in passing: the legend's count of the lines it leaves out.
    NOTE = 5


class Align(enum.IntEnum):
    START = 0
    MIDDLE = 1
    END = 2


class MarkKind(enum.IntEnum):
    SEGMENT = 0
    BOX = 1
    CIRCLE = 2
    TEXT = 3
    MARKER = 4


class MarkerShape(enum.IntEnum):
    """What a point, or a line's sample, is drawn as, centred on it, `r` its
    radius and `e` its edge: a CIRCLE is a disc of r; a SQUARE has its sides
    along the axes and half side r * MARKER_SQUARE (the circle's area); a
    DIAMOND is that square turned 45 degrees; a PLUS is two bars e wide along
    the axes reaching r from the centre, and a CROSS the same turned, reaching
    (+-r, +-r). A circle, square or diamond not filled is a band e wide inside
    its outline; a cross and a plus are their bars either way."""

    CIRCLE = 0
    SQUARE = 1
    DIAMOND = 2
    CROSS = 3
    PLUS = 4


MARKER_SQUARE = 0.88622692545275801


class Layer(enum.IntEnum):
    """What a mark is part of, for a host that paints only some of it."""

    #: The rules across the pane, under the lines.
    GRID = 0
    #: The axes, their numbers and names, the title and the legend.
    FRAME = 1
    #: The crosshair and its reading, the band, and why the pane cannot draw.
    OVERLAY = 2
    #: What the host drew in the data's units: references and labels at
    #: points. A host whose axes are its own paints it with the overlay.
    DATA = 3


class LineKind(enum.IntEnum):
    """What a line is: elements along the figure's x, a scatter's points, a
    path's, drawn as a stroke in the order given -- which reaches a host as a
    line does, as runs -- a histogram's bins, an area and its edge, a band
    between two curves along a line's x, an area alone, or a map of values on
    a grid of nodes, an image."""

    LINE = 0
    POINTS = 1
    PATH = 2
    BINS = 3
    BAND = 4
    GRID = 5


#: The forms of a line a scene can carry; `Figure.scene(forms=...)` takes
#: them or-ed together. A host that paints no images leaves out FORM_IMAGE and
#: is handed every point of a scatter as a marker.
FORM_RUNS = 1
FORM_TRIANGLES = 2
FORM_STRIPS = 4
FORM_VALUES = 8
FORM_BARS = 16
FORM_IMAGE = 32
FORM_AREAS = 64
FORM_ALL = 127


@dataclass(frozen=True)
class Rect:
    x: float
    y: float
    width: float
    height: float


@dataclass(frozen=True)
class Chrome:
    """What everything that is not a line is drawn in."""

    ground: Colour
    ink: Colour
    rule_minor: Colour
    rule_major: Colour
    axis_rule: Colour
    cursor_ink: Colour


@dataclass
class Image:
    """A dense scatter as a picture of part of the pane: `pixels` is height by
    width by four bytes of premultiplied red, green, blue and alpha, the top
    row first, to be painted over `rect` in pane pixels."""

    pixels: np.ndarray
    rect: "Rect"


@dataclass
class ColourAxis:
    """The colour bar, while it is drawn: what it runs between, whether it is
    logarithmic, and where the bar is. `over` paints it."""

    low: float
    high: float
    log: bool
    bar: "Rect"


@dataclass
class YAxis:
    """One y axis a scene numbered: the common one (`line` -1) or a line's
    own, what it runs between, and where it stands, in pane pixels with y
    down."""

    line: int
    group: int
    low: float
    high: float
    rect: "Rect"


@dataclass
class Line:
    """One drawn line. Points are pane pixels with y down; `values` are the
    same points in the data's own units, for a host whose axes are its own.

    `bars` is the line as one bar a device column, when the setting `bars` is on
    and the line is dense enough, and it then has no runs, strips or triangles:
    two corners a bar, its top left and its bottom right, to fill antialiased in
    the line's colour. `bar_values` is the same corners in the data's units.

    A scatter (`kind` POINTS) has no runs, triangles or bars: its points are
    `markers`, each in its own colour where `marker_colours` has them (an N by
    4 array, not premultiplied) and painted in this order, or, when it is
    dense, an `image` of the pane. `marker_elements` says which point each
    marker is, and `marker_values` where, in the data's own units.

    A histogram (`kind` BINS) or a band (BAND) has an area, filled in `fill`
    under every line --
    a host paints every line's area before any line -- as `area`, triangles
    three points each, and as `rings`, closed polygons that do not repeat
    their first point, the same in the data's units as `ring_values`; its runs
    are the area's edge.

    A line coloured by its values has `shades`, the heights of the pane its
    `shade_colours` (an N by 4 array, not premultiplied) are at, rising: a y
    each, or an x where `shades_across`. It is painted in these in place of
    `colour` (`colours_at`), and its runs and bars are cut at every one.

    `casing` says it is the edge around the line after it, which it has the
    number of: painted as a line is, and not one to name.

    `stamp` is what this drawing of the line is at: a host that keeps the
    shapes of a line paints them again while this is what it was."""

    line: int
    colour: Colour
    width: float
    marker_radius: float
    runs: List[np.ndarray]
    values: List[np.ndarray]
    strips: List[np.ndarray]
    triangles: np.ndarray
    markers: np.ndarray
    bars: np.ndarray
    bar_values: np.ndarray
    y_low: float
    y_high: float
    y_log: bool
    own: bool
    numbered: bool
    kind: LineKind = LineKind.LINE
    marker_colours: np.ndarray = field(default_factory=lambda: np.zeros((0, 4)))
    marker_elements: np.ndarray = field(default_factory=lambda: np.zeros(0, dtype=np.int64))
    marker_values: np.ndarray = field(default_factory=lambda: np.zeros((0, 2)))
    image: Optional[Image] = None
    marker_shape: MarkerShape = MarkerShape.CIRCLE
    marker_filled: bool = True
    marker_edge: float = 1.0
    fill: Colour = (0.0, 0.0, 0.0, 0.0)
    area: np.ndarray = field(default_factory=lambda: np.zeros((0, 2)))
    rings: List[np.ndarray] = field(default_factory=list)
    ring_values: List[np.ndarray] = field(default_factory=list)
    shades: np.ndarray = field(default_factory=lambda: np.zeros(0))
    shade_colours: np.ndarray = field(default_factory=lambda: np.zeros((0, 4)))
    shades_across: bool = False
    casing: bool = False
    stamp: int = 0
    x_low: float = 0.0
    x_high: float = 0.0
    own_x: bool = False

    def colours_at(self, at: np.ndarray) -> np.ndarray:
        """What the line is painted in at these heights, or places across, of
        the pane: a row of four each."""
        at = np.asarray(at, dtype=np.float64)
        if not len(self.shades):
            return np.tile(np.asarray(self.colour, dtype=np.float64), (len(at), 1))
        return np.column_stack([np.interp(at, self.shades, self.shade_colours[:, channel])
                                for channel in range(4)])


@dataclass
class Mark:
    """One thing to paint, in pane pixels with y down, which a host translates
    into its own call and decides nothing about.

    A SEGMENT runs from (x0, y0) to (x1, y1) in `stroke` at `width`. A BOX
    runs from its top left (x0, y0) to its bottom right (x1, y1), filled with
    `fill` and edged in `stroke` at `width`, its corners rounded to `radius`
    and its edge in dashes when `dashed`, from `fill` at its top to `fill_to`
    at its bottom when that is not clear. A CIRCLE is about (x0, y0) at
    `radius`, edged inside its bounds. A MARKER is a marker `shape` about
    (x0, y0), `radius` its radius and `width` its edge, in `fill` where it is
    an area and in `stroke` where it is a band or bars. A TEXT is at (x0, y0): `base` in `role`'s face and `exponent`
    raised `rise` above it in TICK_MINOR's, `text` both in one string, turned
    `turn` degrees clockwise about that point and aligned in the turned frame.
    A clear fill is not painted, nor an edge of no width; a `clipped` mark is
    painted only inside the pane."""

    kind: MarkKind
    layer: Layer
    clipped: bool
    dashed: bool
    x0: float
    y0: float
    x1: float
    y1: float
    fill: Colour
    stroke: Colour
    width: float
    radius: float
    role: TextRole = TextRole.TICK
    across: Align = Align.START
    down: Align = Align.START
    colour: Colour = (0.0, 0.0, 0.0, 0.0)
    turn: float = 0.0
    rise: float = 0.0
    text: str = ""
    base: str = ""
    exponent: str = ""
    fill_to: Colour = (0.0, 0.0, 0.0, 0.0)
    shape: MarkerShape = MarkerShape.CIRCLE


@dataclass
class LegendEntry:
    line: int
    colour: Colour
    name: str
    swatch: Tuple[float, float, float, float]
    text_at: Tuple[float, float]
    kind: LineKind = LineKind.LINE
    marker: MarkerShape = MarkerShape.CIRCLE
    marker_filled: bool = True


@dataclass
class Reading:
    valid: bool = False
    line: int = -1
    x: float = 0.0
    y: float = 0.0
    px: float = 0.0
    py: float = 0.0
    x_text: str = ""
    y_text: str = ""
    #: Which element of its line it is, or -1 where the drawing does not say.
    element: int = -1
    #: What a scatter's point is coloured by, or NaN, and written as the colour
    #: bar writes it.
    value: float = float("nan")
    value_text: str = ""


@dataclass
class Scene:
    width: float
    height: float
    ground: Colour
    chrome: Chrome
    area: Rect
    view: Tuple[float, float, float, float]
    message: str
    #: The message in a few words.
    message_title: str
    #: Painted under the lines, in order: the grid.
    under: List[Mark] = field(default_factory=list)
    #: The lines, clipped to `area`.
    lines: List[Line] = field(default_factory=list)
    #: Painted over the lines, in order: everything else.
    over: List[Mark] = field(default_factory=list)
    #: Which line is which, and where its row was laid out; `over` paints it.
    legend: List[LegendEntry] = field(default_factory=list)
    legend_rect: Optional[Rect] = None
    reading: Reading = field(default_factory=Reading)
    band: Optional[Rect] = None
    #: The colour bar, while it is drawn.
    colour_axis: Optional[ColourAxis] = None
    #: The y axes the scene numbered: the common one while it is numbered,
    #: then each line's own, in the order they stand beside the pane.
    y_axes: List[YAxis] = field(default_factory=list)
    #: What the lines are at, and whether they were left out because they are
    #: the ones the caller said it kept (Figure.scene's `lines_held`).
    lines_generation: int = 0
    lines_left_out: bool = False

    @property
    def texts(self) -> List[Mark]:
        """The texts painted over the lines, in order."""
        return [mark for mark in self.over if mark.kind == MarkKind.TEXT]

    @property
    def rules(self) -> List[Mark]:
        """The grid's rules: everything painted under the lines."""
        return list(self.under)


def _colour(rgba: _native.Rgba) -> Colour:
    return (rgba.red, rgba.green, rgba.blue, rgba.alpha)


def _chrome(chrome: _native.Chrome) -> Chrome:
    return Chrome(_colour(chrome.ground), _colour(chrome.ink), _colour(chrome.rule_minor),
                  _colour(chrome.rule_major), _colour(chrome.axis_rule),
                  _colour(chrome.cursor_ink))


def _rect(rect: _native.Rect) -> Rect:
    return Rect(rect.x, rect.y, rect.width, rect.height)


def _text(raw: Optional[bytes]) -> str:
    return raw.decode("utf-8", "replace") if raw else ""


def _points(pointer, count: int) -> np.ndarray:
    if count <= 0 or not pointer:
        return np.zeros((0, 2))
    return np.ctypeslib.as_array(pointer, shape=(count * 2,)).reshape(count, 2).copy()


def _marks(handle, count: int, at) -> List[Mark]:
    raw = _native.Mark()
    out = []
    for index in range(count):
        at(handle, index, ctypes.byref(raw))
        kind = MarkKind(raw.kind)
        mark = Mark(
            kind=kind,
            layer=Layer(raw.layer),
            clipped=bool(raw.clipped),
            dashed=bool(raw.dashed),
            x0=raw.x0,
            y0=raw.y0,
            x1=raw.x1,
            y1=raw.y1,
            fill=_colour(raw.fill),
            stroke=_colour(raw.stroke),
            width=raw.width,
            radius=raw.radius,
            fill_to=_colour(raw.fill_to),
            shape=MarkerShape(raw.shape),
        )
        if kind == MarkKind.TEXT:
            mark.role = TextRole(raw.role)
            mark.across = Align(raw.across)
            mark.down = Align(raw.down)
            mark.colour = _colour(raw.colour)
            mark.turn = raw.turn
            mark.rise = raw.raise_
            mark.text = _text(raw.text)
            mark.base = _text(raw.base)
            mark.exponent = _text(raw.exponent)
        out.append(mark)
    return out


def copy_scene(handle) -> Scene:
    """Everything in the C scene `handle`, which the caller still frees."""
    lib = _native.lib
    width = ctypes.c_double()
    height = ctypes.c_double()
    lib.plotcore_scene_size(handle, ctypes.byref(width), ctypes.byref(height))
    x0, x1, y0, y1 = (ctypes.c_double() for _ in range(4))
    lib.plotcore_scene_view(handle, ctypes.byref(x0), ctypes.byref(x1), ctypes.byref(y0),
                            ctypes.byref(y1))
    scene = Scene(
        width=width.value,
        height=height.value,
        ground=_colour(lib.plotcore_scene_ground(handle)),
        chrome=_chrome(lib.plotcore_scene_chrome(handle)),
        area=_rect(lib.plotcore_scene_area(handle)),
        view=(x0.value, x1.value, y0.value, y1.value),
        message=_text(lib.plotcore_scene_message(handle)),
        message_title=_text(lib.plotcore_scene_message_title(handle)),
        lines_generation=int(lib.plotcore_scene_lines_generation(handle)),
        lines_left_out=bool(lib.plotcore_scene_lines_left_out(handle)),
    )
    info = _native.LineInfo()
    for index in range(lib.plotcore_scene_line_count(handle)):
        lib.plotcore_scene_line(handle, index, ctypes.byref(info))
        runs = []
        values = []
        strips = []
        for run in range(info.run_count):
            count = lib.plotcore_scene_line_run_length(handle, index, run)
            if count:
                runs.append(_points(lib.plotcore_scene_line_run(handle, index, run), count))
                pointer = lib.plotcore_scene_line_run_values(handle, index, run)
                if pointer:
                    values.append(_points(pointer, count))
            strip = lib.plotcore_scene_line_strip_length(handle, index, run)
            if strip:
                strips.append(_points(lib.plotcore_scene_line_strip(handle, index, run), strip))
        bars = lib.plotcore_scene_line_bar_count(handle, index)
        rings = []
        ring_values = []
        for ring in range(info.ring_count):
            count = lib.plotcore_scene_line_ring_length(handle, index, ring)
            pointer = lib.plotcore_scene_line_ring(handle, index, ring)
            if count and pointer:
                rings.append(_points(pointer, count))
            pointer = lib.plotcore_scene_line_ring_values(handle, index, ring)
            if count and pointer:
                ring_values.append(_points(pointer, count))
        markers = info.marker_count
        shades = lib.plotcore_scene_line_shade_count(handle, index)
        x_low, x_high = ctypes.c_double(), ctypes.c_double()
        own_x = bool(lib.plotcore_scene_line_x(handle, index, x_low, x_high))
        colours = lib.plotcore_scene_line_marker_colours(handle, index)
        elements = lib.plotcore_scene_line_marker_elements(handle, index)
        where = lib.plotcore_scene_line_marker_values(handle, index)
        image = None
        if info.image_width > 0 and info.image_height > 0:
            pixels = lib.plotcore_scene_line_image(handle, index)
            shape = (int(info.image_height), int(info.image_width), 4)
            image = Image(
                pixels=np.ctypeslib.as_array(pixels, shape=(shape[0] * shape[1] * 4,))
                .reshape(shape).copy(),
                rect=_rect(info.image_rect),
            )
        scene.lines.append(
            Line(
                line=info.line,
                colour=_colour(info.colour),
                width=info.width,
                marker_radius=info.marker_radius,
                runs=runs,
                values=values,
                strips=strips,
                triangles=_points(lib.plotcore_scene_line_triangles(handle, index),
                                  info.triangle_points),
                markers=_points(lib.plotcore_scene_line_markers(handle, index),
                                info.marker_count),
                bars=_points(lib.plotcore_scene_line_bars(handle, index), 2 * bars),
                bar_values=_points(lib.plotcore_scene_line_bar_values(handle, index), 2 * bars),
                x_low=x_low.value,
                x_high=x_high.value,
                own_x=own_x,
                y_low=info.y_low,
                y_high=info.y_high,
                y_log=bool(info.y_log),
                own=bool(info.own),
                numbered=bool(info.numbered),
                kind=LineKind(info.kind),
                marker_colours=(
                    np.ctypeslib.as_array(colours, shape=(markers * 4,)).reshape(markers, 4).copy()
                    if colours and markers > 0 else np.zeros((0, 4))
                ),
                marker_elements=(
                    np.ctypeslib.as_array(elements, shape=(markers,)).copy()
                    if elements and markers > 0 else np.zeros(0, dtype=np.int64)
                ),
                marker_values=_points(where, markers) if where else np.zeros((0, 2)),
                image=image,
                marker_shape=MarkerShape(info.marker_shape),
                marker_filled=bool(info.marker_filled),
                marker_edge=info.marker_edge,
                fill=_colour(info.fill),
                area=_points(lib.plotcore_scene_line_area(handle, index), info.area_points),
                rings=rings,
                ring_values=ring_values,
                shades=(
                    np.ctypeslib.as_array(lib.plotcore_scene_line_shades(handle, index),
                                          shape=(shades,)).copy()
                    if shades > 0 else np.zeros(0)
                ),
                shade_colours=(
                    np.ctypeslib.as_array(lib.plotcore_scene_line_shade_colours(handle, index),
                                          shape=(shades * 4,)).reshape(shades, 4).copy()
                    if shades > 0 else np.zeros((0, 4))
                ),
                shades_across=bool(lib.plotcore_scene_line_shades_across(handle, index)),
                casing=bool(lib.plotcore_scene_line_casing(handle, index)),
                stamp=int(lib.plotcore_scene_line_stamp(handle, index)),
            )
        )
    scene.under = _marks(handle, lib.plotcore_scene_under_count(handle), lib.plotcore_scene_under)
    scene.over = _marks(handle, lib.plotcore_scene_over_count(handle), lib.plotcore_scene_over)
    entry = _native.LegendEntry()
    for index in range(lib.plotcore_scene_legend_count(handle)):
        lib.plotcore_scene_legend(handle, index, ctypes.byref(entry))
        scene.legend.append(
            LegendEntry(
                line=entry.line,
                colour=_colour(entry.colour),
                name=_text(entry.name),
                swatch=(entry.x0, entry.y0, entry.x1, entry.y1),
                text_at=(entry.text_x, entry.text_y),
                kind=LineKind(entry.kind),
                marker=MarkerShape(entry.marker_shape),
                marker_filled=bool(entry.marker_filled),
            )
        )
    if scene.legend:
        scene.legend_rect = _rect(lib.plotcore_scene_legend_rect(handle))
    reading = lib.plotcore_scene_reading(handle)
    scene.reading = Reading(
        valid=bool(reading.valid),
        line=reading.line,
        x=reading.x,
        y=reading.y,
        px=reading.px,
        py=reading.py,
        x_text=_text(reading.x_text),
        y_text=_text(reading.y_text),
        element=int(reading.element),
        value=float(reading.value),
        value_text=_text(reading.value_text),
    )
    band = _native.Rect()
    if lib.plotcore_scene_band(handle, ctypes.byref(band)):
        scene.band = _rect(band)
    low = ctypes.c_double()
    high = ctypes.c_double()
    log = ctypes.c_int32()
    bar = _native.Rect()
    if lib.plotcore_scene_colour_axis(handle, ctypes.byref(low), ctypes.byref(high),
                                      ctypes.byref(log), ctypes.byref(bar)):
        scene.colour_axis = ColourAxis(low.value, high.value, bool(log.value), _rect(bar))
    for index in range(lib.plotcore_scene_y_axis_count(handle)):
        axis = _native.YAxis()
        if lib.plotcore_scene_y_axis(handle, index, ctypes.byref(axis)) == 0:
            scene.y_axes.append(YAxis(axis.line, axis.group, axis.low, axis.high,
                                      _rect(axis.box)))
    return scene
