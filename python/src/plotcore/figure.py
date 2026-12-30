# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""A whole plot, as a Python object.

A Figure is plotcore::Figure across the C interface: lines copied in, settings
named, gestures forwarded, a Scene out. Nothing here decides anything about the
picture -- that is what makes a figure drawn from Python the figure drawn from
C++ or Rust, and tests/test_golden.py holds the three to one digest.
"""

from __future__ import annotations

import ctypes
import enum
import itertools
import threading
from typing import Callable, Dict, Iterator, Optional, Sequence, Tuple

import numpy as np

from . import _native
from .scene import (
    FORM_ALL,
    FORM_AREAS,
    FORM_BARS,
    FORM_IMAGE,
    FORM_RUNS,
    Colour,
    LineKind,
    Scene,
    TextRole,
    copy_scene,
)

_lib = _native.lib


class Error(RuntimeError):
    """A call plotcore refused, with the status it gave and why."""

    def __init__(self, status: int, message: str):
        super().__init__(message or f"plotcore status {status}")
        self.status = status


class Button(enum.IntEnum):
    LEFT = 0
    MIDDLE = 1
    RIGHT = 2


class Modifiers(enum.IntFlag):
    NONE = 0
    SHIFT = 1
    CONTROL = 2
    ALT = 4


_APPETITES = {"low": 0, "medium": 1, "greedy": 2}


def _check(status: int) -> None:
    if status != 0:
        message = _lib.plotcore_last_error() or b""
        raise Error(status, message.decode("utf-8", "replace"))


def _copied(call) -> str:
    """A string the C side copies out: asked its length, then asked again."""
    length = ctypes.c_int64()
    _check(call(None, 0, ctypes.byref(length)))
    buffer = ctypes.create_string_buffer(length.value + 1)
    _check(call(buffer, length.value + 1, None))
    # A name another host wrote may be no UTF-8: a character of it is lost and
    # not the picture it is in.
    return buffer.value.decode("utf-8", "replace")


def _encode(text: Optional[str]) -> bytes:
    # A file's name can hold what no text does, and names a line all the same.
    return (text or "").encode("utf-8", "replace")


def _array(values) -> np.ndarray:
    return np.ascontiguousarray(np.asarray(values, dtype=np.float64).ravel())


def _pointer(array: np.ndarray):
    return array.ctypes.data_as(ctypes.POINTER(ctypes.c_double))


def _grid(x, y, values):
    """A map's nodes and its values, flat along x first, checked to fit."""
    xs, ys = _array(x), _array(y)
    grid = np.asarray(values, dtype=np.float64)
    if grid.ndim == 2 and grid.shape != (ys.size, xs.size):
        raise ValueError(f"a map of {xs.size} by {ys.size} nodes has values of shape "
                         f"({ys.size}, {xs.size}), not {grid.shape}")
    flat = np.ascontiguousarray(grid.ravel())
    if flat.size != xs.size * ys.size:
        raise ValueError("a map has a value a node")
    return xs, ys, flat


def _rgba(colour) -> _native.Rgba:
    parts = tuple(float(c) for c in colour)
    if len(parts) == 3:
        parts = parts + (1.0,)
    if len(parts) != 4:
        raise ValueError(f"a colour is three or four numbers from 0 to 1, not {colour!r}")
    return _native.Rgba(*parts)


def _is_colour(value) -> bool:
    return isinstance(value, (tuple, list)) and len(value) in (3, 4) and all(
        isinstance(c, (int, float)) and not isinstance(c, bool) for c in value
    )


# Readers live here, keyed by the token the C side holds as their context, and
# leave when the C side says it has let them go -- which is the only moment it
# is safe to, and the moment index bookkeeping in Python would get wrong.
_readers: Dict[int, Callable] = {}
_tokens = itertools.count(1)
_readers_lock = threading.Lock()


@_native.FREE_CONTEXT
def _release_reader(context):
    with _readers_lock:
        _readers.pop(context or 0, None)


@_native.READER
def _call_reader(context, first, count, out):
    with _readers_lock:
        reader = _readers.get(context or 0)
    if reader is None:
        return 0
    try:
        values = _array(reader(int(first), int(count)))
    except Exception:  # noqa: BLE001 -- an exception must not cross into C
        return 0
    if values.size != count:
        return 0
    ctypes.memmove(out, values.ctypes.data, int(count) * 8)
    return 1


class _Named:
    """Settings by name, as `figure.settings["xLog"] = True` -- the names a
    saved view writes; see plotcore.h for the list. A value's Python type says
    which kind of setting it is: a bool, a number, a string, or a colour as a
    tuple of three or four numbers from 0 to 1."""

    def __init__(self, figure: "Figure", line: Optional[int] = None):
        self._figure = figure
        self._line = line

    def __setitem__(self, name: str, value) -> None:
        handle = self._figure._handle
        key = _encode(name)
        line = self._line
        if isinstance(value, bool):
            _check(_lib.plotcore_set_bool(handle, key, int(value)) if line is None
                   else _lib.plotcore_set_line_bool(handle, line, key, int(value)))
        elif isinstance(value, (int, float)):
            _check(_lib.plotcore_set_number(handle, key, float(value)) if line is None
                   else _lib.plotcore_set_line_number(handle, line, key, float(value)))
        elif isinstance(value, str):
            _check(_lib.plotcore_set_text(handle, key, _encode(value)) if line is None
                   else _lib.plotcore_set_line_text(handle, line, key, _encode(value)))
        elif _is_colour(value) or (value is None and line is None):
            if line is not None:
                raise KeyError("a line's colour is Line.colour")
            # None is a colour cleared: colourMissing's faint ink, groundColour's
            # and paneColour's ground of the theme, the band's and the readout's
            # colours of it.
            colour = _native.Rgba(0.0, 0.0, 0.0, -1.0) if value is None else _rgba(value)
            _check(_lib.plotcore_set_colour(handle, key, colour))
        else:
            raise TypeError(f"{name}: a setting is a bool, a number, a string or a colour")

    def __getitem__(self, name: str):
        handle = self._figure._handle
        key = _encode(name)
        line = self._line
        flag = ctypes.c_int32()
        if (_lib.plotcore_get_bool(handle, key, ctypes.byref(flag)) if line is None
                else _lib.plotcore_get_line_bool(handle, line, key, ctypes.byref(flag))) == 0:
            return bool(flag.value)
        number = ctypes.c_double()
        if (_lib.plotcore_get_number(handle, key, ctypes.byref(number)) if line is None
                else _lib.plotcore_get_line_number(handle, line, key, ctypes.byref(number))) == 0:
            return number.value
        length = ctypes.c_int64()
        if (_lib.plotcore_get_text(handle, key, None, 0, ctypes.byref(length)) if line is None
                else _lib.plotcore_get_line_text(handle, line, key, None, 0,
                                                 ctypes.byref(length))) == 0:
            return _copied(
                (lambda b, c, n: _lib.plotcore_get_text(handle, key, b, c, n)) if line is None
                else (lambda b, c, n: _lib.plotcore_get_line_text(handle, line, key, b, c, n)))
        if line is None:
            colour = _native.Rgba()
            if _lib.plotcore_get_colour(handle, key, ctypes.byref(colour)) == 0:
                if colour.alpha < 0.0:
                    return None
                return (colour.red, colour.green, colour.blue, colour.alpha)
        raise KeyError(name)


