// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

//! plotcore.h, declared for Rust.
//!
//! Written out once from `c/plotcore.h` and checked in, so building
//! this needs a C++ compiler and nothing else -- no libclang. They follow the
//! header line for line: a change to one is a change to the other, and
//! `PLOTCORE_ABI_VERSION` is what says they are the same. The safe interface
//! is the `plotcore` crate.

#![allow(non_camel_case_types)]
#![allow(clippy::missing_safety_doc)]

use std::ffi::{c_char, c_double, c_int, c_void};

pub const PLOTCORE_ABI_VERSION: i32 = 7;

pub type plotcore_status = c_int;
pub const PLOTCORE_OK: plotcore_status = 0;
pub const PLOTCORE_ERROR_ARGUMENT: plotcore_status = 1;
pub const PLOTCORE_ERROR_RANGE: plotcore_status = 2;
pub const PLOTCORE_ERROR_STATE: plotcore_status = 3;
pub const PLOTCORE_ERROR_INTERNAL: plotcore_status = 4;

pub type plotcore_button = c_int;
pub const PLOTCORE_BUTTON_LEFT: plotcore_button = 0;
pub const PLOTCORE_BUTTON_MIDDLE: plotcore_button = 1;
pub const PLOTCORE_BUTTON_RIGHT: plotcore_button = 2;

pub const PLOTCORE_SHIFT: i32 = 1;
pub const PLOTCORE_CONTROL: i32 = 2;
pub const PLOTCORE_ALT: i32 = 4;

pub const PLOTCORE_TEXT_TICK: i32 = 0;
pub const PLOTCORE_TEXT_TICK_MINOR: i32 = 1;
pub const PLOTCORE_TEXT_TITLE: i32 = 2;
pub const PLOTCORE_TEXT_AXIS_NAME: i32 = 3;
pub const PLOTCORE_TEXT_LEGEND: i32 = 4;
pub const PLOTCORE_TEXT_NOTE: i32 = 5;

pub const PLOTCORE_ALIGN_START: i32 = 0;
pub const PLOTCORE_ALIGN_MIDDLE: i32 = 1;
pub const PLOTCORE_ALIGN_END: i32 = 2;

pub const PLOTCORE_MARK_SEGMENT: i32 = 0;
pub const PLOTCORE_MARK_BOX: i32 = 1;
pub const PLOTCORE_MARK_CIRCLE: i32 = 2;
pub const PLOTCORE_MARK_TEXT: i32 = 3;
pub const PLOTCORE_MARK_MARKER: i32 = 4;

pub const PLOTCORE_MARKER_CIRCLE: i32 = 0;
pub const PLOTCORE_MARKER_SQUARE: i32 = 1;
pub const PLOTCORE_MARKER_DIAMOND: i32 = 2;
pub const PLOTCORE_MARKER_CROSS: i32 = 3;
pub const PLOTCORE_MARKER_PLUS: i32 = 4;
pub const PLOTCORE_MARKER_SQUARE_SIDE: f64 = 0.886_226_925_452_758;

pub const PLOTCORE_LAYER_GRID: i32 = 0;
pub const PLOTCORE_LAYER_FRAME: i32 = 1;
pub const PLOTCORE_LAYER_OVERLAY: i32 = 2;
pub const PLOTCORE_LAYER_DATA: i32 = 3;

pub const PLOTCORE_FORM_RUNS: i32 = 1;
pub const PLOTCORE_FORM_TRIANGLES: i32 = 2;
pub const PLOTCORE_FORM_STRIPS: i32 = 4;
pub const PLOTCORE_FORM_VALUES: i32 = 8;
pub const PLOTCORE_FORM_BARS: i32 = 16;
pub const PLOTCORE_FORM_IMAGE: i32 = 32;
pub const PLOTCORE_FORM_AREAS: i32 = 64;
pub const PLOTCORE_FORM_ALL: i32 = 127;

pub type plotcore_kind = c_int;
pub const PLOTCORE_LINE: plotcore_kind = 0;
pub const PLOTCORE_POINTS: plotcore_kind = 1;
pub const PLOTCORE_PATH: plotcore_kind = 2;
pub const PLOTCORE_BINS: plotcore_kind = 3;
pub const PLOTCORE_BAND: plotcore_kind = 4;
pub const PLOTCORE_GRID: plotcore_kind = 5;

