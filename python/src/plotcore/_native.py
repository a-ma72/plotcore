# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""plotcore.h, declared for ctypes.

Every structure and function the C interface has, and nothing else: the
Pythonic surface is figure.py. The declarations follow the header line for
line, so a change to one is a change to the other, and the ABI version is
checked before anything is called.
"""

from __future__ import annotations

import ctypes
import operator
import os
import sys
from ctypes import (
    CFUNCTYPE,
    POINTER,
    Structure,
    c_char_p,
    c_double,
    c_int,
    c_int32,
    c_int64,
    c_uint8,
    c_uint64,
    c_void_p,
)
from pathlib import Path

ABI_VERSION = 7


class Rgba(Structure):
    _fields_ = [("red", c_double), ("green", c_double), ("blue", c_double), ("alpha", c_double)]


class Chrome(Structure):
    _fields_ = [
        ("ground", Rgba),
        ("ink", Rgba),
        ("rule_minor", Rgba),
        ("rule_major", Rgba),
        ("axis_rule", Rgba),
        ("cursor_ink", Rgba),
    ]


class Rect(Structure):
    _fields_ = [("x", c_double), ("y", c_double), ("width", c_double), ("height", c_double)]


class YAxis(Structure):
    _fields_ = [
        ("line", c_int32),
        ("group", c_int32),
        ("low", c_double),
        ("high", c_double),
        ("box", Rect),
    ]


class LineInfo(Structure):
    _fields_ = [
        ("line", c_int32),
        ("colour", Rgba),
        ("width", c_double),
        ("marker_radius", c_double),
        ("run_count", c_int64),
        ("triangle_points", c_int64),
        ("marker_count", c_int64),
        ("y_low", c_double),
        ("y_high", c_double),
        ("y_log", c_int32),
        ("own", c_int32),
        ("numbered", c_int32),
        ("kind", c_int32),
        ("coloured", c_int32),
        ("image_width", c_int64),
        ("image_height", c_int64),
        ("image_rect", Rect),
        ("marker_shape", c_int32),
        ("marker_filled", c_int32),
        ("marker_edge", c_double),
        ("fill", Rgba),
        ("area_points", c_int64),
        ("ring_count", c_int64),
    ]


class Mark(Structure):
    _fields_ = [
        ("kind", c_int32),
        ("layer", c_int32),
        ("clipped", c_int32),
        ("dashed", c_int32),
        ("role", c_int32),
        ("across", c_int32),
        ("down", c_int32),
        ("x0", c_double),
        ("y0", c_double),
        ("x1", c_double),
        ("y1", c_double),
        ("fill", Rgba),
        ("stroke", Rgba),
        ("width", c_double),
        ("radius", c_double),
        ("colour", Rgba),
        ("turn", c_double),
        ("raise_", c_double),
        ("text", c_char_p),
        ("base", c_char_p),
        ("exponent", c_char_p),
        ("fill_to", Rgba),
        ("shape", c_int32),
    ]


class SceneRequest(Structure):
    _fields_ = [
        ("forms", c_int32),
        ("picture", c_int32),
        ("paper", c_int32),
        ("transparent", c_int32),
        ("pinned", c_int32),
        ("reading_line", c_int32),
        ("width", c_double),
        ("height", c_double),
        ("pixel_ratio", c_double),
        ("reading_x", c_double),
        ("reading_y", c_double),
        ("lines_held", c_uint64),
    ]


class LegendEntry(Structure):
    _fields_ = [
        ("line", c_int32),
        ("colour", Rgba),
        ("x0", c_double),
        ("y0", c_double),
        ("x1", c_double),
        ("y1", c_double),
        ("text_x", c_double),
        ("text_y", c_double),
        ("name", c_char_p),
        ("kind", c_int32),
        ("marker_shape", c_int32),
        ("marker_filled", c_int32),
    ]


class Reading(Structure):
    _fields_ = [
        ("valid", c_int32),
        ("line", c_int32),
        ("x", c_double),
        ("y", c_double),
        ("px", c_double),
        ("py", c_double),
        ("x_text", c_char_p),
        ("y_text", c_char_p),
        ("element", c_int64),
        ("value", c_double),
        ("value_text", c_char_p),
    ]


class Picked(Structure):
    _fields_ = [("line", c_int32), ("element", c_int64), ("x", c_double), ("y", c_double)]


READER = CFUNCTYPE(c_int, c_void_p, c_int64, c_int64, POINTER(c_double))
FREE_CONTEXT = CFUNCTYPE(None, c_void_p)
TEXT_WIDTH = CFUNCTYPE(c_double, c_void_p, c_char_p, c_int32)
TEXT_HEIGHT = CFUNCTYPE(c_double, c_void_p, c_int32)

class _Whole:
    """An argument that is a whole number, checked to be one of its size: ctypes
    cuts a larger one off, and line 2**32 is then line 0."""

    @classmethod
    def from_param(cls, value):
        whole = operator.index(value)
        if not cls.least <= whole <= cls.most:
            raise OverflowError(f"{whole} is no number of {cls.passed.__name__}")
        return cls.passed(whole)


class _Whole32(_Whole):
    passed, least, most = c_int32, -(2**31), 2**31 - 1


class _Whole64(_Whole):
    passed, least, most = c_int64, -(2**63), 2**63 - 1


_CHECKED = {c_int32: _Whole32, c_int64: _Whole64}

_status = c_int
_figure = c_void_p
_scene = c_void_p
_doubles = POINTER(c_double)
_bytes = POINTER(c_uint8)
_longs = POINTER(c_int64)

# name: (result, arguments)
_DECLARATIONS = {
    "plotcore_abi_version": (c_int32, []),
    "plotcore_version": (c_char_p, []),
    "plotcore_last_error": (c_char_p, []),
    "plotcore_palette_count": (c_int32, []),
    "plotcore_palette_name": (c_char_p, [c_int32]),
    "plotcore_ramp_count": (c_int32, []),
    "plotcore_ramp_name": (c_char_p, [c_int32]),
    "plotcore_palette": (c_int32, [c_char_p, c_int32, POINTER(Rgba), c_int32]),
    "plotcore_ramp_colour": (_status, [c_char_p, c_double, c_int32, POINTER(Rgba)]),
    "plotcore_figure_new": (_figure, []),
    "plotcore_figure_free": (None, [_figure]),
    "plotcore_add_line": (_status, [_figure, _doubles, c_int64, c_char_p, POINTER(c_int32)]),
    "plotcore_begin_line": (_status, [_figure, c_int64, c_char_p, POINTER(c_int32)]),
    "plotcore_append_line": (_status, [_figure, c_int32, _doubles, c_int64]),
    "plotcore_finish_line": (_status, [_figure, c_int32]),
    "plotcore_reserve_line": (_status, [_figure, c_char_p, POINTER(c_int32)]),
    "plotcore_begin_reserved_line": (_status, [_figure, c_int32, c_int64]),
    "plotcore_set_line_reader": (_status, [_figure, c_int32, READER, c_void_p, FREE_CONTEXT]),
    "plotcore_remove_line": (_status, [_figure, c_int32]),
    "plotcore_clear": (_status, [_figure]),
    "plotcore_line_count": (c_int32, [_figure]),
    "plotcore_line_length": (c_int64, [_figure, c_int32]),
    "plotcore_set_line_name": (_status, [_figure, c_int32, c_char_p]),
    "plotcore_line_extent": (_status, [_figure, c_int32, _doubles, _doubles]),
    "plotcore_line_base_bucket": (c_int64, [_figure, c_int32]),
    "plotcore_get_line_name": (_status, [_figure, c_int32, c_char_p, c_int64, POINTER(c_int64)]),
    "plotcore_line_ready": (c_int32, [_figure, c_int32]),
    "plotcore_line_has_time": (c_int32, [_figure, c_int32]),
    "plotcore_line_has_dashes": (c_int32, [_figure, c_int32]),
    "plotcore_line_kind": (c_int32, [_figure, c_int32]),
    "plotcore_add_points": (
        _status,
        [_figure, _doubles, _doubles, c_int64, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_path": (
        _status,
        [_figure, _doubles, _doubles, c_int64, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_bins": (
        _status,
        [_figure, _doubles, _doubles, c_int64, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_band": (
        _status,
        [_figure, _doubles, _doubles, c_int64, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_envelope": (
        _status,
        [_figure, POINTER(c_int32), c_int64, c_char_p, c_int32, POINTER(c_int32)],
    ),
    "plotcore_envelope_lines": (
        _status,
        [_figure, c_int32, POINTER(c_int32), c_int64, POINTER(c_int64)],
    ),
    "plotcore_add_grid": (
        _status,
        [_figure, _doubles, c_int64, _doubles, c_int64, _doubles, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_set_grid": (
        _status,
        [_figure, c_int32, _doubles, c_int64, _doubles, c_int64, _doubles],
    ),
    "plotcore_set_grid_mask": (_status, [_figure, c_int32, _bytes, c_int64, Rgba, c_int32]),
    "plotcore_begin_points": (_status, [_figure, c_int64, c_char_p, POINTER(c_int32)]),
    "plotcore_append_points": (_status, [_figure, c_int32, _doubles, _doubles, c_int64]),
    "plotcore_set_point_values": (_status, [_figure, c_int32, _doubles, c_int64]),
    "plotcore_set_point_colours": (_status, [_figure, c_int32, _bytes, c_int64]),
    "plotcore_set_point_labels": (_status, [_figure, c_int32, POINTER(c_char_p), c_int64]),
    "plotcore_point_at": (
        c_int32,
        [_figure, c_double, c_double, c_double, c_int32, POINTER(Picked)],
    ),
    "plotcore_selection_count": (c_int64, [_figure, c_int32]),
    "plotcore_get_selection": (_status, [_figure, c_int32, _longs, c_int64, POINTER(c_int64)]),
    "plotcore_set_selection": (_status, [_figure, c_int32, _longs, c_int64]),
    "plotcore_points_in": (_status, [_figure, c_double, c_double, c_double, c_double,
                                     POINTER(c_int32), _longs, c_int64, POINTER(c_int64)]),
    "plotcore_clear_selection": (_status, [_figure]),
    "plotcore_selection_version": (c_uint64, [_figure]),
    "plotcore_set_index_axis": (_status, [_figure, c_double, c_double]),
    "plotcore_set_time": (_status, [_figure, _doubles, c_int64]),
    "plotcore_set_line_time": (_status, [_figure, c_int32, _doubles, c_int64]),
    "plotcore_set_line_time_reader": (_status, [_figure, c_int32, c_int64, READER, c_void_p,
                                                FREE_CONTEXT]),
    "plotcore_set_line_dashed": (_status, [_figure, c_int32, _bytes, c_int64]),
    "plotcore_set_line_index_axis": (_status, [_figure, c_int32, c_double, c_double]),
    "plotcore_set_ticks": (
        _status,
        [_figure, c_int32, _doubles, POINTER(c_char_p), c_int64],
    ),
    "plotcore_ticks_between": (
        _status,
        [_figure, c_int32, c_double, c_double, c_double, _doubles, c_int64, POINTER(c_int64)],
    ),
    "plotcore_tick_text": (
        _status,
        [_figure, c_int32, c_double, c_double, c_double, c_int64, c_char_p, c_int64,
         POINTER(c_int64)],
    ),
    "plotcore_axis_text": (
        _status,
        [_figure, c_int32, c_double, c_double, c_double, c_char_p, c_int64, POINTER(c_int64)],
    ),
    "plotcore_add_rule": (_status, [_figure, c_int32, c_double, c_char_p, POINTER(c_int32)]),
    "plotcore_add_slope": (
        _status,
        [_figure, c_double, c_double, c_double, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_box": (
        _status,
        [_figure, c_double, c_double, c_double, c_double, c_char_p, POINTER(c_int32)],
    ),
    "plotcore_add_text": (_status, [_figure, c_double, c_double, c_char_p, POINTER(c_int32)]),
    "plotcore_add_point": (_status, [_figure, c_double, c_double, c_char_p, POINTER(c_int32)]),
    "plotcore_reference_at": (
        _status, [_figure, c_double, c_double, c_double, POINTER(c_int32), POINTER(c_int32)]),
    "plotcore_set_reference_bool": (_status, [_figure, c_int32, c_char_p, c_int32]),
    "plotcore_set_reference_number": (_status, [_figure, c_int32, c_char_p, c_double]),
    "plotcore_set_reference_text": (_status, [_figure, c_int32, c_char_p, c_char_p]),
    "plotcore_set_reference_colour": (_status, [_figure, c_int32, c_char_p, Rgba]),
    "plotcore_remove_reference": (_status, [_figure, c_int32]),
    "plotcore_clear_references": (_status, [_figure]),
    "plotcore_set_appetite": (_status, [_figure, c_int]),
    "plotcore_set_budget_bytes": (_status, [_figure, c_int64]),
    "plotcore_budget_bytes": (c_int64, [_figure]),
    "plotcore_held_bytes": (c_int64, [_figure]),
    "plotcore_set_bool": (_status, [_figure, c_char_p, c_int32]),
    "plotcore_set_number": (_status, [_figure, c_char_p, c_double]),
    "plotcore_set_text": (_status, [_figure, c_char_p, c_char_p]),
    "plotcore_set_colour": (_status, [_figure, c_char_p, Rgba]),
    "plotcore_get_bool": (_status, [_figure, c_char_p, POINTER(c_int32)]),
    "plotcore_get_number": (_status, [_figure, c_char_p, _doubles]),
    "plotcore_get_text": (_status, [_figure, c_char_p, c_char_p, c_int64, POINTER(c_int64)]),
    "plotcore_get_colour": (_status, [_figure, c_char_p, POINTER(Rgba)]),
    "plotcore_set_line_bool": (_status, [_figure, c_int32, c_char_p, c_int32]),
    "plotcore_set_line_number": (_status, [_figure, c_int32, c_char_p, c_double]),
    "plotcore_set_line_text": (_status, [_figure, c_int32, c_char_p, c_char_p]),
    "plotcore_set_line_colour": (_status, [_figure, c_int32, Rgba]),
    "plotcore_set_line_transform": (_status, [_figure, c_int32, c_double, c_double, c_double,
                                              c_double]),
    "plotcore_clear_line_colour": (_status, [_figure, c_int32]),
    "plotcore_set_line_value_colours": (_status, [_figure, c_int32, _doubles, POINTER(Rgba),
                                                  c_int64]),
    "plotcore_line_value_colours": (c_int64, [_figure, c_int32, _doubles, POINTER(Rgba), c_int64]),
    "plotcore_set_colour_stops": (_status, [_figure, POINTER(Rgba), c_int64]),
    "plotcore_colour_stops": (c_int64, [_figure, POINTER(Rgba), c_int64]),
    "plotcore_set_line_casing": (_status, [_figure, c_int32, Rgba]),
    "plotcore_get_line_casing": (_status, [_figure, c_int32, POINTER(Rgba)]),
    "plotcore_get_line_bool": (_status, [_figure, c_int32, c_char_p, POINTER(c_int32)]),
    "plotcore_get_line_number": (_status, [_figure, c_int32, c_char_p, _doubles]),
    "plotcore_get_line_text": (
        _status,
        [_figure, c_int32, c_char_p, c_char_p, c_int64, POINTER(c_int64)],
    ),
    "plotcore_get_line_colour": (_status, [_figure, c_int32, POINTER(c_int32), POINTER(Rgba)]),
    "plotcore_set_style": (_status, [_figure, c_char_p, c_double]),
    "plotcore_set_text_measure": (_status, [_figure, TEXT_WIDTH, TEXT_HEIGHT, c_void_p]),
    "plotcore_set_text_measure_digits": (
        _status,
        [_figure, TEXT_WIDTH, TEXT_HEIGHT, TEXT_HEIGHT, c_void_p],
    ),
    "plotcore_set_size": (_status, [_figure, c_double, c_double, c_double]),
    "plotcore_wheel": (_status, [_figure, c_double, c_double, c_double, c_int32]),
    "plotcore_press": (_status, [_figure, c_double, c_double, c_int, c_int32]),
    "plotcore_move": (_status, [_figure, c_double, c_double, c_int32]),
    "plotcore_release": (_status, [_figure, c_double, c_double, c_int, c_int32]),
    "plotcore_double_click": (_status, [_figure, c_double, c_double, c_int]),
    "plotcore_hover": (_status, [_figure, c_double, c_double]),
    "plotcore_leave": (_status, [_figure]),
    "plotcore_reset_view": (_status, [_figure]),
    "plotcore_set_view": (_status, [_figure, c_double, c_double, c_double, c_double]),
    "plotcore_view": (_status, [_figure, _doubles, _doubles, _doubles, _doubles]),
    "plotcore_set_x_view": (_status, [_figure, c_double, c_double]),
    "plotcore_zoom": (_status, [_figure, _doubles, _doubles]),
    "plotcore_line_at": (c_int32, [_figure, c_double, c_double, c_double]),
    "plotcore_takes_wheel": (c_int32, [_figure, c_int32]),
    "plotcore_line_view": (c_int32, [_figure, c_int32, _doubles]),
    "plotcore_data_at": (c_int32, [_figure, c_double, c_double, c_int32, _doubles, _doubles]),
    "plotcore_pixel_at": (c_int32, [_figure, c_double, c_double, c_int32, _doubles, _doubles]),
    "plotcore_state": (_status, [_figure, c_char_p, c_int64, POINTER(c_int64)]),
    "plotcore_state_without_lines": (_status, [_figure, c_char_p, c_int64, POINTER(c_int64)]),
    "plotcore_restore": (_status, [_figure, c_char_p]),
    "plotcore_scene_new": (_scene, [_figure]),
    "plotcore_scene_request_new": (_scene, [_figure, POINTER(SceneRequest)]),
    "plotcore_generation": (c_uint64, [_figure]),
    "plotcore_lines_generation": (c_uint64, [_figure]),
    "plotcore_lines_drawn": (c_int64, [_figure]),
    "plotcore_scene_lines_generation": (c_uint64, [_scene]),
    "plotcore_scene_lines_left_out": (c_int32, [_scene]),
    "plotcore_scene_svg": (_status, [_scene, c_char_p, c_char_p, c_int64, POINTER(c_int64)]),
    "plotcore_scene_free": (None, [_scene]),
    "plotcore_scene_size": (None, [_scene, _doubles, _doubles]),
    "plotcore_scene_ground": (Rgba, [_scene]),
    "plotcore_scene_chrome": (Chrome, [_scene]),
    "plotcore_scene_area": (Rect, [_scene]),
    "plotcore_scene_view": (None, [_scene, _doubles, _doubles, _doubles, _doubles]),
    "plotcore_scene_message": (c_char_p, [_scene]),
    "plotcore_scene_message_title": (c_char_p, [_scene]),
    "plotcore_scene_line_count": (c_int64, [_scene]),
    "plotcore_scene_line": (_status, [_scene, c_int64, POINTER(LineInfo)]),
    "plotcore_scene_line_run_length": (c_int64, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_run": (_doubles, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_run_values": (_doubles, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_triangles": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_strip_length": (c_int64, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_strip": (_doubles, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_markers": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_bar_count": (c_int64, [_scene, c_int64]),
    "plotcore_scene_line_bars": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_bar_values": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_area": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_ring_length": (c_int64, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_ring": (_doubles, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_ring_values": (_doubles, [_scene, c_int64, c_int64]),
    "plotcore_scene_line_marker_colours": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_x": (c_int32, [_scene, c_int64, POINTER(c_double), POINTER(c_double)]),
    "plotcore_scene_line_shade_count": (c_int64, [_scene, c_int64]),
    "plotcore_scene_line_shades": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_shade_colours": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_shades_across": (c_int32, [_scene, c_int64]),
    "plotcore_scene_line_casing": (c_int32, [_scene, c_int64]),
    "plotcore_scene_line_stamp": (c_uint64, [_scene, c_int64]),
    "plotcore_scene_line_marker_elements": (_longs, [_scene, c_int64]),
    "plotcore_scene_line_marker_values": (_doubles, [_scene, c_int64]),
    "plotcore_scene_line_image": (_bytes, [_scene, c_int64]),
    "plotcore_scene_under_count": (c_int64, [_scene]),
    "plotcore_scene_under": (_status, [_scene, c_int64, POINTER(Mark)]),
    "plotcore_scene_over_count": (c_int64, [_scene]),
    "plotcore_scene_over": (_status, [_scene, c_int64, POINTER(Mark)]),
    "plotcore_scene_legend_count": (c_int64, [_scene]),
    "plotcore_scene_legend": (_status, [_scene, c_int64, POINTER(LegendEntry)]),
    "plotcore_scene_legend_rect": (Rect, [_scene]),
    "plotcore_scene_reading": (Reading, [_scene]),
    "plotcore_scene_band": (c_int32, [_scene, POINTER(Rect)]),
    "plotcore_scene_colour_axis": (
        c_int32,
        [_scene, _doubles, _doubles, POINTER(c_int32), POINTER(Rect)],
    ),
    "plotcore_scene_y_axis_count": (c_int64, [_scene]),
    "plotcore_scene_y_axis": (_status, [_scene, c_int64, POINTER(YAxis)]),
}


def _library_path() -> Path:
    """The library: PLOTCORE_LIBRARY when it is set, else the one installed
    beside this file, which is where the wheel puts it."""
    named = os.environ.get("PLOTCORE_LIBRARY")
    if named:
        return Path(named)
    here = Path(__file__).resolve().parent
    if sys.platform == "win32":
        names = ["plotcore_c.dll"]
    elif sys.platform == "darwin":
        names = ["libplotcore_c.dylib"]
    else:
        names = ["libplotcore_c.so"]
    for name in names:
        if (here / name).exists():
            return here / name
    raise ImportError(
        f"plotcore's C library is not beside {here}; install the package, or set "
        "PLOTCORE_LIBRARY to a libplotcore_c built from https://github.com/jonassattler/plotcore"
    )


def _load() -> ctypes.CDLL:
    path = _library_path()
    lib = ctypes.CDLL(str(path))
    for name, (result, arguments) in _DECLARATIONS.items():
        function = getattr(lib, name)
        function.restype = result
        function.argtypes = [_CHECKED.get(argument, argument) for argument in arguments]
    found = lib.plotcore_abi_version()
    if found != ABI_VERSION:
        raise ImportError(
            f"{path} speaks plotcore ABI {found}, and this package speaks {ABI_VERSION}"
        )
    return lib


lib = _load()