class Reference:
    """Something drawn in the data's units that is no line -- a rule, a slope,
    a box, a text, a point -- as Figure.add_rule and the rest return it: no legend row,
    no picking, no reading, and no part of a view's state.

    Its settings are set by name, `rule["dash"] = "dashed"`: bools "inFit",
    "over", "markerFilled" and "tag", its label on a ground of its own at a
    place nothing else is on; numbers "x0", "y0", "x1", "y1", "slope",
    "width", "markerSize", "labelWidth" and "line", the line whose axes it is
    read on; texts "label", "note", "dash", "marker", "across" and "down";
    colours "colour" (None for the faint ink), "fill", and a tag's "ground"
    and "ink"."""

    def __init__(self, figure: "Figure", number: int):
        self._figure = figure
        self.id = number

    def __setitem__(self, name: str, value) -> None:
        handle = self._figure._handle
        key = _encode(name)
        if isinstance(value, bool):
            _check(_lib.plotcore_set_reference_bool(handle, self.id, key, int(value)))
        elif isinstance(value, (int, float)):
            _check(_lib.plotcore_set_reference_number(handle, self.id, key, float(value)))
        elif isinstance(value, str):
            _check(_lib.plotcore_set_reference_text(handle, self.id, key, _encode(value)))
        elif value is None or _is_colour(value):
            colour = _native.Rgba(0.0, 0.0, 0.0, -1.0) if value is None else _rgba(value)
            _check(_lib.plotcore_set_reference_colour(handle, self.id, key, colour))
        else:
            raise TypeError(f"{name}: a reference's setting is a bool, a number, a string "
                            "or a colour")

    def set(self, **settings) -> "Reference":
        """Several settings at once; returns the reference."""
        for name, value in settings.items():
            self[name] = value
        return self

    def remove(self) -> None:
        _check(_lib.plotcore_remove_reference(self._figure._handle, self.id))

    def __repr__(self) -> str:
        return f"Reference({self.id})"


class _Style:
    """The frame's measurements by name, as `figure.style["tickPixels"] = 12`."""

    def __init__(self, figure: "Figure"):
        self._figure = figure

    def __setitem__(self, name: str, value: float) -> None:
        _check(_lib.plotcore_set_style(self._figure._handle, _encode(name), float(value)))

    def __getitem__(self, name: str) -> float:
        number = ctypes.c_double()
        _check(_lib.plotcore_get_number(self._figure._handle, _encode(name), ctypes.byref(number)))
        return number.value


class Line:
    """One line of a figure, by index."""

    def __init__(self, figure: "Figure", index: int):
        self._figure = figure
        self.index = index
        self.settings = _Named(figure, index)

    @property
    def length(self) -> int:
        return int(_lib.plotcore_line_length(self._figure._handle, self.index))

    @property
    def base_bucket(self) -> int:
        """The finest bucket the line is held at; one is every element."""
        return int(_lib.plotcore_line_base_bucket(self._figure._handle, self.index))

    @property
    def extent(self) -> Tuple[float, float]:
        low = ctypes.c_double()
        high = ctypes.c_double()
        _check(_lib.plotcore_line_extent(self._figure._handle, self.index, ctypes.byref(low),
                                         ctypes.byref(high)))
        return (low.value, high.value)

    @property
    def name(self) -> str:
        return _copied(lambda buffer, capacity, length: _lib.plotcore_get_line_name(
            self._figure._handle, self.index, buffer, capacity, length))

    @property
    def ready(self) -> bool:
        """Whether a line streamed in has finished arriving."""
        return _lib.plotcore_line_ready(self._figure._handle, self.index) == 1

    @property
    def has_time(self) -> bool:
        return _lib.plotcore_line_has_time(self._figure._handle, self.index) == 1

    @property
    def has_dashes(self) -> bool:
        """Whether stretches of it are drawn dashed (Figure.set_line_dashed)."""
        return _lib.plotcore_line_has_dashes(self._figure._handle, self.index) == 1

    @property
    def kind(self) -> LineKind:
        """A line, a scatter's points, a path, bins, a band or a map."""
        return LineKind(_lib.plotcore_line_kind(self._figure._handle, self.index))

    @name.setter
    def name(self, value: str) -> None:
        _check(_lib.plotcore_set_line_name(self._figure._handle, self.index, _encode(value)))

    @property
    def colour(self) -> Optional[Colour]:
        """A colour of its own over whatever cycle is in force, or None."""
        has = ctypes.c_int32()
        colour = _native.Rgba()
        _check(_lib.plotcore_get_line_colour(self._figure._handle, self.index, ctypes.byref(has),
                                             ctypes.byref(colour)))
        return (colour.red, colour.green, colour.blue, colour.alpha) if has.value else None

    @colour.setter
    def colour(self, value: Optional[Sequence[float]]) -> None:
        if value is None:
            _check(_lib.plotcore_clear_line_colour(self._figure._handle, self.index))
        else:
            _check(_lib.plotcore_set_line_colour(self._figure._handle, self.index, _rgba(value)))

    @property
    def value_colours(self) -> List[Tuple[float, Colour]]:
        """The line coloured by what it is at: each a value and the colour it
        has there, mixed in a straight line up the pane from one to the next
        and the first's and the last's past them. The values rise; none draws
        it in one colour. The setting `valueBar` shows them beside the numbers
        of the line's axis, and `casingWidth` draws an edge around it, in
        `casing`."""
        handle = self._figure._handle
        count = int(_lib.plotcore_line_value_colours(handle, self.index, None, None, 0))
        values = (ctypes.c_double * count)()
        colours = (_native.Rgba * count)()
        _lib.plotcore_line_value_colours(handle, self.index, values, colours, count)
        return [(value, (c.red, c.green, c.blue, c.alpha)) for value, c in zip(values, colours)]

    @value_colours.setter
    def value_colours(self, stops: Optional[Sequence[Tuple[float, Sequence[float]]]]) -> None:
        stops = list(stops or [])
        values = (ctypes.c_double * len(stops))(*(float(value) for value, _ in stops))
        colours = (_native.Rgba * len(stops))(*(_rgba(colour) for _, colour in stops))
        _check(_lib.plotcore_set_line_value_colours(self._figure._handle, self.index, values,
                                                    colours, len(stops)))

    @property
    def casing(self) -> Colour:
        """What the edge around the line is drawn in, `casingWidth` wider to
        either side of it; clear until set."""
        colour = _native.Rgba()
        _check(_lib.plotcore_get_line_casing(self._figure._handle, self.index,
                                             ctypes.byref(colour)))
        return (colour.red, colour.green, colour.blue, colour.alpha)

    @casing.setter
    def casing(self, value: Optional[Sequence[float]]) -> None:
        colour = _native.Rgba(0.0, 0.0, 0.0, 0.0) if value is None else _rgba(value)
        _check(_lib.plotcore_set_line_casing(self._figure._handle, self.index, colour))

    def set_time(self, times) -> None:
        """A time base of the line's own, which beats the shared one; None for
        none."""
        self._figure.set_line_time(self.index, times)

    def set_reader(self, reader: Optional[Callable[[int, int], Sequence[float]]]) -> None:
        self._figure.set_line_reader(self.index, reader)

    def set_time_reader(self, count: int,
                        reader: Optional[Callable[[int, int], Sequence[float]]]) -> None:
        """A time base of the line's own, `count` elements read through
        `reader(first, count)` rather than handed over; see
        Figure.set_line_time_reader."""
        self._figure.set_line_time_reader(self.index, count, reader)

    @property
    def selection(self) -> np.ndarray:
        """A scatter's selected points, by element, ascending."""
        return self._figure.selection(self.index)

    @selection.setter
    def selection(self, elements) -> None:
        self._figure.set_selection(self.index, elements)