pub type plotcore_appetite = c_int;
pub const PLOTCORE_APPETITE_LOW: plotcore_appetite = 0;
pub const PLOTCORE_APPETITE_MEDIUM: plotcore_appetite = 1;
pub const PLOTCORE_APPETITE_GREEDY: plotcore_appetite = 2;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_rgba {
    pub red: c_double,
    pub green: c_double,
    pub blue: c_double,
    pub alpha: c_double,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_chrome {
    pub ground: plotcore_rgba,
    pub ink: plotcore_rgba,
    pub rule_minor: plotcore_rgba,
    pub rule_major: plotcore_rgba,
    pub axis_rule: plotcore_rgba,
    pub cursor_ink: plotcore_rgba,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_rect {
    pub x: c_double,
    pub y: c_double,
    pub width: c_double,
    pub height: c_double,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_y_axis {
    pub line: i32,
    pub group: i32,
    pub low: c_double,
    pub high: c_double,
    pub box_: plotcore_rect,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_line_info {
    pub line: i32,
    pub colour: plotcore_rgba,
    pub width: c_double,
    pub marker_radius: c_double,
    pub run_count: i64,
    pub triangle_points: i64,
    pub marker_count: i64,
    pub y_low: c_double,
    pub y_high: c_double,
    pub y_log: i32,
    pub own: i32,
    pub numbered: i32,
    pub kind: i32,
    pub coloured: i32,
    pub image_width: i64,
    pub image_height: i64,
    pub image_rect: plotcore_rect,
    pub marker_shape: i32,
    pub marker_filled: i32,
    pub marker_edge: c_double,
    pub fill: plotcore_rgba,
    pub area_points: i64,
    pub ring_count: i64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct plotcore_mark {
    pub kind: i32,
    pub layer: i32,
    pub clipped: i32,
    pub dashed: i32,
    pub role: i32,
    pub across: i32,
    pub down: i32,
    pub x0: c_double,
    pub y0: c_double,
    pub x1: c_double,
    pub y1: c_double,
    pub fill: plotcore_rgba,
    pub stroke: plotcore_rgba,
    pub width: c_double,
    pub radius: c_double,
    pub colour: plotcore_rgba,
    pub turn: c_double,
    pub raise: c_double,
    pub text: *const c_char,
    pub base: *const c_char,
    pub exponent: *const c_char,
    pub fill_to: plotcore_rgba,
    pub shape: i32,
}

impl Default for plotcore_mark {
    fn default() -> Self {
        Self {
            kind: 0,
            layer: 0,
            clipped: 0,
            dashed: 0,
            role: 0,
            across: 0,
            down: 0,
            x0: 0.0,
            y0: 0.0,
            x1: 0.0,
            y1: 0.0,
            fill: plotcore_rgba::default(),
            stroke: plotcore_rgba::default(),
            width: 0.0,
            radius: 0.0,
            colour: plotcore_rgba::default(),
            turn: 0.0,
            raise: 0.0,
            text: std::ptr::null(),
            base: std::ptr::null(),
            exponent: std::ptr::null(),
            fill_to: plotcore_rgba::default(),
            shape: 0,
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_scene_request {
    pub forms: i32,
    pub picture: i32,
    pub paper: i32,
    pub transparent: i32,
    pub pinned: i32,
    pub reading_line: i32,
    pub width: c_double,
    pub height: c_double,
    pub pixel_ratio: c_double,
    pub reading_x: c_double,
    pub reading_y: c_double,
    pub lines_held: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct plotcore_legend_entry {
    pub line: i32,
    pub colour: plotcore_rgba,
    pub x0: c_double,
    pub y0: c_double,
    pub x1: c_double,
    pub y1: c_double,
    pub text_x: c_double,
    pub text_y: c_double,
    pub name: *const c_char,
    pub kind: i32,
    pub marker_shape: i32,
    pub marker_filled: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct plotcore_reading {
    pub valid: i32,
    pub line: i32,
    pub x: c_double,
    pub y: c_double,
    pub px: c_double,
    pub py: c_double,
    pub x_text: *const c_char,
    pub y_text: *const c_char,
    pub element: i64,
    pub value: c_double,
    pub value_text: *const c_char,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct plotcore_picked {
    pub line: i32,
    pub element: i64,
    pub x: c_double,
    pub y: c_double,
}

/// An opaque figure.
#[repr(C)]
pub struct plotcore_figure {
    _private: [u8; 0],
}

/// An opaque scene.
#[repr(C)]
pub struct plotcore_scene {
    _private: [u8; 0],
}

pub type plotcore_reader = Option<
    unsafe extern "C" fn(context: *mut c_void, first: i64, count: i64, out: *mut c_double) -> c_int,
>;
pub type plotcore_free_context = Option<unsafe extern "C" fn(context: *mut c_void)>;
pub type plotcore_text_width =
    Option<unsafe extern "C" fn(context: *mut c_void, text: *const c_char, role: i32) -> c_double>;
pub type plotcore_text_height =
    Option<unsafe extern "C" fn(context: *mut c_void, role: i32) -> c_double>;

unsafe extern "C" {
    // --- the library
    pub fn plotcore_abi_version() -> i32;
    pub fn plotcore_version() -> *const c_char;
    pub fn plotcore_last_error() -> *const c_char;
    pub fn plotcore_palette_count() -> i32;
    pub fn plotcore_palette_name(index: i32) -> *const c_char;
    pub fn plotcore_ramp_count() -> i32;
    pub fn plotcore_ramp_name(index: i32) -> *const c_char;
    pub fn plotcore_palette(
        name: *const c_char,
        on_dark: i32,
        out: *mut plotcore_rgba,
        capacity: i32,
    ) -> i32;
    pub fn plotcore_ramp_colour(
        name: *const c_char,
        position: f64,
        reversed: i32,
        out: *mut plotcore_rgba,
    ) -> plotcore_status;

    // --- a figure
    pub fn plotcore_figure_new() -> *mut plotcore_figure;
    pub fn plotcore_figure_free(figure: *mut plotcore_figure);

    // --- lines
    pub fn plotcore_add_line(
        figure: *mut plotcore_figure,
        values: *const c_double,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_begin_line(
        figure: *mut plotcore_figure,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_append_line(
        figure: *mut plotcore_figure,
        line: i32,
        values: *const c_double,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_finish_line(figure: *mut plotcore_figure, line: i32) -> plotcore_status;
    pub fn plotcore_reserve_line(
        figure: *mut plotcore_figure,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_begin_reserved_line(
        figure: *mut plotcore_figure,
        line: i32,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_line_reader(
        figure: *mut plotcore_figure,
        line: i32,
        reader: plotcore_reader,
        context: *mut c_void,
        release: plotcore_free_context,
    ) -> plotcore_status;
    pub fn plotcore_remove_line(figure: *mut plotcore_figure, line: i32) -> plotcore_status;
    pub fn plotcore_clear(figure: *mut plotcore_figure) -> plotcore_status;
    pub fn plotcore_line_count(figure: *const plotcore_figure) -> i32;
    pub fn plotcore_line_length(figure: *const plotcore_figure, line: i32) -> i64;
    pub fn plotcore_set_line_name(
        figure: *mut plotcore_figure,
        line: i32,
        name: *const c_char,
    ) -> plotcore_status;
    pub fn plotcore_line_extent(
        figure: *const plotcore_figure,
        line: i32,
        minimum: *mut c_double,
        maximum: *mut c_double,
    ) -> plotcore_status;
    pub fn plotcore_line_base_bucket(figure: *const plotcore_figure, line: i32) -> i64;
    pub fn plotcore_get_line_name(
        figure: *const plotcore_figure,
        line: i32,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_line_ready(figure: *const plotcore_figure, line: i32) -> i32;
    pub fn plotcore_line_has_time(figure: *const plotcore_figure, line: i32) -> i32;
    pub fn plotcore_line_has_dashes(figure: *const plotcore_figure, line: i32) -> i32;
    pub fn plotcore_line_kind(figure: *const plotcore_figure, line: i32) -> i32;

    // --- points
    pub fn plotcore_add_points(
        figure: *mut plotcore_figure,
        x: *const c_double,
        y: *const c_double,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_path(
        figure: *mut plotcore_figure,
        x: *const c_double,
        y: *const c_double,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_bins(
        figure: *mut plotcore_figure,
        edges: *const c_double,
        counts: *const c_double,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_band(
        figure: *mut plotcore_figure,
        low: *const c_double,
        high: *const c_double,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_envelope(
        figure: *mut plotcore_figure,
        lines: *const i32,
        count: i64,
        name: *const c_char,
        mean: i32,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_envelope_lines(
        figure: *const plotcore_figure,
        line: i32,
        lines: *mut i32,
        capacity: i64,
        count: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_add_grid(
        figure: *mut plotcore_figure,
        x: *const c_double,
        x_count: i64,
        y: *const c_double,
        y_count: i64,
        values: *const c_double,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_set_grid(
        figure: *mut plotcore_figure,
        line: i32,
        x: *const c_double,
        x_count: i64,
        y: *const c_double,
        y_count: i64,
        values: *const c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_grid_mask(
        figure: *mut plotcore_figure,
        line: i32,
        mask: *const u8,
        count: i64,
        colour: plotcore_rgba,
        hatch: i32,
    ) -> plotcore_status;
    pub fn plotcore_begin_points(
        figure: *mut plotcore_figure,
        count: i64,
        name: *const c_char,
        line: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_append_points(
        figure: *mut plotcore_figure,
        line: i32,
        x: *const c_double,
        y: *const c_double,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_point_values(
        figure: *mut plotcore_figure,
        line: i32,
        values: *const c_double,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_point_labels(
        figure: *mut plotcore_figure,
        line: i32,
        labels: *const *const c_char,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_point_colours(
        figure: *mut plotcore_figure,
        line: i32,
        rgba: *const u8,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_point_at(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        reach: c_double,
        points_only: i32,
        out: *mut plotcore_picked,
    ) -> i32;
    pub fn plotcore_selection_count(figure: *const plotcore_figure, line: i32) -> i64;
    pub fn plotcore_get_selection(
        figure: *const plotcore_figure,
        line: i32,
        elements: *mut i64,
        capacity: i64,
        count: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_points_in(
        figure: *mut plotcore_figure,
        x0: c_double,
        y0: c_double,
        x1: c_double,
        y1: c_double,
        lines: *mut i32,
        elements: *mut i64,
        capacity: i64,
        count: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_set_selection(
        figure: *mut plotcore_figure,
        line: i32,
        elements: *const i64,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_clear_selection(figure: *mut plotcore_figure) -> plotcore_status;
    pub fn plotcore_selection_version(figure: *const plotcore_figure) -> u64;

    // --- x
    pub fn plotcore_set_index_axis(
        figure: *mut plotcore_figure,
        start: c_double,
        step: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_time(
        figure: *mut plotcore_figure,
        values: *const c_double,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_line_time(
        figure: *mut plotcore_figure,
        line: i32,
        values: *const c_double,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_line_time_reader(
        figure: *mut plotcore_figure,
        line: i32,
        count: i64,
        reader: plotcore_reader,
        context: *mut c_void,
        release: plotcore_free_context,
    ) -> plotcore_status;
    pub fn plotcore_set_line_index_axis(
        figure: *mut plotcore_figure,
        line: i32,
        start: c_double,
        step: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_line_dashed(
        figure: *mut plotcore_figure,
        line: i32,
        flags: *const u8,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_set_ticks(
        figure: *mut plotcore_figure,
        axis: i32,
        values: *const c_double,
        labels: *const *const c_char,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_ticks_between(
        figure: *const plotcore_figure,
        axis: i32,
        low: c_double,
        high: c_double,
        extent: c_double,
        values: *mut c_double,
        capacity: i64,
        count: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_tick_text(
        figure: *const plotcore_figure,
        axis: i32,
        low: c_double,
        high: c_double,
        extent: c_double,
        tick: i64,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_axis_text(
        figure: *const plotcore_figure,
        axis: i32,
        value: c_double,
        low: c_double,
        high: c_double,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_add_rule(
        figure: *mut plotcore_figure,
        axis: i32,
        value: c_double,
        label: *const c_char,
        id: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_slope(
        figure: *mut plotcore_figure,
        x0: c_double,
        y0: c_double,
        slope: c_double,
        label: *const c_char,
        id: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_box(
        figure: *mut plotcore_figure,
        x0: c_double,
        x1: c_double,
        y0: c_double,
        y1: c_double,
        label: *const c_char,
        id: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_text(
        figure: *mut plotcore_figure,
        x: c_double,
        y: c_double,
        text: *const c_char,
        id: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_add_point(
        figure: *mut plotcore_figure,
        x: c_double,
        y: c_double,
        label: *const c_char,
        id: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_reference_at(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        reach: c_double,
        id: *mut i32,
        part: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_set_reference_bool(
        figure: *mut plotcore_figure,
        id: i32,
        name: *const c_char,
        value: i32,
    ) -> plotcore_status;
    pub fn plotcore_set_reference_number(
        figure: *mut plotcore_figure,
        id: i32,
        name: *const c_char,
        value: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_reference_text(
        figure: *mut plotcore_figure,
        id: i32,
        name: *const c_char,
        value: *const c_char,
    ) -> plotcore_status;
    pub fn plotcore_set_reference_colour(
        figure: *mut plotcore_figure,
        id: i32,
        name: *const c_char,
        value: plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_remove_reference(figure: *mut plotcore_figure, id: i32) -> plotcore_status;
    pub fn plotcore_clear_references(figure: *mut plotcore_figure) -> plotcore_status;

    // --- holding
    pub fn plotcore_set_appetite(
        figure: *mut plotcore_figure,
        appetite: plotcore_appetite,
    ) -> plotcore_status;
    pub fn plotcore_set_budget_bytes(figure: *mut plotcore_figure, bytes: i64) -> plotcore_status;
    pub fn plotcore_budget_bytes(figure: *const plotcore_figure) -> i64;
    pub fn plotcore_held_bytes(figure: *const plotcore_figure) -> i64;

    // --- settings
    pub fn plotcore_set_bool(
        figure: *mut plotcore_figure,
        name: *const c_char,
        value: i32,
    ) -> plotcore_status;
    pub fn plotcore_set_number(
        figure: *mut plotcore_figure,
        name: *const c_char,
        value: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_text(
        figure: *mut plotcore_figure,
        name: *const c_char,
        value: *const c_char,
    ) -> plotcore_status;
    pub fn plotcore_set_colour(
        figure: *mut plotcore_figure,
        name: *const c_char,
        value: plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_get_bool(
        figure: *const plotcore_figure,
        name: *const c_char,
        value: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_get_number(
        figure: *const plotcore_figure,
        name: *const c_char,
        value: *mut c_double,
    ) -> plotcore_status;
    pub fn plotcore_get_text(
        figure: *const plotcore_figure,
        name: *const c_char,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_get_colour(
        figure: *const plotcore_figure,
        name: *const c_char,
        value: *mut plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_set_line_bool(
        figure: *mut plotcore_figure,
        line: i32,
        name: *const c_char,
        value: i32,
    ) -> plotcore_status;
    pub fn plotcore_set_line_number(
        figure: *mut plotcore_figure,
        line: i32,
        name: *const c_char,
        value: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_line_text(
        figure: *mut plotcore_figure,
        line: i32,
        name: *const c_char,
        value: *const c_char,
    ) -> plotcore_status;
    pub fn plotcore_set_line_colour(
        figure: *mut plotcore_figure,
        line: i32,
        value: plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_set_line_transform(
        figure: *mut plotcore_figure,
        line: i32,
        x_factor: c_double,
        x_offset: c_double,
        y_factor: c_double,
        y_offset: c_double,
    ) -> plotcore_status;
    pub fn plotcore_clear_line_colour(figure: *mut plotcore_figure, line: i32) -> plotcore_status;
    pub fn plotcore_set_line_value_colours(
        figure: *mut plotcore_figure,
        line: i32,
        values: *const c_double,
        colours: *const plotcore_rgba,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_line_value_colours(
        figure: *const plotcore_figure,
        line: i32,
        values: *mut c_double,
        colours: *mut plotcore_rgba,
        capacity: i64,
    ) -> i64;
    pub fn plotcore_set_colour_stops(
        figure: *mut plotcore_figure,
        colours: *const plotcore_rgba,
        count: i64,
    ) -> plotcore_status;
    pub fn plotcore_colour_stops(
        figure: *const plotcore_figure,
        colours: *mut plotcore_rgba,
        capacity: i64,
    ) -> i64;
    pub fn plotcore_set_line_casing(
        figure: *mut plotcore_figure,
        line: i32,
        value: plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_get_line_casing(
        figure: *const plotcore_figure,
        line: i32,
        value: *mut plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_get_line_bool(
        figure: *const plotcore_figure,
        line: i32,
        name: *const c_char,
        value: *mut i32,
    ) -> plotcore_status;
    pub fn plotcore_get_line_number(
        figure: *const plotcore_figure,
        line: i32,
        name: *const c_char,
        value: *mut c_double,
    ) -> plotcore_status;
    pub fn plotcore_get_line_text(
        figure: *const plotcore_figure,
        line: i32,
        name: *const c_char,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_get_line_colour(
        figure: *const plotcore_figure,
        line: i32,
        has: *mut i32,
        value: *mut plotcore_rgba,
    ) -> plotcore_status;
    pub fn plotcore_set_style(
        figure: *mut plotcore_figure,
        name: *const c_char,
        value: c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_text_measure(
        figure: *mut plotcore_figure,
        width: plotcore_text_width,
        height: plotcore_text_height,
        context: *mut c_void,
    ) -> plotcore_status;
    pub fn plotcore_set_text_measure_digits(
        figure: *mut plotcore_figure,
        width: plotcore_text_width,
        height: plotcore_text_height,
        digits: plotcore_text_height,
        context: *mut c_void,
    ) -> plotcore_status;

    // --- the pane and the gestures
    pub fn plotcore_set_size(
        figure: *mut plotcore_figure,
        width: c_double,
        height: c_double,
        pixel_ratio: c_double,
    ) -> plotcore_status;
    pub fn plotcore_wheel(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        angle_delta: c_double,
        modifiers: i32,
    ) -> plotcore_status;
    pub fn plotcore_press(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        button: plotcore_button,
        modifiers: i32,
    ) -> plotcore_status;
    pub fn plotcore_move(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        modifiers: i32,
    ) -> plotcore_status;
    pub fn plotcore_release(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        button: plotcore_button,
        modifiers: i32,
    ) -> plotcore_status;
    pub fn plotcore_double_click(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        button: plotcore_button,
    ) -> plotcore_status;
    pub fn plotcore_hover(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
    ) -> plotcore_status;
    pub fn plotcore_leave(figure: *mut plotcore_figure) -> plotcore_status;
    pub fn plotcore_reset_view(figure: *mut plotcore_figure) -> plotcore_status;
    pub fn plotcore_set_view(
        figure: *mut plotcore_figure,
        x0: c_double,
        x1: c_double,
        y0: c_double,
        y1: c_double,
    ) -> plotcore_status;
    pub fn plotcore_view(
        figure: *const plotcore_figure,
        x0: *mut c_double,
        x1: *mut c_double,
        y0: *mut c_double,
        y1: *mut c_double,
    ) -> plotcore_status;
    pub fn plotcore_set_x_view(
        figure: *mut plotcore_figure,
        x0: c_double,
        x1: c_double,
    ) -> plotcore_status;
    pub fn plotcore_zoom(
        figure: *const plotcore_figure,
        x: *mut c_double,
        y: *mut c_double,
    ) -> plotcore_status;
    pub fn plotcore_takes_wheel(figure: *const plotcore_figure, modifiers: i32) -> i32;
    pub fn plotcore_line_view(figure: *mut plotcore_figure, line: i32, view: *mut c_double) -> i32;
    pub fn plotcore_data_at(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        line: i32,
        x: *mut c_double,
        y: *mut c_double,
    ) -> i32;
    pub fn plotcore_pixel_at(
        figure: *mut plotcore_figure,
        x: c_double,
        y: c_double,
        line: i32,
        px: *mut c_double,
        py: *mut c_double,
    ) -> i32;
    pub fn plotcore_line_at(
        figure: *mut plotcore_figure,
        px: c_double,
        py: c_double,
        reach: c_double,
    ) -> i32;

    // --- a view, written down
    pub fn plotcore_state(
        figure: *const plotcore_figure,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_state_without_lines(
        figure: *const plotcore_figure,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_restore(figure: *mut plotcore_figure, json: *const c_char) -> plotcore_status;

    // --- one frame
    pub fn plotcore_scene_new(figure: *mut plotcore_figure) -> *mut plotcore_scene;
    pub fn plotcore_generation(figure: *const plotcore_figure) -> u64;
    pub fn plotcore_lines_generation(figure: *const plotcore_figure) -> u64;
    pub fn plotcore_lines_drawn(figure: *const plotcore_figure) -> i64;
    pub fn plotcore_scene_lines_generation(scene: *const plotcore_scene) -> u64;
    pub fn plotcore_scene_lines_left_out(scene: *const plotcore_scene) -> i32;
    pub fn plotcore_scene_svg(
        scene: *const plotcore_scene,
        family: *const c_char,
        buffer: *mut c_char,
        capacity: i64,
        length: *mut i64,
    ) -> plotcore_status;
    pub fn plotcore_scene_request_new(
        figure: *mut plotcore_figure,
        request: *const plotcore_scene_request,
    ) -> *mut plotcore_scene;
    pub fn plotcore_scene_free(scene: *mut plotcore_scene);
    pub fn plotcore_scene_size(
        scene: *const plotcore_scene,
        width: *mut c_double,
        height: *mut c_double,
    );
    pub fn plotcore_scene_ground(scene: *const plotcore_scene) -> plotcore_rgba;
    pub fn plotcore_scene_chrome(scene: *const plotcore_scene) -> plotcore_chrome;
    pub fn plotcore_scene_area(scene: *const plotcore_scene) -> plotcore_rect;
    pub fn plotcore_scene_view(
        scene: *const plotcore_scene,
        x0: *mut c_double,
        x1: *mut c_double,
        y0: *mut c_double,
        y1: *mut c_double,
    );
    pub fn plotcore_scene_message(scene: *const plotcore_scene) -> *const c_char;
    pub fn plotcore_scene_message_title(scene: *const plotcore_scene) -> *const c_char;
    pub fn plotcore_scene_line_count(scene: *const plotcore_scene) -> i64;
    pub fn plotcore_scene_line(
        scene: *const plotcore_scene,
        index: i64,
        out: *mut plotcore_line_info,
    ) -> plotcore_status;
    pub fn plotcore_scene_line_run_length(
        scene: *const plotcore_scene,
        index: i64,
        run: i64,
    ) -> i64;
    pub fn plotcore_scene_line_run(
        scene: *const plotcore_scene,
        index: i64,
        run: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_run_values(
        scene: *const plotcore_scene,
        index: i64,
        run: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_triangles(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_markers(scene: *const plotcore_scene, index: i64)
        -> *const c_double;
    pub fn plotcore_scene_line_strip_length(
        scene: *const plotcore_scene,
        index: i64,
        run: i64,
    ) -> i64;
    pub fn plotcore_scene_line_strip(
        scene: *const plotcore_scene,
        index: i64,
        run: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_bar_count(scene: *const plotcore_scene, index: i64) -> i64;
    pub fn plotcore_scene_line_bars(scene: *const plotcore_scene, index: i64) -> *const c_double;
    pub fn plotcore_scene_line_bar_values(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_area(scene: *const plotcore_scene, index: i64) -> *const c_double;
    pub fn plotcore_scene_line_ring_length(
        scene: *const plotcore_scene,
        index: i64,
        ring: i64,
    ) -> i64;
    pub fn plotcore_scene_line_ring(
        scene: *const plotcore_scene,
        index: i64,
        ring: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_ring_values(
        scene: *const plotcore_scene,
        index: i64,
        ring: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_marker_colours(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_x(
        scene: *const plotcore_scene,
        index: i64,
        low: *mut c_double,
        high: *mut c_double,
    ) -> i32;
    pub fn plotcore_scene_line_shade_count(scene: *const plotcore_scene, index: i64) -> i64;
    pub fn plotcore_scene_line_shades(scene: *const plotcore_scene, index: i64) -> *const c_double;
    pub fn plotcore_scene_line_shade_colours(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_shades_across(scene: *const plotcore_scene, index: i64) -> i32;
    pub fn plotcore_scene_line_casing(scene: *const plotcore_scene, index: i64) -> i32;
    pub fn plotcore_scene_line_stamp(scene: *const plotcore_scene, index: i64) -> u64;
    pub fn plotcore_scene_line_marker_elements(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const i64;
    pub fn plotcore_scene_line_marker_values(
        scene: *const plotcore_scene,
        index: i64,
    ) -> *const c_double;
    pub fn plotcore_scene_line_image(scene: *const plotcore_scene, index: i64) -> *const u8;
    pub fn plotcore_scene_under_count(scene: *const plotcore_scene) -> i64;
    pub fn plotcore_scene_under(
        scene: *const plotcore_scene,
        index: i64,
        out: *mut plotcore_mark,
    ) -> plotcore_status;
    pub fn plotcore_scene_over_count(scene: *const plotcore_scene) -> i64;
    pub fn plotcore_scene_over(
        scene: *const plotcore_scene,
        index: i64,
        out: *mut plotcore_mark,
    ) -> plotcore_status;
    pub fn plotcore_scene_legend_count(scene: *const plotcore_scene) -> i64;
    pub fn plotcore_scene_legend(
        scene: *const plotcore_scene,
        index: i64,
        out: *mut plotcore_legend_entry,
    ) -> plotcore_status;
    pub fn plotcore_scene_legend_rect(scene: *const plotcore_scene) -> plotcore_rect;
    pub fn plotcore_scene_reading(scene: *const plotcore_scene) -> plotcore_reading;
    pub fn plotcore_scene_band(scene: *const plotcore_scene, band: *mut plotcore_rect) -> i32;
    pub fn plotcore_scene_colour_axis(
        scene: *const plotcore_scene,
        low: *mut c_double,
        high: *mut c_double,
        logarithmic: *mut i32,
        bar: *mut plotcore_rect,
    ) -> i32;
    pub fn plotcore_scene_y_axis_count(scene: *const plotcore_scene) -> i64;
    pub fn plotcore_scene_y_axis(
        scene: *const plotcore_scene,
        index: i64,
        out: *mut plotcore_y_axis,
    ) -> plotcore_status;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_library_linked_in_speaks_this_abi() {
        // SAFETY: no arguments, no state.
        assert_eq!(unsafe { plotcore_abi_version() }, PLOTCORE_ABI_VERSION);
    }

    unsafe extern "C" {
        fn plotcore_sys_size_of(which: c_int) -> usize;
    }

    #[test]
    fn the_layouts_are_the_ones_the_c_compiler_makes() {
        // Asked of the compiler that built the library, on this target, rather
        // than worked out by hand -- which got two of these wrong.
        let rust = [
            std::mem::size_of::<plotcore_rgba>(),
            std::mem::size_of::<plotcore_chrome>(),
            std::mem::size_of::<plotcore_rect>(),
            std::mem::size_of::<plotcore_mark>(),
            std::mem::size_of::<plotcore_line_info>(),
            std::mem::size_of::<plotcore_scene_request>(),
            std::mem::size_of::<plotcore_legend_entry>(),
            std::mem::size_of::<plotcore_reading>(),
            std::mem::size_of::<plotcore_picked>(),
        ];
        for (which, size) in rust.iter().enumerate() {
            // SAFETY: a pure function of its argument.
            let c = unsafe { plotcore_sys_size_of(which as c_int) };
            assert_eq!(*size, c, "structure {which}");
        }
    }
}