class Figure:
    """A plot: lines, settings, the view, the gestures, and a Scene out.

    Not thread-safe: one thread at a time, as with any widget.
    """

    def __init__(self) -> None:
        handle = _lib.plotcore_figure_new()
        if not handle:
            raise MemoryError("plotcore could not make a figure")
        self._handle = handle
        self._measure = None
        # The ticks the host named, by axis, for a host whose axes are its own.
        self._ticks = {}
        self.settings = _Named(self)
        self.style = _Style(self)

    def close(self) -> None:
        """Let the figure go now rather than when it is collected."""
        if self._handle:
            _lib.plotcore_figure_free(self._handle)
            self._handle = None

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:  # noqa: BLE001 -- the interpreter may be going
            pass

    def __enter__(self) -> "Figure":
        return self

    def __exit__(self, *_exc) -> None:
        self.close()

    # --- points -----------------------------------------------------------

    def add_points(self, x, y, name: str = "") -> int:
        """Copy points in as a scatter, an x and a y each; its index, among
        the lines it is numbered with. A point whose x or y is not finite is
        held and never drawn."""
        xs = _array(x)
        ys = _array(y)
        if xs.size != ys.size:
            raise ValueError("a point is an x and a y: the two must be as long")
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_points(self._handle, _pointer(xs), _pointer(ys), xs.size,
                                        _encode(name), ctypes.byref(index)))
        return index.value

    def add_path(self, x, y, name: str = "") -> int:
        """Copy points in as a path, an x and a y each, drawn as a stroke in
        the order given -- turning back and closing on itself as a contour
        does; NaN in either breaks it. Its index, among the lines. It is
        picked by its segments and read by its name."""
        xs = _array(x)
        ys = _array(y)
        if xs.size != ys.size:
            raise ValueError("a point is an x and a y: the two must be as long")
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_path(self._handle, _pointer(xs), _pointer(ys), xs.size,
                                      _encode(name), ctypes.byref(index)))
        return index.value

    def add_bins(self, edges, counts, name: str = "") -> int:
        """Copy a histogram in: a count a bin, between edges one more than
        the counts, finite and ascending; a NaN count draws nothing. Drawn as
        bars from zero, filled, with their outline, and read as a bin's edges
        and its count. Its index, among the lines."""
        es = _array(edges)
        cs = _array(counts)
        if cs.size and es.size != cs.size + 1:
            raise ValueError("bins have one more edge than counts")
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_bins(self._handle, _pointer(es), _pointer(cs), cs.size,
                                      _encode(name), ctypes.byref(index)))
        return index.value

    def add_band(self, low, high, name: str = "") -> int:
        """Copy a band in: the area between `low` and `high`, as long as each
        other, on the x a line has -- the index axis, the shared time base, or
        its own (set_line_time, set_line_index_axis). NaN in either breaks it.
        Drawn under every line, folded into the pane's columns, and read as
        the two curves at the pointer. Its index, among the lines."""
        lows = _array(low)
        highs = _array(high)
        if lows.size != highs.size:
            raise ValueError("a band's two curves must be as long")
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_band(self._handle, _pointer(lows), _pointer(highs), lows.size,
                                      _encode(name), ctypes.byref(index)))
        return index.value

    def add_envelope(self, lines: Sequence[int], name: str = "", mean: bool = False) -> int:
        """An envelope of `lines`: a band from the least to the greatest they
        have in each of the pane's columns -- the fold of their folds, exact at
        any zoom with nothing resampled, whatever x each is on -- and, with
        `mean` and every one of them held whole, a stroke through the mean of
        what each has there: a picture of the mean, not the mean of series
        resampled onto one axis. It holds nothing of its own, is a band to
        everything that asks, and is read as the two curves and the mean.
        Only lines may be members; a member removed leaves it. Its index,
        among the lines."""
        members = np.ascontiguousarray(np.asarray(lines, dtype=np.int32).ravel())
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_envelope(
            self._handle, members.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)), members.size,
            _encode(name), 1 if mean else 0, ctypes.byref(index)))
        return index.value

    def envelope_of(self, line: int) -> np.ndarray:
        """The lines an envelope is of, as they are numbered now; none for a
        line that is no envelope."""
        count = ctypes.c_int64()
        _check(_lib.plotcore_envelope_lines(self._handle, int(line), None, 0,
                                            ctypes.byref(count)))
        out = np.zeros(count.value, dtype=np.int32)
        if count.value:
            _check(_lib.plotcore_envelope_lines(
                self._handle, int(line), out.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
                count.value, None))
        return out

    @property
    def colour_stops(self) -> List[Colour]:
        """A ramp of the host's own for the colour axis, in place of the one the
        setting `colourMap` names: its colours, evenly apart along it. None
        gives it back to `colourMap`."""
        count = int(_lib.plotcore_colour_stops(self._handle, None, 0))
        colours = (_native.Rgba * count)()
        _lib.plotcore_colour_stops(self._handle, colours, count)
        return [(c.red, c.green, c.blue, c.alpha) for c in colours]

    @colour_stops.setter
    def colour_stops(self, stops: Optional[Sequence[Sequence[float]]]) -> None:
        stops = list(stops or [])
        colours = (_native.Rgba * len(stops))(*(_rgba(colour) for colour in stops))
        _check(_lib.plotcore_set_colour_stops(self._handle, colours, len(stops)))

    def add_grid(self, x, y, values, name: str = "") -> int:
        """Copy a map in: a value a node of the grid `x` by `y`, each axis's
        nodes finite and ascending, and `values` an array of shape
        (len(y), len(x)) -- a row a y, as an image is held -- or as flat,
        NaN for none. Drawn as an image of tiles round the nodes, coloured
        through the colour axis, and read as the value under the pointer.
        Its index, among the lines."""
        xs, ys, vs = _grid(x, y, values)
        index = ctypes.c_int32()
        _check(_lib.plotcore_add_grid(self._handle, _pointer(xs), xs.size, _pointer(ys), ys.size,
                                      _pointer(vs), _encode(name), ctypes.byref(index)))
        return index.value

    def set_grid(self, line: int, x, y, values) -> None:
        """The map `line` in place, other nodes and values -- as a finer map
        replaces a coarser one, in the same view. A mask that no longer fits
        is dropped."""
        xs, ys, vs = _grid(x, y, values)
        _check(_lib.plotcore_set_grid(self._handle, line, _pointer(xs), xs.size, _pointer(ys),
                                      ys.size, _pointer(vs)))

    def set_grid_mask(self, line: int, mask, colour=(0.5, 0.5, 0.5, 0.5),
                      hatch: bool = False) -> None:
        """Veil the tiles of the map `line` where `mask` is true, shaped as
        its values, in `colour` -- or hatch them in it -- as where a model
        extrapolates is veiled; None clears it."""
        if mask is None:
            _check(_lib.plotcore_set_grid_mask(self._handle, line, None, 0, _rgba(colour), 0))
            return
        array = np.ascontiguousarray(np.asarray(mask, dtype=bool).ravel(), dtype=np.uint8)
        _check(_lib.plotcore_set_grid_mask(
            self._handle, line, array.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)), array.size,
            _rgba(colour), int(bool(hatch))))

    def begin_points(self, count: int, name: str = "") -> int:
        """A scatter that arrives in pieces: append_points, then finish_line."""
        index = ctypes.c_int32()
        _check(_lib.plotcore_begin_points(self._handle, int(count), _encode(name),
                                          ctypes.byref(index)))
        return index.value

    def append_points(self, line: int, x, y) -> None:
        xs = _array(x)
        ys = _array(y)
        if xs.size != ys.size:
            raise ValueError("a point is an x and a y: the two must be as long")
        _check(_lib.plotcore_append_points(self._handle, int(line), _pointer(xs), _pointer(ys),
                                           xs.size))

    def set_point_values(self, line: int, values) -> None:
        """What each point is coloured by, through the colour axis; None
        clears them."""
        if values is None:
            _check(_lib.plotcore_set_point_values(self._handle, int(line), None, 0))
            return
        array = _array(values)
        _check(_lib.plotcore_set_point_values(self._handle, int(line), _pointer(array),
                                              array.size))

    def set_point_colours(self, line: int, colours) -> None:
        """Each point's own colour, which beats its value: an N by 3 or N by 4
        array, of bytes, or of numbers from 0 to 1; None clears them."""
        if colours is None:
            _check(_lib.plotcore_set_point_colours(self._handle, int(line), None, 0))
            return
        array = np.asarray(colours)
        if array.ndim != 2 or array.shape[1] not in (3, 4):
            raise ValueError("a colour a point: an N by 3 or N by 4 array")
        if array.dtype != np.uint8:
            array = np.clip(np.rint(np.asarray(array, dtype=np.float64) * 255.0), 0, 255)
        if array.shape[1] == 3:
            array = np.concatenate([array, np.full((array.shape[0], 1), 255)], axis=1)
        rgba = np.ascontiguousarray(array, dtype=np.uint8)
        _check(_lib.plotcore_set_point_colours(
            self._handle, int(line), rgba.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            rgba.shape[0]))

    def set_point_labels(self, line: int, labels) -> None:
        """A label a point, drawn beside it -- the point drawn on top labelled
        first, and a label that would overlap one drawn already left out. An
        empty label labels its point with nothing; None clears them."""
        if labels is None:
            _check(_lib.plotcore_set_point_labels(self._handle, int(line), None, 0))
            return
        words = [_encode(str(label)) for label in labels]
        said = (ctypes.c_char_p * max(1, len(words)))(*words)
        _check(_lib.plotcore_set_point_labels(self._handle, int(line), said, len(words)))

    def point_at(self, x: float, y: float, reach: float = 12.0,
                 points_only: bool = False) -> Optional[Tuple[int, int, float, float]]:
        """What is under (x, y): the scatter's point whose dot covers it, the
        last drawn of any, or else the point or sample nearest it within
        `reach` pixels -- as (line, element, x, y), or None."""
        picked = _native.Picked()
        if not _lib.plotcore_point_at(self._handle, float(x), float(y), float(reach),
                                      int(points_only), ctypes.byref(picked)):
            return None
        return (picked.line, picked.element, picked.x, picked.y)

    def selection(self, line: int) -> np.ndarray:
        """A scatter's selected points, by element, ascending."""
        count = ctypes.c_int64()
        _check(_lib.plotcore_get_selection(self._handle, int(line), None, 0, ctypes.byref(count)))
        out = np.zeros(count.value, dtype=np.int64)
        if count.value:
            _check(_lib.plotcore_get_selection(
                self._handle, int(line), out.ctypes.data_as(ctypes.POINTER(ctypes.c_int64)),
                count.value, None))
        return out

    def points_in(self, x0: float, y0: float, x1: float, y1: float) -> np.ndarray:
        """The points of every scatter in the box between two pane pixels, as
        drawn now: an (n, 2) array of line and element, by line and each
        line's ascending. What a band with Shift would select."""
        count = ctypes.c_int64()
        box = (float(x0), float(y0), float(x1), float(y1))
        _check(_lib.plotcore_points_in(self._handle, *box, None, None, 0, ctypes.byref(count)))
        lines = np.zeros(count.value, dtype=np.int32)
        elements = np.zeros(count.value, dtype=np.int64)
        if count.value:
            _check(_lib.plotcore_points_in(
                self._handle, *box, lines.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
                elements.ctypes.data_as(ctypes.POINTER(ctypes.c_int64)), count.value, None))
        return np.column_stack([lines.astype(np.int64), elements])

    def set_selection(self, line: int, elements) -> None:
        chosen = np.ascontiguousarray(np.asarray(elements, dtype=np.int64).ravel())
        _check(_lib.plotcore_set_selection(
            self._handle, int(line), chosen.ctypes.data_as(ctypes.POINTER(ctypes.c_int64)),
            chosen.size))

    def clear_selection(self) -> None:
        _check(_lib.plotcore_clear_selection(self._handle))

    @property
    def selection_version(self) -> int:
        """Counts every change of any selection: compare it to know whether to
        ask again."""
        return int(_lib.plotcore_selection_version(self._handle))

    # --- lines ------------------------------------------------------------

    def add_line(self, values, name: str = "") -> int:
        """Copy `values` in as a line; its index."""
        array = _array(values)
        line = ctypes.c_int32()
        _check(_lib.plotcore_add_line(self._handle, _pointer(array), array.size, _encode(name),
                                      ctypes.byref(line)))
        return line.value

    def begin_line(self, count: int, name: str = "") -> int:
        """A line that arrives in pieces: `count` elements, appended in order
        and then finished. Not drawn until it is, unless the setting
        `drawArriving` is on: then what has been appended is drawn, on an x
        axis of the whole line."""
        line = ctypes.c_int32()
        _check(_lib.plotcore_begin_line(self._handle, int(count), _encode(name),
                                        ctypes.byref(line)))
        return line.value

    def append_line(self, line: int, values) -> None:
        array = _array(values)
        _check(_lib.plotcore_append_line(self._handle, line, _pointer(array), array.size))

    def finish_line(self, line: int) -> None:
        _check(_lib.plotcore_finish_line(self._handle, line))

    def reserve_line(self, name: str = "") -> int:
        """A line's place before its length is known: its number, and with it
        its settings and colour, held while the lines around it arrive. Not
        drawn until `begin_reserved_line` gives it its length."""
        line = ctypes.c_int32()
        _check(_lib.plotcore_reserve_line(self._handle, _encode(name), ctypes.byref(line)))
        return line.value

    def begin_reserved_line(self, line: int, count: int) -> None:
        """Begin the reserved line `line` at `count` elements, as `begin_line`
        would."""
        _check(_lib.plotcore_begin_reserved_line(self._handle, line, int(count)))

    def set_line_reader(self, line: int,
                        reader: Optional[Callable[[int, int], Sequence[float]]]) -> None:
        """Where a closer look finer than the line is held at reads from:
        `reader(first, count)` returns that many values, or raises. It may ask
        this figure and not change it: that raises an Error."""
        if reader is None:
            _check(_lib.plotcore_set_line_reader(self._handle, line, _native.READER(),
                                                 None, _native.FREE_CONTEXT()))
            return
        with _readers_lock:
            token = next(_tokens)
            _readers[token] = reader
        try:
            _check(_lib.plotcore_set_line_reader(self._handle, line, _call_reader, token,
                                                 _release_reader))
        except Error:
            with _readers_lock:
                _readers.pop(token, None)
            raise

    def set_line_time_reader(self, line: int, count: int,
                             reader: Optional[Callable[[int, int], Sequence[float]]]) -> None:
        """A line's own time base of `count` elements, read through
        `reader(first, count)` -- which returns that many values, or raises --
        rather than handed over, so that neither side holds it whole on the
        way in. It is read once, in pieces, during this call, and held in
        stretches while they fit in half the line's share of the budget; past
        that as every stride-th element, the reader kept to read the elements
        between, those under the run drawn. A reader that fails raises, and
        leaves the line as it was. None, or a count of 0, is no time of its
        own."""
        if reader is None or count == 0:
            _check(_lib.plotcore_set_line_time_reader(self._handle, line, 0, _native.READER(),
                                                      None, _native.FREE_CONTEXT()))
            return
        with _readers_lock:
            token = next(_tokens)
            _readers[token] = reader
        try:
            _check(_lib.plotcore_set_line_time_reader(self._handle, line, int(count),
                                                      _call_reader, token, _release_reader))
        except Error:
            with _readers_lock:
                _readers.pop(token, None)
            raise

    def remove_line(self, line: int) -> None:
        _check(_lib.plotcore_remove_line(self._handle, line))

    def clear(self) -> None:
        _check(_lib.plotcore_clear(self._handle))

    def __len__(self) -> int:
        return int(_lib.plotcore_line_count(self._handle))

    def line(self, index: int) -> Line:
        if not 0 <= index < len(self):
            raise IndexError(f"no line {index}")
        return Line(self, index)

    def lines(self) -> Iterator[Line]:
        return (Line(self, i) for i in range(len(self)))

    # --- x ------------------------------------------------------------------

    def set_index_axis(self, start: float, step: float) -> None:
        """The x of element i of a line with no time: start + i * step."""
        _check(_lib.plotcore_set_index_axis(self._handle, float(start), float(step)))

    def set_time(self, times) -> None:
        """A time base every line without its own is drawn against; None for
        none."""
        if times is None:
            _check(_lib.plotcore_set_time(self._handle, None, 0))
            return
        array = _array(times)
        _check(_lib.plotcore_set_time(self._handle, _pointer(array), array.size))

    def set_line_time(self, line: int, times) -> None:
        if times is None:
            _check(_lib.plotcore_set_line_time(self._handle, line, None, 0))
            return
        array = _array(times)
        _check(_lib.plotcore_set_line_time(self._handle, line, _pointer(array), array.size))

    def set_line_transform(self, line: int, x_factor: float, x_offset: float, y_factor: float,
                           y_offset: float) -> None:
        """Drawn x = x * x_factor + x_offset, drawn y = y * y_factor + y_offset.
        The axis window stays. x_factor of 0 is refused."""
        _check(_lib.plotcore_set_line_transform(self._handle, line, float(x_factor),
                                                float(x_offset), float(y_factor), float(y_offset)))

    def set_line_index_axis(self, line: int, start: float, step: float) -> None:
        """A line's own index axis, x = start + i * step, which beats the
        shared time base and index axis and costs nothing. A line's own time,
        or set_line_time(line, None), puts it back on the shared axes."""
        _check(_lib.plotcore_set_line_index_axis(self._handle, line, float(start), float(step)))

    def set_line_dashed(self, line: int, flags) -> None:
        """Draw a line dashed where `flags` is true, one an element and as
        many as the line has -- or None, to draw it whole again. A segment
        is dashed when both its ends are flagged, in the line's `dash`."""
        if flags is None:
            _check(_lib.plotcore_set_line_dashed(self._handle, line, None, 0))
            return
        array = np.ascontiguousarray(np.asarray(flags, dtype=bool).ravel(), dtype=np.uint8)
        _check(_lib.plotcore_set_line_dashed(
            self._handle, line, array.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)), array.size))

    def set_ticks(self, axis, values=(), labels=()) -> None:
        """Number axis "x" or "y" with the host's words instead of its own: a
        tick and a grid rule at each value in view, written as its label --
        the parallel coordinates' axis per parameter. No values put the
        axis's own numbers back."""
        index = {"x": 0, "y": 1}.get(axis, axis)
        array = _array(values)
        words = [_encode(label) for label in labels]
        if len(words) != array.size:
            raise ValueError("an axis's ticks need a label each")
        said = (ctypes.c_char_p * max(1, len(words)))(*words)
        _check(_lib.plotcore_set_ticks(self._handle, int(index), _pointer(array), said,
                                       array.size))
        self._ticks["xy"[int(index)]] = (array.tolist(), list(labels)) if array.size else None

    def ticks_between(self, axis, low: float, high: float, extent: float) -> list:
        """What axis "x" or "y" of this figure would be numbered at if it ran
        `low` to `high` over `extent` pixels, as (value, text) pairs: for a
        host that draws a second axis beside the figure and wants the two
        ruled and written alike."""
        index = int({"x": 0, "y": 1}.get(axis, axis))
        count = ctypes.c_int64()
        _check(_lib.plotcore_ticks_between(self._handle, index, low, high, extent, None, 0,
                                           ctypes.byref(count)))
        values = np.zeros(count.value, dtype=np.float64)
        _check(_lib.plotcore_ticks_between(self._handle, index, low, high, extent,
                                           _pointer(values), count.value, None))
        return [(float(value), _copied(
            lambda b, c, n, tick=tick: _lib.plotcore_tick_text(
                self._handle, index, low, high, extent, tick, b, c, n)))
                for tick, value in enumerate(values)]

    def axis_text(self, axis, value: float, low: float, high: float) -> str:
        """`value` as an axis running `low` to `high` writes one between its
        ticks."""
        index = int({"x": 0, "y": 1}.get(axis, axis))
        return _copied(lambda b, c, n: _lib.plotcore_axis_text(
            self._handle, index, value, low, high, b, c, n))

    # --- references, in the data's units ---------------------------------------

    def _added(self, call, settings) -> Reference:
        number = ctypes.c_int32()
        _check(call(ctypes.byref(number)))
        return Reference(self, number.value).set(**settings)

    def add_rule(self, axis, value: float, label: str = "", **settings) -> Reference:
        """A rule across the pane at `value` on axis "x" or "y", at any zoom,
        on a logarithmic axis as on a linear one; `label` stands beside it at
        the pane's edge. Settings by name, as Reference takes them."""
        index = {"x": 0, "y": 1}.get(axis, axis)
        return self._added(lambda out: _lib.plotcore_add_rule(
            self._handle, int(index), float(value), _encode(label), out), settings)

    def add_slope(self, x0: float, y0: float, slope: float = 1.0, label: str = "",
                  **settings) -> Reference:
        """y = y0 + slope (x - x0) across the pane: y = x is the parity plot's."""
        return self._added(lambda out: _lib.plotcore_add_slope(
            self._handle, float(x0), float(y0), float(slope), _encode(label), out), settings)

    def add_box(self, x0: float, x1: float, y0: float, y1: float, label: str = "",
                **settings) -> Reference:
        """A box from x0 to x1 and y0 to y1; a corner at an infinity leaves it
        open on that side, its edge there undrawn."""
        return self._added(lambda out: _lib.plotcore_add_box(
            self._handle, float(x0), float(x1), float(y0), float(y1), _encode(label), out),
            settings)

    def add_text(self, x: float, y: float, text: str, **settings) -> Reference:
        """Text at (x, y) in the data's units, moving with the data; "across"
        and "down" say how it stands on its place."""
        return self._added(lambda out: _lib.plotcore_add_text(
            self._handle, float(x), float(y), _encode(text), out), settings)

    def add_point(self, x: float, y: float, label: str = "", **settings) -> Reference:
        """A marker at (x, y) in the data's units, its label beside it: with
        `tag=True` on a ground of its own where there is room for it."""
        return self._added(lambda out: _lib.plotcore_add_point(
            self._handle, float(x), float(y), _encode(label), out), settings)

    def reference_at(self, px: float, py: float, reach: float = 4.0):
        """The reference under (px, py), within `reach` of its mark, and which
        part of it: "tag", "mark", or the "inside" of a box; or None. Tags are
        where the last scene has them."""
        number, part = ctypes.c_int32(), ctypes.c_int32()
        _check(_lib.plotcore_reference_at(
            self._handle, float(px), float(py), float(reach),
            ctypes.byref(number), ctypes.byref(part)))
        if number.value < 0:
            return None
        return Reference(self, number.value), ("tag", "mark", "inside")[part.value]

    def clear_references(self) -> None:
        _check(_lib.plotcore_clear_references(self._handle))

    # --- holding --------------------------------------------------------------

    def set_appetite(self, appetite: str) -> None:
        """How much of the machine the lines may hold: "low", "medium" or
        "greedy"."""
        if appetite not in _APPETITES:
            raise ValueError(f"an appetite is low, medium or greedy, not {appetite!r}")
        _check(_lib.plotcore_set_appetite(self._handle, _APPETITES[appetite]))

    @property
    def budget_bytes(self) -> int:
        return int(_lib.plotcore_budget_bytes(self._handle))

    @budget_bytes.setter
    def budget_bytes(self, value: int) -> None:
        """Pin what the lines may hold; zero goes back to the appetite."""
        _check(_lib.plotcore_set_budget_bytes(self._handle, int(value)))

    @property
    def held_bytes(self) -> int:
        return int(_lib.plotcore_held_bytes(self._handle))

    @property
    def generation(self) -> int:
        """A number that changes whenever a scene asked for now could differ
        from one asked for before, and stays put while nothing has changed: a
        host that keeps what it painted paints it again while this is what it
        was, and asks for no scene."""
        return int(_lib.plotcore_generation(self._handle))

    @property
    def lines_generation(self) -> int:
        """The same for the lines alone: everything but the pointer."""
        return int(_lib.plotcore_lines_generation(self._handle))

    @property
    def lines_drawn(self) -> int:
        """How many times the lines have been drawn."""
        return int(_lib.plotcore_lines_drawn(self._handle))

    # --- the pane -----------------------------------------------------------

    def set_size(self, width: float, height: float, pixel_ratio: float = 1.0) -> None:
        _check(_lib.plotcore_set_size(self._handle, float(width), float(height),
                                      float(pixel_ratio)))

    def set_text_measure(self, width: Optional[Callable[[str, TextRole], float]],
                         height: Optional[Callable[[TextRole], float]] = None,
                         digits: Optional[Callable[[TextRole], float]] = None) -> None:
        """How the host measures text, in pane pixels; None to go back to an
        approximation that needs no font. `height` is a line's, and `digits`
        how tall a digit on it is, which says how close the numbers up an axis
        can be; without it, three fifths of the line."""
        if width is None or height is None:
            _check(_lib.plotcore_set_text_measure(self._handle, _native.TEXT_WIDTH(),
                                                  _native.TEXT_HEIGHT(), None))
            self._measure = None
            return

        def measure_width(_context, text, role):
            try:
                return float(width(text.decode("utf-8", "replace"), TextRole(role)))
            except Exception:  # noqa: BLE001 -- an exception must not cross into C
                return 0.0

        def measure_height(_context, role):
            try:
                return float(height(TextRole(role)))
            except Exception:  # noqa: BLE001
                return 0.0

        def measure_digits(_context, role):
            try:
                return float(digits(TextRole(role)))
            except Exception:  # noqa: BLE001
                return 0.0

        measure = (_native.TEXT_WIDTH(measure_width), _native.TEXT_HEIGHT(measure_height),
                   _native.TEXT_HEIGHT(measure_digits) if digits is not None
                   else _native.TEXT_HEIGHT())
        _check(_lib.plotcore_set_text_measure_digits(self._handle, *measure, None))
        # Held by the figure: the C side calls these on every scene, and the
        # ones before until it has these.
        self._measure = measure

    # --- gestures, in pane pixels with y down ------------------------------------

    def wheel(self, x: float, y: float, angle_delta: float,
              modifiers: Modifiers = Modifiers.NONE) -> None:
        """`angle_delta` in eighths of a degree: 120 is one notch. Shift zooms
        across the pane, Control up it; the setting `zoomModifiers` `keycaps`
        reads the axes off the keycaps, so Shift zooms data y and Control
        data x. Alt and Control scale the line under the pointer."""
        _check(_lib.plotcore_wheel(self._handle, float(x), float(y), float(angle_delta),
                                   int(modifiers)))

    def press(self, x: float, y: float, button: Button = Button.LEFT,
              modifiers: Modifiers = Modifiers.NONE) -> None:
        _check(_lib.plotcore_press(self._handle, float(x), float(y), int(button), int(modifiers)))

    def move(self, x: float, y: float, modifiers: Modifiers = Modifiers.NONE) -> None:
        _check(_lib.plotcore_move(self._handle, float(x), float(y), int(modifiers)))

    def release(self, x: float, y: float, button: Button = Button.LEFT,
                modifiers: Modifiers = Modifiers.NONE) -> None:
        _check(_lib.plotcore_release(self._handle, float(x), float(y), int(button),
                                     int(modifiers)))

    def double_click(self, x: float, y: float, button: Button = Button.LEFT) -> None:
        _check(_lib.plotcore_double_click(self._handle, float(x), float(y), int(button)))

    def hover(self, x: float, y: float) -> None:
        _check(_lib.plotcore_hover(self._handle, float(x), float(y)))

    def leave(self) -> None:
        _check(_lib.plotcore_leave(self._handle))

    def reset_view(self) -> None:
        _check(_lib.plotcore_reset_view(self._handle))

    def set_view(self, x0: float, x1: float, y0: float, y1: float) -> None:
        """The window named in values, clipped to what the axes can draw."""
        _check(_lib.plotcore_set_view(self._handle, float(x0), float(x1), float(y0), float(y1)))

    @property
    def view(self) -> Tuple[float, float, float, float]:
        values = [ctypes.c_double() for _ in range(4)]
        _check(_lib.plotcore_view(self._handle, *(ctypes.byref(v) for v in values)))
        return tuple(v.value for v in values)  # type: ignore[return-value]

    def set_x_view(self, x0: float, x1: float) -> None:
        """A window of x, with y fitted to what the lines on the common axis
        hold inside it; y is left as it was when nothing lies there."""
        _check(_lib.plotcore_set_x_view(self._handle, float(x0), float(x1)))

    @property
    def zoom(self) -> Tuple[float, float]:
        """How far the view is zoomed in on x and on y: 1 is not at all."""
        values = [ctypes.c_double() for _ in range(2)]
        _check(_lib.plotcore_zoom(self._handle, *(ctypes.byref(v) for v in values)))
        return (values[0].value, values[1].value)

    def takes_wheel(self, modifiers: Modifiers = Modifiers.NONE) -> bool:
        """Whether a wheel turned with these keys held is the figure's, or the
        page's around it (the setting `wheelZoom`)."""
        return bool(_lib.plotcore_takes_wheel(self._handle, int(modifiers)))

    def line_view(self, line: int) -> Optional[Tuple[float, float, float, float]]:
        """The windows line `line` is seen through, as `view` says the common
        ones: of its own axes where it is on such ("ownXAxis", "ownAxis");
        None for a line not drawn."""
        view = (ctypes.c_double * 4)()
        return tuple(view) if _lib.plotcore_line_view(self._handle, int(line), view) else None

    def data_at(self, x: float, y: float,
                line: Optional[int] = None) -> Optional[Tuple[float, float]]:
        """The value under the pane pixel (x, y), through the axes as drawn or
        through `line`'s own window; None for a line not drawn."""
        values = [ctypes.c_double() for _ in range(2)]
        found = _lib.plotcore_data_at(self._handle, float(x), float(y),
                                      -1 if line is None else int(line),
                                      *(ctypes.byref(v) for v in values))
        return (values[0].value, values[1].value) if found else None

    def pixel_at(self, x: float, y: float,
                 line: Optional[int] = None) -> Optional[Tuple[float, float]]:
        """Where the value (x, y) is drawn, in pane pixels; None where a
        logarithmic axis has no place for it."""
        values = [ctypes.c_double() for _ in range(2)]
        found = _lib.plotcore_pixel_at(self._handle, float(x), float(y),
                                       -1 if line is None else int(line),
                                       *(ctypes.byref(v) for v in values))
        return (values[0].value, values[1].value) if found else None

    def line_at(self, x: float, y: float, reach: float = 12.0) -> Optional[int]:
        found = _lib.plotcore_line_at(self._handle, float(x), float(y), float(reach))
        return None if found < 0 else int(found)

    # --- a view, written down ------------------------------------------------------

    def state(self, lines: bool = True) -> str:
        """The settings, every line's settings and the window, as JSON; without
        `lines`, the settings and the window alone, which restore() then puts
        back leaving every line's settings as they are."""
        call = _lib.plotcore_state if lines else _lib.plotcore_state_without_lines
        return _copied(lambda b, c, n: call(self._handle, b, c, n))

    def restore(self, state: str) -> None:
        """Put back what state() wrote. A setting this build does not know is
        passed over; ValueError when `state` is not a view at all."""
        try:
            _check(_lib.plotcore_restore(self._handle, _encode(state)))
        except Error as error:
            raise ValueError(str(error)) from error

    # --- the picture ---------------------------------------------------------------------

    def scene(
        self,
        *,
        forms: int = FORM_ALL,
        picture: Optional[Tuple[float, float]] = None,
        pixel_ratio: float = 0.0,
        paper: bool = False,
        transparent: bool = False,
        reading: Optional[Tuple[int, float, float]] = None,
        lines_held: int = 0,
    ) -> Scene:
        """The picture as it stands: the lines in the `forms` asked for
        (FORM_* or-ed together), and the marks to paint around them.

        A `picture` of (width, height) is the pane laid out again at that size
        -- for an image to take away -- from what the lines hold for the pane,
        with no band, and with the crosshair only on the sample `reading`
        names as (line, x, y). `paper` draws the light scope's picture and
        `transparent` leaves out the ground.

        `lines_held` is the `lines_generation` of the last scene whose lines
        the caller kept. While the lines are still at it, and the forms are
        the same, the scene leaves them out (`lines_left_out`) and lays out
        everything else as it would with them."""
        handle = self._scene_handle(
            forms, picture, pixel_ratio, paper, transparent, reading, lines_held
        )
        try:
            return copy_scene(handle)
        finally:
            _lib.plotcore_scene_free(handle)

    def svg(
        self,
        *,
        picture: Optional[Tuple[float, float]] = None,
        pixel_ratio: float = 0.0,
        paper: bool = False,
        transparent: bool = False,
        reading: Optional[Tuple[int, float, float]] = None,
        family: Optional[str] = None,
    ) -> str:
        """The picture as an SVG document: what a host paints, element for
        element, its text set in `family` (a CSS font-family; "sans-serif"
        when none) at the figure's sizes. `picture`, `paper`, `transparent`
        and `reading` are scene()'s: a `picture` of (width, height) lays the
        pane out at a file's size."""
        forms = FORM_RUNS | FORM_BARS | FORM_IMAGE | FORM_AREAS
        handle = self._scene_handle(forms, picture, pixel_ratio, paper, transparent, reading, 0)
        try:
            named = _encode(family) if family else None
            return _copied(lambda b, c, n: _lib.plotcore_scene_svg(handle, named, b, c, n))
        finally:
            _lib.plotcore_scene_free(handle)

    def _scene_handle(self, forms, picture, pixel_ratio, paper, transparent, reading, lines_held):
        request = _native.SceneRequest()
        request.forms = int(forms)
        request.paper = int(paper)
        request.transparent = int(transparent)
        if picture is not None:
            request.picture = 1
            request.width, request.height = float(picture[0]), float(picture[1])
            request.pixel_ratio = float(pixel_ratio)
        if reading is not None:
            request.pinned = 1
            request.reading_line = int(reading[0])
            request.reading_x, request.reading_y = float(reading[1]), float(reading[2])
        request.lines_held = int(lines_held)
        handle = _lib.plotcore_scene_request_new(self._handle, ctypes.byref(request))
        if not handle:
            message = _lib.plotcore_last_error() or b""
            raise Error(4, message.decode("utf-8", "replace"))
        return handle

