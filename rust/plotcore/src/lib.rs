// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

//! The plot H5Scope draws, for Rust.
//!
//! ```
//! let mut figure = plotcore::Figure::new();
//! let sine: Vec<f64> = (0..1_000_000).map(|i| (i as f64 / 1000.0).sin()).collect();
//! figure.add_line(&sine, "sine").unwrap();
//! figure.set_size(800.0, 500.0, 1.0).unwrap();
//! figure.wheel(400.0, 250.0, 360.0, plotcore::Modifiers::NONE).unwrap();
//! let scene = figure.scene().unwrap();
//! assert_eq!(scene.lines.len(), 1);
//! ```
//!
//! A [`Figure`] is plotcore::Figure across the C interface: lines copied in,
//! settings named as a saved view names them, gestures forwarded, a [`Scene`]
//! copied out. Nothing here decides anything about the picture, which is what
//! makes a figure drawn from Rust the one drawn from C++ and Python --
//! `tests/golden.rs` holds the three to one digest. `plotcore-egui` paints a
//! scene in egui.

use std::ffi::{c_char, c_double, c_int, c_void, CStr, CString};
use std::fmt;
use std::ptr::NonNull;

use plotcore_sys as sys;

/// A call plotcore refused: the status it gave and why.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error {
    pub status: Status,
    pub message: String,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    /// A null pointer, a name that is not a setting, a value it cannot take.
    Argument,
    /// A line that does not exist.
    Range,
    /// A call out of order, such as appending to a finished line.
    State,
    /// Out of memory, or anything else plotcore threw.
    Internal,
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{:?}: {}", self.status, self.message)
    }
}

impl std::error::Error for Error {}

pub type Result<T> = std::result::Result<T, Error>;

fn last_error() -> String {
    // SAFETY: a static, thread-local string the library owns.
    unsafe { text_of(sys::plotcore_last_error()) }
}

fn check(status: sys::plotcore_status) -> Result<()> {
    let status = match status {
        sys::PLOTCORE_OK => return Ok(()),
        sys::PLOTCORE_ERROR_ARGUMENT => Status::Argument,
        sys::PLOTCORE_ERROR_RANGE => Status::Range,
        sys::PLOTCORE_ERROR_STATE => Status::State,
        _ => Status::Internal,
    };
    Err(Error { status, message: last_error() })
}

/// # Safety
/// `raw` is null or a NUL-terminated string that lives for this call.
unsafe fn text_of(raw: *const c_char) -> String {
    if raw.is_null() {
        return String::new();
    }
    // SAFETY: the caller's promise.
    unsafe { CStr::from_ptr(raw) }.to_string_lossy().into_owned()
}

fn c_string(text: &str) -> Result<CString> {
    CString::new(text).map_err(|_| Error {
        status: Status::Argument,
        message: format!("a string with a NUL in it: {text:?}"),
    })
}

/// Whether a map's values are one a node, which the C side cannot see.
fn grid_fits(x: &[f64], y: &[f64], values: &[f64]) -> Result<()> {
    if x.len().checked_mul(y.len()) == Some(values.len()) {
        return Ok(());
    }
    Err(Error {
        status: Status::Argument,
        message: format!(
            "a map of {} by {} nodes has {} values, not {}",
            x.len(),
            y.len(),
            x.len().saturating_mul(y.len()),
            values.len()
        ),
    })
}

/// A string the C side copies out: asked its length, then asked again.
fn copied(
    mut call: impl FnMut(*mut c_char, i64, *mut i64) -> sys::plotcore_status,
) -> Result<String> {
    let mut length = 0i64;
    check(call(std::ptr::null_mut(), 0, &mut length))?;
    let mut buffer = vec![0u8; length as usize + 1];
    check(call(buffer.as_mut_ptr().cast(), length + 1, std::ptr::null_mut()))?;
    buffer.truncate(length as usize);
    Ok(String::from_utf8_lossy(&buffer).into_owned())
}

/// A colour, each channel from 0 to 1.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Rgba {
    pub red: f64,
    pub green: f64,
    pub blue: f64,
    pub alpha: f64,
}

impl Rgba {
    pub const fn new(red: f64, green: f64, blue: f64, alpha: f64) -> Self {
        Self { red, green, blue, alpha }
    }
}

impl From<sys::plotcore_rgba> for Rgba {
    fn from(c: sys::plotcore_rgba) -> Self {
        Self::new(c.red, c.green, c.blue, c.alpha)
    }
}

impl From<Rgba> for sys::plotcore_rgba {
    fn from(c: Rgba) -> Self {
        sys::plotcore_rgba { red: c.red, green: c.green, blue: c.blue, alpha: c.alpha }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Rect {
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
}

impl From<sys::plotcore_rect> for Rect {
    fn from(r: sys::plotcore_rect) -> Self {
        Self { x: r.x, y: r.y, width: r.width, height: r.height }
    }
}

/// Which button a press came from.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Button {
    Left,
    Middle,
    Right,
}

impl Button {
    fn raw(self) -> sys::plotcore_button {
        match self {
            Button::Left => sys::PLOTCORE_BUTTON_LEFT,
            Button::Middle => sys::PLOTCORE_BUTTON_MIDDLE,
            Button::Right => sys::PLOTCORE_BUTTON_RIGHT,
        }
    }
}

/// Modifier keys, or-ed together.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct Modifiers(pub i32);

impl Modifiers {
    pub const NONE: Self = Self(0);
    pub const SHIFT: Self = Self(sys::PLOTCORE_SHIFT);
    pub const CONTROL: Self = Self(sys::PLOTCORE_CONTROL);
    pub const ALT: Self = Self(sys::PLOTCORE_ALT);

    pub const fn contains(self, other: Self) -> bool {
        self.0 & other.0 == other.0
    }
}

impl std::ops::BitOr for Modifiers {
    type Output = Self;
    fn bitor(self, other: Self) -> Self {
        Self(self.0 | other.0)
    }
}

impl std::ops::BitOrAssign for Modifiers {
    fn bitor_assign(&mut self, other: Self) {
        self.0 |= other.0;
    }
}

/// How much of the machine the lines may hold between them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Appetite {
    Low,
    Medium,
    Greedy,
}

/// The faces text is set in; a host maps each to a font.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum TextRole {
    #[default]
    Tick,
    TickMinor,
    Title,
    AxisName,
    Legend,
    /// What is said in passing: the legend's count of the lines it leaves out.
    Note,
}

impl TextRole {
    pub const ALL: [TextRole; 6] = [
        TextRole::Tick,
        TextRole::TickMinor,
        TextRole::Title,
        TextRole::AxisName,
        TextRole::Legend,
        TextRole::Note,
    ];

    fn of(raw: i32) -> Self {
        match raw {
            sys::PLOTCORE_TEXT_TICK_MINOR => TextRole::TickMinor,
            sys::PLOTCORE_TEXT_TITLE => TextRole::Title,
            sys::PLOTCORE_TEXT_AXIS_NAME => TextRole::AxisName,
            sys::PLOTCORE_TEXT_LEGEND => TextRole::Legend,
            sys::PLOTCORE_TEXT_NOTE => TextRole::Note,
            _ => TextRole::Tick,
        }
    }

    /// The name of the style measurement that is this face's size.
    pub fn style_name(self) -> &'static str {
        match self {
            TextRole::Tick => "tickPixels",
            TextRole::TickMinor => "tickMinorPixels",
            TextRole::Title => "titlePixels",
            TextRole::AxisName => "axisNamePixels",
            TextRole::Legend => "legendPixels",
            TextRole::Note => "notePixels",
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Align {
    #[default]
    Start,
    Middle,
    End,
}

impl Align {
    fn of(raw: i32) -> Self {
        match raw {
            sys::PLOTCORE_ALIGN_MIDDLE => Align::Middle,
            sys::PLOTCORE_ALIGN_END => Align::End,
            _ => Align::Start,
        }
    }
}

// --- the library ------------------------------------------------------------------

/// The C library's version.
pub fn version() -> String {
    // SAFETY: a static string.
    unsafe { text_of(sys::plotcore_version()) }
}

pub fn abi_version() -> i32 {
    // SAFETY: no arguments, no state.
    unsafe { sys::plotcore_abi_version() }
}

/// The categorical cycles, in the order a settings panel offers them.
pub fn palette_names() -> Vec<String> {
    // SAFETY: static strings, by index within the count.
    unsafe {
        (0..sys::plotcore_palette_count()).map(|i| text_of(sys::plotcore_palette_name(i))).collect()
    }
}

/// The continuous maps, in the same sense.
pub fn ramp_names() -> Vec<String> {
    // SAFETY: as palette_names.
    unsafe {
        (0..sys::plotcore_ramp_count()).map(|i| text_of(sys::plotcore_ramp_name(i))).collect()
    }
}

/// A cycle's or a map's stops, or None for a name that is neither.
pub fn palette(name: &str, on_dark: bool) -> Option<Vec<Rgba>> {
    let name = CString::new(name).ok()?;
    // SAFETY: a count with no buffer, then a buffer of that count.
    unsafe {
        let count = sys::plotcore_palette(name.as_ptr(), on_dark as i32, std::ptr::null_mut(), 0);
        if count < 0 {
            return None;
        }
        let mut stops = vec![sys::plotcore_rgba::default(); count as usize];
        sys::plotcore_palette(name.as_ptr(), on_dark as i32, stops.as_mut_ptr(), count);
        Some(stops.into_iter().map(Rgba::from).collect())
    }
}

/// The colour the map `name` gives `position`, from 0 to 1 along it and turned
/// round when `reversed`: what the colour axis colours by, for a widget of the
/// host's to colour as the plot does.
pub fn ramp_colour(name: &str, position: f64, reversed: bool) -> Result<Rgba> {
    let name = c_string(name)?;
    let mut out = sys::plotcore_rgba::default();
    // SAFETY: plain arguments and one out-parameter.
    check(unsafe {
        sys::plotcore_ramp_colour(name.as_ptr(), position, reversed as i32, &mut out)
    })?;
    Ok(out.into())
}

// --- the scene ---------------------------------------------------------------------

/// What everything that is not a line is drawn in.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Chrome {
    pub ground: Rgba,
    pub ink: Rgba,
    pub rule_minor: Rgba,
    pub rule_major: Rgba,
    pub axis_rule: Rgba,
    pub cursor_ink: Rgba,
}

/// What a line is: elements along the figure's x, a scatter's points, a
/// path's, drawn as a stroke in the order given -- which reaches a host as a
/// line does, as runs -- a histogram's bins, an area and its edge, a band
/// between two curves along a line's x, an area alone, or a map of values on a
/// grid of nodes, an image.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum LineKind {
    #[default]
    Line,
    Points,
    Path,
    Bins,
    Band,
    Grid,
}

impl LineKind {
    fn of(raw: i32) -> Self {
        match raw {
            sys::PLOTCORE_POINTS => LineKind::Points,
            sys::PLOTCORE_PATH => LineKind::Path,
            sys::PLOTCORE_BINS => LineKind::Bins,
            sys::PLOTCORE_BAND => LineKind::Band,
            sys::PLOTCORE_GRID => LineKind::Grid,
            _ => LineKind::Line,
        }
    }
}

/// A dense scatter as a picture of part of the pane: `width` by `height`
/// device pixels of premultiplied red, green, blue and alpha, a byte each, the
/// top row first, to be painted over `rect` in pane pixels.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Image {
    pub width: usize,
    pub height: usize,
    pub rect: Rect,
    pub rgba: Vec<u8>,
}

/// The colour bar, while it is drawn: what it runs between, whether it is
/// logarithmic, and where the bar is. `over` paints it.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct ColourAxis {
    pub low: f64,
    pub high: f64,
    pub log: bool,
    pub bar: Rect,
}

/// A point or a sample under the pointer, named: see `Figure::point_at`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Picked {
    pub line: i32,
    /// Its element, or -1 where the drawing does not say.
    pub element: i64,
    pub x: f64,
    pub y: f64,
}

/// One drawn line. Points are pane pixels with y down; `values` are the same
/// points in the data's own units.
///
/// A scatter (`kind` Points) has no runs, triangles or bars: its points are
/// `markers`, each in its own colour where `marker_colours` has them and
/// painted in this order, or, when it is dense, an `image` of the pane.
/// `marker_elements` says which point each marker is, and `marker_values`
/// where, in the data's own units.
///
/// A histogram (`kind` Bins) or a band (Band) has an area, filled in `fill`
/// under every line --
/// a host paints every line's area before any line -- as `area`, triangles
/// three points each, and as `rings`, closed polygons that do not repeat their
/// first point, the same in the data's units as `ring_values`; its runs are
/// the area's edge.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct DrawnLine {
    pub line: i32,
    pub kind: LineKind,
    pub colour: Rgba,
    pub width: f64,
    pub marker_radius: f64,
    pub runs: Vec<Vec<[f64; 2]>>,
    pub values: Vec<Vec<[f64; 2]>>,
    /// The stroke as triangles, three points each.
    pub triangles: Vec<[f64; 2]>,
    /// ...and as one triangle strip a run, two points a sample, when asked for.
    pub strips: Vec<Vec<[f64; 2]>>,
    pub markers: Vec<[f64; 2]>,
    /// The line as one bar a device column, when the setting `bars` is on and
    /// it is dense enough, in place of its runs, strips and triangles: two
    /// corners a bar, top left and then bottom right, to fill in its colour.
    pub bars: Vec<[f64; 2]>,
    /// ...and the same corners in the data's own units.
    pub bar_values: Vec<[f64; 2]>,
    pub y_low: f64,
    pub y_high: f64,
    pub y_log: bool,
    pub own: bool,
    pub numbered: bool,
    /// The window its x is read in, and whether that is an x axis of its own
    /// (`ownXAxis`) rather than the common one.
    pub x_low: f64,
    pub x_high: f64,
    pub own_x: bool,
    pub marker_colours: Vec<Rgba>,
    pub marker_elements: Vec<i64>,
    pub marker_values: Vec<[f64; 2]>,
    pub image: Option<Image>,
    /// What each of its markers is, beside `marker_radius`: see MarkerShape.
    pub marker_shape: MarkerShape,
    pub marker_filled: bool,
    pub marker_edge: f64,
    pub fill: Rgba,
    pub area: Vec<[f64; 2]>,
    pub rings: Vec<Vec<[f64; 2]>>,
    pub ring_values: Vec<Vec<[f64; 2]>>,
    /// A line coloured by its values (`set_line_value_colours`): its colour by
    /// height, in the order of `at`, which is an x where `shades_across` -- the
    /// plot is flipped -- and a y otherwise. Painted in these in place of
    /// `colour` ([`DrawnLine::colour_at`]). Its strokes and its bars are cut at
    /// every one, so a host that colours each corner by itself has the line
    /// exactly.
    pub shades: Vec<Shade>,
    pub shades_across: bool,
    /// The edge around the line after this one (`set_line_casing`), which it
    /// has the number of: painted as a line is, and not a line to read.
    pub casing: bool,
    /// What this drawing of the line is at: a host that keeps the shapes of a
    /// line paints them again while this is what it was.
    pub stamp: u64,
}

/// The colour of a line coloured by its values at one height of the pane.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Shade {
    pub at: f64,
    pub colour: Rgba,
}

/// The colours by height of a scene's line, copied out.
///
/// # Safety
/// `scene` is a scene and `index` one of its lines.
unsafe fn shades_of(scene: *const sys::plotcore_scene, index: i64) -> Vec<Shade> {
    // SAFETY: the caller's; as many heights as said, and four numbers for each.
    unsafe {
        let count = sys::plotcore_scene_line_shade_count(scene, index).max(0) as usize;
        let at = sys::plotcore_scene_line_shades(scene, index);
        let colours = sys::plotcore_scene_line_shade_colours(scene, index);
        if count == 0 || at.is_null() || colours.is_null() {
            return Vec::new();
        }
        let at = std::slice::from_raw_parts(at, count).iter();
        at.zip(std::slice::from_raw_parts(colours, count * 4).chunks_exact(4))
            .map(|(&at, c)| Shade { at, colour: Rgba::new(c[0], c[1], c[2], c[3]) })
            .collect()
    }
}

impl DrawnLine {
    /// What the line is painted in at a place of the pane: mixed in a straight
    /// line between the two shades around it, and the first's and the last's
    /// past them; its colour when it has none.
    pub fn colour_at(&self, [x, y]: [f64; 2]) -> Rgba {
        let at = if self.shades_across { x } else { y };
        let after = self.shades.partition_point(|shade| shade.at <= at);
        let (Some(b), Some(a)) =
            (self.shades.get(after).or(self.shades.last()), self.shades.get(after.max(1) - 1))
        else {
            return self.colour;
        };
        if b.at <= a.at {
            return a.colour;
        }
        let part = ((at - a.at) / (b.at - a.at)).clamp(0.0, 1.0);
        let mixed = |x: f64, y: f64| x + (y - x) * part;
        let (a, b) = (a.colour, b.colour);
        Rgba::new(
            mixed(a.red, b.red),
            mixed(a.green, b.green),
            mixed(a.blue, b.blue),
            mixed(a.alpha, b.alpha),
        )
    }
}

/// What a point, or a line's sample, is drawn as, centred on it, `r` its
/// radius and `e` its edge. A circle is a disc of r; a square has its sides
/// along the axes and half side `r * MARKER_SQUARE` (the circle's area); a
/// diamond is that square turned 45 degrees; a plus is two bars e wide along
/// the axes reaching r from the centre, and a cross the same turned, reaching
/// (+-r, +-r). A circle, square or diamond not filled is a band e wide inside
/// its outline; a cross and a plus are their bars either way.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum MarkerShape {
    #[default]
    Circle,
    Square,
    Diamond,
    Cross,
    Plus,
}

impl MarkerShape {
    fn of(value: i32) -> Self {
        match value {
            sys::PLOTCORE_MARKER_SQUARE => MarkerShape::Square,
            sys::PLOTCORE_MARKER_DIAMOND => MarkerShape::Diamond,
            sys::PLOTCORE_MARKER_CROSS => MarkerShape::Cross,
            sys::PLOTCORE_MARKER_PLUS => MarkerShape::Plus,
            _ => MarkerShape::Circle,
        }
    }
}

/// Half a square marker's side for a circle of radius one: sqrt(pi) / 2.
pub const MARKER_SQUARE: f64 = sys::PLOTCORE_MARKER_SQUARE_SIDE;

/// What a mark is.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum MarkKind {
    #[default]
    Segment,
    Box,
    Circle,
    Text,
    /// A marker `shape` about (x0, y0), `radius` its radius and `width` its
    /// edge, in `fill` where it is an area and in `stroke` where it is a band
    /// or bars: a scatter's legend swatch.
    Marker,
}

/// What a mark is part of, for a host that paints only some of the picture.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Layer {
    /// The rules across the pane, under the lines.
    Grid,
    /// The axes, their numbers and names, the title and the legend.
    #[default]
    Frame,
    /// The crosshair and its reading, the band, and why the pane cannot draw.
    Overlay,
    /// What the host drew in the data's units: references and labels at
    /// points. A host whose axes are its own paints it with the overlay.
    Data,
}

/// What of a reference is under the pointer ([`Figure::reference_at`]).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ReferencePart {
    /// Its label, set as a tag.
    Tag,
    /// The marker, the rule, the box's edge.
    Mark,
    /// A box, away from its edges.
    Inside,
}

/// The axis a rule runs across the pane at a value of.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Axis {
    X,
    Y,
}

/// One thing to paint, in pane pixels with y down, which a host translates
/// into its own call and decides nothing about.
///
/// A segment runs from (x0, y0) to (x1, y1) in `stroke` at `width`. A box runs
/// from its top left (x0, y0) to its bottom right (x1, y1), filled with `fill`
/// and edged in `stroke` at `width`, its corners rounded to `radius` and its
/// edge in dashes when `dashed`, from `fill` at its top to `fill_to` at its
/// bottom when that is not clear. A circle is about (x0, y0) at `radius`. A text
/// is at (x0, y0): `base` in `role`'s face and `exponent` raised `raise` above
/// it in TickMinor's, `text` both in one string, turned `turn` degrees
/// clockwise about that point and aligned in the turned frame. A clear fill is
/// not painted, nor an edge of no width; a `clipped` mark is painted only
/// inside the pane.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Mark {
    pub kind: MarkKind,
    pub layer: Layer,
    pub clipped: bool,
    pub dashed: bool,
    pub x0: f64,
    pub y0: f64,
    pub x1: f64,
    pub y1: f64,
    pub fill: Rgba,
    pub stroke: Rgba,
    pub width: f64,
    pub radius: f64,
    pub role: TextRole,
    pub across: Align,
    pub down: Align,
    pub colour: Rgba,
    pub turn: f64,
    pub raise: f64,
    pub text: String,
    pub base: String,
    pub exponent: String,
    pub fill_to: Rgba,
    pub shape: MarkerShape,
}

/// What a scene is asked for: see `Figure::scene_for`.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SceneRequest {
    /// The forms of a line it carries: `FORM_*` or-ed together.
    pub forms: i32,
    /// A picture of (width, height): the pane laid out again at that size,
    /// from what the lines hold for the pane, with no band.
    pub picture: Option<(f64, f64)>,
    pub pixel_ratio: f64,
    /// The light scope's picture, whatever the settings say.
    pub paper: bool,
    /// No ground at all.
    pub transparent: bool,
    /// The crosshair on this sample of this line: (line, x, y).
    pub reading: Option<(i32, f64, f64)>,
    /// The [`Scene::lines_generation`] of the lines the host kept, or 0 for
    /// none. While the lines are still at it and `forms` are the same, the
    /// scene leaves them out and lays out everything else as it would with
    /// them -- the frame, the legend, the reading under the pointer.
    pub lines_held: u64,
}

impl Default for SceneRequest {
    fn default() -> Self {
        Self {
            forms: FORM_ALL,
            picture: None,
            pixel_ratio: 0.0,
            paper: false,
            transparent: false,
            reading: None,
            lines_held: 0,
        }
    }
}

pub const FORM_RUNS: i32 = sys::PLOTCORE_FORM_RUNS;
pub const FORM_TRIANGLES: i32 = sys::PLOTCORE_FORM_TRIANGLES;
pub const FORM_STRIPS: i32 = sys::PLOTCORE_FORM_STRIPS;
pub const FORM_VALUES: i32 = sys::PLOTCORE_FORM_VALUES;
pub const FORM_BARS: i32 = sys::PLOTCORE_FORM_BARS;
/// A host that paints images asks for this; one that does not is handed every
/// point of a scatter as a marker.
pub const FORM_IMAGE: i32 = sys::PLOTCORE_FORM_IMAGE;
/// A host that fills a line's area -- a histogram's bars -- asks for this, and
/// is handed it as triangles and as rings, and as rings of values with
/// `FORM_VALUES`. One that does not is handed the area's edge alone.
pub const FORM_AREAS: i32 = sys::PLOTCORE_FORM_AREAS;
pub const FORM_ALL: i32 = sys::PLOTCORE_FORM_ALL;

#[derive(Clone, Debug, PartialEq)]
pub struct LegendEntry {
    pub line: i32,
    pub colour: Rgba,
    pub name: String,
    pub swatch: [f64; 4],
    pub text_at: [f64; 2],
    /// A scatter's swatch is a dot, of its marker's shape.
    pub kind: LineKind,
    pub marker: MarkerShape,
    pub marker_filled: bool,
}

/// The sample under the pointer.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Reading {
    pub line: i32,
    pub x: f64,
    pub y: f64,
    pub px: f64,
    pub py: f64,
    pub x_text: String,
    pub y_text: String,
    /// Which element of its line it is, or -1 where the drawing does not say.
    pub element: i64,
    /// What a scatter's point is coloured by, or NaN, and as the colour bar
    /// writes it.
    pub value: f64,
    pub value_text: String,
}

/// One y axis of a scene: the common one (`line` -1) or a line's own.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct YAxis {
    pub line: i32,
    pub group: i32,
    pub low: f64,
    pub high: f64,
    /// Where it stands, in pane pixels with y down.
    pub rect: Rect,
}

/// One frame, owned: nothing in it refers to the library.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Scene {
    pub width: f64,
    pub height: f64,
    pub ground: Rgba,
    pub chrome: Chrome,
    pub area: Rect,
    /// x0, x1, y0, y1.
    pub view: [f64; 4],
    pub message: String,
    /// The message in a few words.
    pub message_title: String,
    /// Painted under the lines, in order: the grid.
    pub under: Vec<Mark>,
    /// The lines, clipped to `area`.
    pub lines: Vec<DrawnLine>,
    /// Painted over the lines, in order: everything else.
    pub over: Vec<Mark>,
    /// Which line is which, and where its row was laid out; `over` paints it.
    pub legend: Vec<LegendEntry>,
    pub legend_rect: Option<Rect>,
    pub reading: Option<Reading>,
    pub band: Option<Rect>,
    /// The colour bar, while it is drawn.
    pub colour_axis: Option<ColourAxis>,
    /// The y axes the scene numbered: the common one while it is numbered,
    /// then each line's own, in the order they stand beside the pane.
    pub y_axes: Vec<YAxis>,
    /// What the lines are at, and whether they were left out because they
    /// are the ones the request said it holds ([`SceneRequest::lines_held`]):
    /// then `lines` is empty, and the host paints the ones it kept.
    pub lines_generation: u64,
    pub lines_left_out: bool,
}

impl Scene {
    /// The texts painted over the lines, in order.
    pub fn texts(&self) -> impl Iterator<Item = &Mark> {
        self.over.iter().filter(|mark| mark.kind == MarkKind::Text)
    }

    /// The grid's rules: everything painted under the lines.
    pub fn rules(&self) -> impl Iterator<Item = &Mark> {
        self.under.iter()
    }
}

/// # Safety
/// `pointer` is null or holds `count` x, y pairs.
unsafe fn points(pointer: *const c_double, count: i64) -> Vec<[f64; 2]> {
    if pointer.is_null() || count <= 0 {
        return Vec::new();
    }
    // SAFETY: the caller's promise.
    let flat = unsafe { std::slice::from_raw_parts(pointer, count as usize * 2) };
    flat.chunks_exact(2).map(|p| [p[0], p[1]]).collect()
}

/// # Safety
/// `scene` is a live scene and `at` reads its marks.
unsafe fn marks(
    scene: *const sys::plotcore_scene,
    count: i64,
    at: unsafe extern "C" fn(*const sys::plotcore_scene, i64, *mut sys::plotcore_mark) -> c_int,
) -> Vec<Mark> {
    let mut out = Vec::with_capacity(count.max(0) as usize);
    for index in 0..count {
        let mut m = sys::plotcore_mark::default();
        // SAFETY: the caller's promise; the strings live as long as the scene.
        unsafe { at(scene, index, &mut m) };
        let kind = match m.kind {
            sys::PLOTCORE_MARK_BOX => MarkKind::Box,
            sys::PLOTCORE_MARK_CIRCLE => MarkKind::Circle,
            sys::PLOTCORE_MARK_TEXT => MarkKind::Text,
            sys::PLOTCORE_MARK_MARKER => MarkKind::Marker,
            _ => MarkKind::Segment,
        };
        let layer = match m.layer {
            sys::PLOTCORE_LAYER_GRID => Layer::Grid,
            sys::PLOTCORE_LAYER_OVERLAY => Layer::Overlay,
            sys::PLOTCORE_LAYER_DATA => Layer::Data,
            _ => Layer::Frame,
        };
        let mut mark = Mark {
            kind,
            layer,
            clipped: m.clipped != 0,
            dashed: m.dashed != 0,
            x0: m.x0,
            y0: m.y0,
            x1: m.x1,
            y1: m.y1,
            fill: m.fill.into(),
            stroke: m.stroke.into(),
            width: m.width,
            radius: m.radius,
            fill_to: m.fill_to.into(),
            shape: MarkerShape::of(m.shape),
            ..Mark::default()
        };
        if kind == MarkKind::Text {
            mark.role = TextRole::of(m.role);
            mark.across = Align::of(m.across);
            mark.down = Align::of(m.down);
            mark.colour = m.colour.into();
            mark.turn = m.turn;
            mark.raise = m.raise;
            // SAFETY: as above.
            unsafe {
                mark.text = text_of(m.text);
                mark.base = text_of(m.base);
                mark.exponent = text_of(m.exponent);
            }
        }
        out.push(mark);
    }
    out
}

/// # Safety
/// `scene` is a live scene.
unsafe fn copy_scene(scene: *const sys::plotcore_scene) -> Scene {
    // SAFETY: every call below reads `scene` and copies out of it.
    unsafe {
        let mut out = Scene::default();
        sys::plotcore_scene_size(scene, &mut out.width, &mut out.height);
        out.ground = sys::plotcore_scene_ground(scene).into();
        let c = sys::plotcore_scene_chrome(scene);
        out.chrome = Chrome {
            ground: c.ground.into(),
            ink: c.ink.into(),
            rule_minor: c.rule_minor.into(),
            rule_major: c.rule_major.into(),
            axis_rule: c.axis_rule.into(),
            cursor_ink: c.cursor_ink.into(),
        };
        out.area = sys::plotcore_scene_area(scene).into();
        let [x0, x1, y0, y1] = &mut out.view;
        sys::plotcore_scene_view(scene, x0, x1, y0, y1);
        out.message = text_of(sys::plotcore_scene_message(scene));
        out.message_title = text_of(sys::plotcore_scene_message_title(scene));
        out.lines_generation = sys::plotcore_scene_lines_generation(scene);
        out.lines_left_out = sys::plotcore_scene_lines_left_out(scene) != 0;
        for index in 0..sys::plotcore_scene_line_count(scene) {
            let mut info = sys::plotcore_line_info::default();
            sys::plotcore_scene_line(scene, index, &mut info);
            let markers = info.marker_count.max(0) as usize;
            let colours = sys::plotcore_scene_line_marker_colours(scene, index);
            let elements = sys::plotcore_scene_line_marker_elements(scene, index);
            let image = sys::plotcore_scene_line_image(scene, index);
            let (mut x_low, mut x_high) = (0.0, 0.0);
            let own_x = sys::plotcore_scene_line_x(scene, index, &mut x_low, &mut x_high) != 0;
            let mut line = DrawnLine {
                line: info.line,
                x_low,
                x_high,
                own_x,
                kind: LineKind::of(info.kind),
                shades: shades_of(scene, index),
                shades_across: sys::plotcore_scene_line_shades_across(scene, index) != 0,
                casing: sys::plotcore_scene_line_casing(scene, index) != 0,
                stamp: sys::plotcore_scene_line_stamp(scene, index),
                marker_colours: if colours.is_null() || markers == 0 {
                    Vec::new()
                } else {
                    std::slice::from_raw_parts(colours, markers * 4)
                        .chunks_exact(4)
                        .map(|c| Rgba::new(c[0], c[1], c[2], c[3]))
                        .collect()
                },
                marker_elements: if elements.is_null() || markers == 0 {
                    Vec::new()
                } else {
                    std::slice::from_raw_parts(elements, markers).to_vec()
                },
                marker_values: points(
                    sys::plotcore_scene_line_marker_values(scene, index),
                    info.marker_count,
                ),
                image: if image.is_null() || info.image_width <= 0 || info.image_height <= 0 {
                    None
                } else {
                    let width = info.image_width as usize;
                    let height = info.image_height as usize;
                    Some(Image {
                        width,
                        height,
                        rect: info.image_rect.into(),
                        rgba: std::slice::from_raw_parts(image, width * height * 4).to_vec(),
                    })
                },
                colour: info.colour.into(),
                width: info.width,
                marker_radius: info.marker_radius,
                marker_shape: MarkerShape::of(info.marker_shape),
                marker_filled: info.marker_filled != 0,
                marker_edge: info.marker_edge,
                y_low: info.y_low,
                y_high: info.y_high,
                y_log: info.y_log != 0,
                own: info.own != 0,
                numbered: info.numbered != 0,
                triangles: points(
                    sys::plotcore_scene_line_triangles(scene, index),
                    info.triangle_points,
                ),
                markers: points(sys::plotcore_scene_line_markers(scene, index), info.marker_count),
                bars: points(
                    sys::plotcore_scene_line_bars(scene, index),
                    2 * sys::plotcore_scene_line_bar_count(scene, index),
                ),
                bar_values: points(
                    sys::plotcore_scene_line_bar_values(scene, index),
                    2 * sys::plotcore_scene_line_bar_count(scene, index),
                ),
                ..DrawnLine::default()
            };
            for run in 0..info.run_count {
                let count = sys::plotcore_scene_line_run_length(scene, index, run);
                if count > 0 {
                    line.runs.push(points(sys::plotcore_scene_line_run(scene, index, run), count));
                    let values = sys::plotcore_scene_line_run_values(scene, index, run);
                    if !values.is_null() {
                        line.values.push(points(values, count));
                    }
                }
                let strip = sys::plotcore_scene_line_strip_length(scene, index, run);
                if strip > 0 {
                    line.strips
                        .push(points(sys::plotcore_scene_line_strip(scene, index, run), strip));
                }
            }
            line.fill = info.fill.into();
            line.area = points(sys::plotcore_scene_line_area(scene, index), info.area_points);
            for ring in 0..info.ring_count {
                let count = sys::plotcore_scene_line_ring_length(scene, index, ring);
                let placed = sys::plotcore_scene_line_ring(scene, index, ring);
                if count > 0 && !placed.is_null() {
                    line.rings.push(points(placed, count));
                }
                let values = sys::plotcore_scene_line_ring_values(scene, index, ring);
                if count > 0 && !values.is_null() {
                    line.ring_values.push(points(values, count));
                }
            }
            out.lines.push(line);
        }
        out.under = marks(scene, sys::plotcore_scene_under_count(scene), sys::plotcore_scene_under);
        out.over = marks(scene, sys::plotcore_scene_over_count(scene), sys::plotcore_scene_over);
        for index in 0..sys::plotcore_scene_legend_count(scene) {
            let mut e = std::mem::zeroed::<sys::plotcore_legend_entry>();
            sys::plotcore_scene_legend(scene, index, &mut e);
            out.legend.push(LegendEntry {
                line: e.line,
                colour: e.colour.into(),
                name: text_of(e.name),
                swatch: [e.x0, e.y0, e.x1, e.y1],
                text_at: [e.text_x, e.text_y],
                kind: LineKind::of(e.kind),
                marker: MarkerShape::of(e.marker_shape),
                marker_filled: e.marker_filled != 0,
            });
        }
        if !out.legend.is_empty() {
            out.legend_rect = Some(sys::plotcore_scene_legend_rect(scene).into());
        }
        let r = sys::plotcore_scene_reading(scene);
        if r.valid != 0 {
            out.reading = Some(Reading {
                line: r.line,
                x: r.x,
                y: r.y,
                px: r.px,
                py: r.py,
                x_text: text_of(r.x_text),
                y_text: text_of(r.y_text),
                element: r.element,
                value: r.value,
                value_text: text_of(r.value_text),
            });
        }
        let mut band = sys::plotcore_rect::default();
        if sys::plotcore_scene_band(scene, &mut band) != 0 {
            out.band = Some(band.into());
        }
        let mut axis = ColourAxis::default();
        let mut log = 0;
        let mut bar = sys::plotcore_rect::default();
        if sys::plotcore_scene_colour_axis(scene, &mut axis.low, &mut axis.high, &mut log, &mut bar)
            != 0
        {
            axis.log = log != 0;
            axis.bar = bar.into();
            out.colour_axis = Some(axis);
        }
        for index in 0..sys::plotcore_scene_y_axis_count(scene) {
            let mut axis = sys::plotcore_y_axis::default();
            if sys::plotcore_scene_y_axis(scene, index, &mut axis) == sys::PLOTCORE_OK {
                out.y_axes.push(YAxis {
                    line: axis.line,
                    group: axis.group,
                    low: axis.low,
                    high: axis.high,
                    rect: axis.box_.into(),
                });
            }
        }
        out
    }
}

// --- callbacks ------------------------------------------------------------------------

/// Reads `out.len()` elements of a line from element `first`; false when it
/// cannot. A panic in one is a read that failed, and goes no further.
pub type Reader = Box<dyn FnMut(i64, &mut [f64]) -> bool + Send>;

unsafe extern "C" fn call_reader(
    context: *mut c_void,
    first: i64,
    count: i64,
    out: *mut c_double,
) -> c_int {
    if context.is_null() || out.is_null() || count < 0 {
        return 0;
    }
    // SAFETY: `context` is the Box<Reader> set_line_reader leaked, alive until
    // release_reader; `out` holds `count` doubles.
    let reader = unsafe { &mut *context.cast::<Reader>() };
    let slice = unsafe { std::slice::from_raw_parts_mut(out, count as usize) };
    // A panic must not unwind into C.
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| reader(first, slice))).unwrap_or(false)
        as c_int
}

unsafe extern "C" fn release_reader(context: *mut c_void) {
    if !context.is_null() {
        // SAFETY: the Box set_line_reader leaked, let go exactly once by the C side.
        let reader = unsafe { Box::from_raw(context.cast::<Reader>()) };
        // What a reader holds is the host's, and may panic as it goes.
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(move || drop(reader)));
    }
}

type WidthFn = Box<dyn Fn(&str, TextRole) -> f64 + Send>;
type HeightFn = Box<dyn Fn(TextRole) -> f64 + Send>;

struct Measure {
    width: WidthFn,
    height: HeightFn,
    digits: Option<HeightFn>,
}

unsafe extern "C" fn measure_width(
    context: *mut c_void,
    text: *const c_char,
    role: i32,
) -> c_double {
    // SAFETY: `context` is the figure's Box<Measure>, alive while the figure
    // holds it; `text` is a NUL-terminated string for this call.
    let measure = unsafe { &*context.cast::<Measure>() };
    let text = unsafe { CStr::from_ptr(text) }.to_string_lossy();
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        (measure.width)(&text, TextRole::of(role))
    }))
    .unwrap_or(0.0)
}

unsafe extern "C" fn measure_height(context: *mut c_void, role: i32) -> c_double {
    // SAFETY: as measure_width.
    let measure = unsafe { &*context.cast::<Measure>() };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| (measure.height)(TextRole::of(role))))
        .unwrap_or(0.0)
}

unsafe extern "C" fn measure_digits(context: *mut c_void, role: i32) -> c_double {
    // SAFETY: as measure_width.
    let measure = unsafe { &*context.cast::<Measure>() };
    let digits = || measure.digits.as_ref().map_or(0.0, |digits| digits(TextRole::of(role)));
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(digits)).unwrap_or(0.0)
}

// --- the figure --------------------------------------------------------------------------

/// A plot: lines, settings, the view, the gestures, and a [`Scene`] out.
///
/// Settings are named as a saved view names them -- `set_bool("xLog", true)`;
/// plotcore.h lists them. Not `Sync`: one thread at a time, as with any widget.
pub struct Figure {
    handle: NonNull<sys::plotcore_figure>,
    measure: Option<Box<Measure>>,
}

// SAFETY: the handle is owned outright, and everything it calls back into
// (readers, the measure) is `Send`.
unsafe impl Send for Figure {}

impl Default for Figure {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Figure {
    fn drop(&mut self) {
        // SAFETY: the figure is ours; freeing it releases its readers, and the
        // measure it calls back into is dropped only after.
        unsafe { sys::plotcore_figure_free(self.handle.as_ptr()) };
    }
}

impl Figure {
    pub fn new() -> Self {
        // SAFETY: no arguments.
        let raw = unsafe { sys::plotcore_figure_new() };
        Self { handle: NonNull::new(raw).expect("plotcore could not make a figure"), measure: None }
    }

    fn raw(&self) -> *mut sys::plotcore_figure {
        self.handle.as_ptr()
    }

    // --- lines

    /// Copy `values` in as a line; its index.
    pub fn add_line(&mut self, values: &[f64], name: &str) -> Result<i32> {
        let name = c_string(name)?;
        let mut line = 0;
        // SAFETY: `values` is read for this call only; the library copies it.
        check(unsafe {
            sys::plotcore_add_line(
                self.raw(),
                values.as_ptr(),
                values.len() as i64,
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// A line that arrives in pieces: `count` elements, appended in order and
    /// then finished. Not drawn until it is, unless the bool setting
    /// `drawArriving` is on: then what has been appended is drawn, on an x
    /// axis of the whole line.
    pub fn begin_line(&mut self, count: usize, name: &str) -> Result<i32> {
        let name = c_string(name)?;
        let mut line = 0;
        // SAFETY: plain arguments.
        check(unsafe {
            sys::plotcore_begin_line(self.raw(), count as i64, name.as_ptr(), &mut line)
        })?;
        Ok(line)
    }

    pub fn append_line(&mut self, line: i32, values: &[f64]) -> Result<()> {
        // SAFETY: as add_line.
        check(unsafe {
            sys::plotcore_append_line(self.raw(), line, values.as_ptr(), values.len() as i64)
        })
    }

    pub fn finish_line(&mut self, line: i32) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_finish_line(self.raw(), line) })
    }

    /// A line's place before its length is known: its number, and with it its
    /// settings and colour, held while the lines around it arrive. Not drawn
    /// until [`Figure::begin_reserved_line`] gives it its length.
    pub fn reserve_line(&mut self, name: &str) -> Result<i32> {
        let name = c_string(name)?;
        let mut line = 0;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_reserve_line(self.raw(), name.as_ptr(), &mut line) })?;
        Ok(line)
    }

    /// Begin the reserved line `line` at `count` elements, as
    /// [`Figure::begin_line`] would.
    pub fn begin_reserved_line(&mut self, line: i32, count: usize) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_begin_reserved_line(self.raw(), line, count as i64) })
    }

    /// Where a closer look finer than the line is held at reads from; None
    /// for nowhere. The reader is dropped when it is replaced, when the line
    /// goes, or with the figure.
    pub fn set_line_reader(&mut self, line: i32, reader: Option<Reader>) -> Result<()> {
        let Some(reader) = reader else {
            // SAFETY: a null reader clears it.
            return check(unsafe {
                sys::plotcore_set_line_reader(self.raw(), line, None, std::ptr::null_mut(), None)
            });
        };
        let context = Box::into_raw(Box::new(reader)).cast::<c_void>();
        // SAFETY: the C side owns `context` from here and gives it back to
        // release_reader exactly once -- or now, when the call fails.
        let status = unsafe {
            sys::plotcore_set_line_reader(
                self.raw(),
                line,
                Some(call_reader),
                context,
                Some(release_reader),
            )
        };
        if status != sys::PLOTCORE_OK && status != sys::PLOTCORE_ERROR_INTERNAL {
            // Refused before the reader was taken: it is still ours to let go.
            // SAFETY: not handed over.
            unsafe { release_reader(context) };
        }
        check(status)
    }

    // --- points ---------------------------------------------------------------

    /// Copy points in as a scatter, an x and a y each; its index, among the
    /// lines it is numbered with. A point whose x or y is not finite is held
    /// and never drawn.
    pub fn add_points(&mut self, x: &[f64], y: &[f64], name: &str) -> Result<i32> {
        if x.len() != y.len() {
            return Err(Error {
                status: Status::Argument,
                message: "a point is an x and a y: the two must be as long".into(),
            });
        }
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: both slices are as long as the count, and copied in the call.
        check(unsafe {
            sys::plotcore_add_points(
                self.raw(),
                x.as_ptr(),
                y.as_ptr(),
                x.len() as i64,
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// Copy points in as a path, an x and a y each, drawn as a stroke in the
    /// order given -- turning back and closing on itself as a contour does;
    /// NaN in either breaks it. Its index, among the lines. It is picked by
    /// its segments and read by its name.
    pub fn add_path(&mut self, x: &[f64], y: &[f64], name: &str) -> Result<i32> {
        if x.len() != y.len() {
            return Err(Error {
                status: Status::Argument,
                message: "a point is an x and a y: the two must be as long".into(),
            });
        }
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: both slices are as long as the count, and copied in the call.
        check(unsafe {
            sys::plotcore_add_path(
                self.raw(),
                x.as_ptr(),
                y.as_ptr(),
                x.len() as i64,
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// Copy a histogram in: a count a bin, between edges one more than the
    /// counts, finite and ascending; a NaN count draws nothing. Drawn as bars
    /// from zero, filled, with their outline, and read as a bin's edges and
    /// its count. Its index, among the lines.
    pub fn add_bins(&mut self, edges: &[f64], counts: &[f64], name: &str) -> Result<i32> {
        if !counts.is_empty() && edges.len() != counts.len() + 1 {
            return Err(Error {
                status: Status::Argument,
                message: "bins have one more edge than counts".into(),
            });
        }
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: the edges are one more than the counts, and both are copied
        // in the call.
        check(unsafe {
            sys::plotcore_add_bins(
                self.raw(),
                edges.as_ptr(),
                counts.as_ptr(),
                counts.len() as i64,
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// Copy a band in: the area between `low` and `high`, as long as each other,
    /// on the x a line has -- the index axis, the shared time base, or its own
    /// (`set_line_time`, `set_line_index_axis`). NaN in either breaks it. Drawn
    /// under every line, folded into the pane's columns, and read as the two
    /// curves at the pointer. Its index, among the lines.
    pub fn add_band(&mut self, low: &[f64], high: &[f64], name: &str) -> Result<i32> {
        if low.len() != high.len() {
            return Err(Error {
                status: Status::Argument,
                message: "a band's two curves must be as long".into(),
            });
        }
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: both slices are as long as the count, and copied in the call.
        check(unsafe {
            sys::plotcore_add_band(
                self.raw(),
                low.as_ptr(),
                high.as_ptr(),
                low.len() as i64,
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// An envelope of `lines`: a band from the least to the greatest they have
    /// in each of the pane's columns -- the fold of their folds, exact at any
    /// zoom with nothing resampled, whatever x each is on -- and, with `mean`
    /// and every one of them held whole, a stroke through the mean of what
    /// each has there: a picture of the mean, not the mean of series
    /// resampled onto one axis. It holds nothing of its own, is a band to
    /// everything that asks, and is read as the two curves and the mean. Only
    /// lines may be members; a member removed leaves it. Its index, among the
    /// lines.
    pub fn add_envelope(&mut self, lines: &[i32], name: &str, mean: bool) -> Result<i32> {
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: the slice is as long as the count, and copied in the call.
        check(unsafe {
            sys::plotcore_add_envelope(
                self.raw(),
                lines.as_ptr(),
                lines.len() as i64,
                name.as_ptr(),
                i32::from(mean),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// The lines an envelope is of, as they are numbered now; none for a line
    /// that is no envelope.
    pub fn envelope_of(&self, line: i32) -> Result<Vec<i32>> {
        let mut count = 0i64;
        // SAFETY: asked its length first, then into a buffer that long.
        check(unsafe {
            sys::plotcore_envelope_lines(self.raw(), line, std::ptr::null_mut(), 0, &mut count)
        })?;
        let mut out = vec![0i32; count.max(0) as usize];
        check(unsafe {
            sys::plotcore_envelope_lines(
                self.raw(),
                line,
                out.as_mut_ptr(),
                out.len() as i64,
                std::ptr::null_mut(),
            )
        })?;
        Ok(out)
    }

    /// Copy a map in: a value a node of the grid `x` by `y`, each axis's nodes
    /// finite and ascending, and the values along x first -- the value at
    /// (x[i], y[j]) is values[j * x.len() + i], a row a y -- NaN for none.
    /// Drawn as an image of tiles round the nodes, coloured through the colour
    /// axis, and read as the value under the pointer. Its index, among the
    /// lines.
    pub fn add_grid(&mut self, x: &[f64], y: &[f64], values: &[f64], name: &str) -> Result<i32> {
        grid_fits(x, y, values)?;
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: each slice is as long as its count, and copied in the call.
        check(unsafe {
            sys::plotcore_add_grid(
                self.raw(),
                x.as_ptr(),
                x.len() as i64,
                y.as_ptr(),
                y.len() as i64,
                values.as_ptr(),
                name.as_ptr(),
                &mut line,
            )
        })?;
        Ok(line)
    }

    /// The map `line` in place, other nodes and values -- as a finer map
    /// replaces a coarser one, in the same view. A mask that no longer fits is
    /// dropped.
    pub fn set_grid(&mut self, line: i32, x: &[f64], y: &[f64], values: &[f64]) -> Result<()> {
        grid_fits(x, y, values)?;
        // SAFETY: each slice is as long as its count, and copied in the call.
        check(unsafe {
            sys::plotcore_set_grid(
                self.raw(),
                line,
                x.as_ptr(),
                x.len() as i64,
                y.as_ptr(),
                y.len() as i64,
                values.as_ptr(),
            )
        })
    }

    /// Veil the tiles of the map `line` that `mask` marks, a flag a value, in
    /// `colour` -- or hatch them in it -- as where a model extrapolates is
    /// veiled; `None` clears it.
    pub fn set_grid_mask(
        &mut self,
        line: i32,
        mask: Option<&[bool]>,
        colour: Rgba,
        hatch: bool,
    ) -> Result<()> {
        let bytes: Vec<u8> =
            mask.map_or_else(Vec::new, |m| m.iter().map(|&d| u8::from(d)).collect());
        let pointer = if mask.is_some() { bytes.as_ptr() } else { std::ptr::null() };
        // SAFETY: copied.
        check(unsafe {
            sys::plotcore_set_grid_mask(
                self.raw(),
                line,
                pointer,
                bytes.len() as i64,
                colour.into(),
                i32::from(hatch),
            )
        })
    }

    /// A scatter that arrives in pieces: `append_points`, then `finish_line`.
    pub fn begin_points(&mut self, count: usize, name: &str) -> Result<i32> {
        let name = c_string(name)?;
        let mut line = -1;
        // SAFETY: plain values and a string that outlives the call.
        check(unsafe {
            sys::plotcore_begin_points(self.raw(), count as i64, name.as_ptr(), &mut line)
        })?;
        Ok(line)
    }

    pub fn append_points(&mut self, line: i32, x: &[f64], y: &[f64]) -> Result<()> {
        if x.len() != y.len() {
            return Err(Error {
                status: Status::Argument,
                message: "a point is an x and a y: the two must be as long".into(),
            });
        }
        // SAFETY: both slices are as long as the count, and copied in the call.
        check(unsafe {
            sys::plotcore_append_points(self.raw(), line, x.as_ptr(), y.as_ptr(), x.len() as i64)
        })
    }

    /// What each point is coloured by, through the colour axis; None clears them.
    pub fn set_point_values(&mut self, line: i32, values: Option<&[f64]>) -> Result<()> {
        let (pointer, count) = values.map_or((std::ptr::null(), 0), |v| (v.as_ptr(), v.len()));
        // SAFETY: `count` values at `pointer`, copied in the call.
        check(unsafe { sys::plotcore_set_point_values(self.raw(), line, pointer, count as i64) })
    }

    /// Each point's own colour -- red, green, blue and alpha, not premultiplied
    /// -- which beats its value; None clears them.
    pub fn set_point_colours(&mut self, line: i32, colours: Option<&[[u8; 4]]>) -> Result<()> {
        let (pointer, count) =
            colours.map_or((std::ptr::null(), 0), |c| (c.as_ptr().cast::<u8>(), c.len()));
        // SAFETY: `count` colours of four bytes at `pointer`, copied in the call.
        check(unsafe { sys::plotcore_set_point_colours(self.raw(), line, pointer, count as i64) })
    }

    /// A label a point, drawn beside it -- the point drawn on top labelled
    /// first, and a label that would overlap one drawn already left out. An
    /// empty label labels its point with nothing; none clears them.
    pub fn set_point_labels(&mut self, line: i32, labels: &[&str]) -> Result<()> {
        let kept = labels.iter().map(|label| c_string(label)).collect::<Result<Vec<_>>>()?;
        let pointers: Vec<*const c_char> = kept.iter().map(|label| label.as_ptr()).collect();
        let (pointer, count) = if pointers.is_empty() {
            (std::ptr::null(), 0)
        } else {
            (pointers.as_ptr(), pointers.len())
        };
        // SAFETY: `count` strings at `pointer`, copied in the call; `kept` holds
        // them until it returns.
        check(unsafe { sys::plotcore_set_point_labels(self.raw(), line, pointer, count as i64) })
    }

    /// A line, or a scatter's points.
    pub fn line_kind(&self, line: i32) -> LineKind {
        // SAFETY: a read of the figure.
        LineKind::of(unsafe { sys::plotcore_line_kind(self.raw(), line) })
    }

    /// What is under (`x`, `y`): the scatter's point whose dot covers it, the
    /// last drawn of any, or else the point or sample nearest it within `reach`
    /// pixels. `points_only` asks of the scatters alone.
    pub fn point_at(&mut self, x: f64, y: f64, reach: f64, points_only: bool) -> Option<Picked> {
        let mut picked = sys::plotcore_picked::default();
        // SAFETY: plain values and a structure to fill.
        let found = unsafe {
            sys::plotcore_point_at(self.raw(), x, y, reach, points_only as i32, &mut picked)
        };
        (found != 0).then_some(Picked {
            line: picked.line,
            element: picked.element,
            x: picked.x,
            y: picked.y,
        })
    }

    /// A scatter's selected points, by element, ascending.
    pub fn selection(&self, line: i32) -> Result<Vec<i64>> {
        let mut count = 0i64;
        // SAFETY: asked its length first, then into a buffer that long.
        check(unsafe {
            sys::plotcore_get_selection(self.raw(), line, std::ptr::null_mut(), 0, &mut count)
        })?;
        let mut out = vec![0i64; count.max(0) as usize];
        check(unsafe {
            sys::plotcore_get_selection(
                self.raw(),
                line,
                out.as_mut_ptr(),
                out.len() as i64,
                std::ptr::null_mut(),
            )
        })?;
        Ok(out)
    }

    /// The points of every scatter in the box between two pane pixels, as
    /// drawn now: (line, element), by line and each line's ascending. What a
    /// band with Shift would select.
    pub fn points_in(&mut self, x0: f64, y0: f64, x1: f64, y1: f64) -> Result<Vec<(i32, i64)>> {
        let mut count = 0i64;
        let none = (std::ptr::null_mut(), std::ptr::null_mut());
        // SAFETY: asked its length first, then into two buffers that long.
        check(unsafe {
            sys::plotcore_points_in(self.raw(), x0, y0, x1, y1, none.0, none.1, 0, &mut count)
        })?;
        let n = count.max(0) as usize;
        let mut lines = vec![0i32; n];
        let mut elements = vec![0i64; n];
        check(unsafe {
            sys::plotcore_points_in(
                self.raw(),
                x0,
                y0,
                x1,
                y1,
                lines.as_mut_ptr(),
                elements.as_mut_ptr(),
                n as i64,
                std::ptr::null_mut(),
            )
        })?;
        Ok(lines.into_iter().zip(elements).collect())
    }

    pub fn set_selection(&mut self, line: i32, elements: &[i64]) -> Result<()> {
        // SAFETY: `elements` is as long as the count, copied in the call.
        check(unsafe {
            sys::plotcore_set_selection(self.raw(), line, elements.as_ptr(), elements.len() as i64)
        })
    }

    pub fn clear_selection(&mut self) -> Result<()> {
        // SAFETY: a call on the figure.
        check(unsafe { sys::plotcore_clear_selection(self.raw()) })
    }

    /// Counts every change of any selection: compare it to know whether to ask
    /// again.
    pub fn selection_version(&self) -> u64 {
        // SAFETY: a read of the figure.
        unsafe { sys::plotcore_selection_version(self.raw()) }
    }

    pub fn remove_line(&mut self, line: i32) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_remove_line(self.raw(), line) })
    }

    pub fn clear(&mut self) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_clear(self.raw()) })
    }

    pub fn line_count(&self) -> i32 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_count(self.raw()) }
    }

    pub fn line_length(&self, line: i32) -> i64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_length(self.raw(), line) }
    }

    pub fn line_name(&self, line: i32) -> Result<String> {
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_get_line_name(self.raw(), line, buffer, capacity, length)
        })
    }

    pub fn set_line_name(&mut self, line: i32, name: &str) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_line_name(self.raw(), line, name.as_ptr()) })
    }

    /// Whether a line streamed in has finished arriving.
    pub fn line_ready(&self, line: i32) -> bool {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_ready(self.raw(), line) == 1 }
    }

    pub fn line_has_time(&self, line: i32) -> bool {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_has_time(self.raw(), line) == 1 }
    }

    /// Whether stretches of the line are drawn dashed (`set_line_dashed`).
    pub fn line_has_dashes(&self, line: i32) -> bool {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_has_dashes(self.raw(), line) == 1 }
    }

    /// The smallest and largest finite value of a line.
    pub fn line_extent(&self, line: i32) -> Result<(f64, f64)> {
        let (mut low, mut high) = (0.0, 0.0);
        // SAFETY: two out-parameters.
        check(unsafe { sys::plotcore_line_extent(self.raw(), line, &mut low, &mut high) })?;
        Ok((low, high))
    }

    /// The finest bucket a line is held at; one is every element.
    pub fn line_base_bucket(&self, line: i32) -> i64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_line_base_bucket(self.raw(), line) }
    }

    // --- x

    /// The x of element i of a line with no time: start + i * step.
    pub fn set_index_axis(&mut self, start: f64, step: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_index_axis(self.raw(), start, step) })
    }

    /// A time base every line without its own is drawn against; None for none.
    pub fn set_time(&mut self, times: Option<&[f64]>) -> Result<()> {
        let (pointer, count) =
            times.map_or((std::ptr::null(), 0), |t| (t.as_ptr(), t.len() as i64));
        // SAFETY: copied.
        check(unsafe { sys::plotcore_set_time(self.raw(), pointer, count) })
    }

    /// Drawn x = x * x_factor + x_offset, drawn y = y * y_factor + y_offset.
    /// The axis window stays. `x_factor` of 0 is refused.
    pub fn set_line_transform(
        &mut self,
        line: i32,
        x_factor: f64,
        x_offset: f64,
        y_factor: f64,
        y_offset: f64,
    ) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe {
            sys::plotcore_set_line_transform(
                self.raw(),
                line,
                x_factor,
                x_offset,
                y_factor,
                y_offset,
            )
        })
    }

    /// A line's own time base, which beats the shared one.
    pub fn set_line_time(&mut self, line: i32, times: Option<&[f64]>) -> Result<()> {
        let (pointer, count) =
            times.map_or((std::ptr::null(), 0), |t| (t.as_ptr(), t.len() as i64));
        // SAFETY: copied.
        check(unsafe { sys::plotcore_set_line_time(self.raw(), line, pointer, count) })
    }

    /// A line's own time base of `count` elements, read through `reader`
    /// rather than handed over, so that neither side holds it whole on the
    /// way in. It is read once, in pieces, during this call, and held in
    /// stretches while they fit in half the line's share of the budget; past
    /// that as every stride-th element, the reader kept to read the elements
    /// between, those under the run drawn. A reader that fails is an error,
    /// the line as it was; the reader is dropped when the time is set again,
    /// when the line goes, or with the figure. None, or a count of 0, is no
    /// time of its own.
    pub fn set_line_time_reader(
        &mut self,
        line: i32,
        count: usize,
        reader: Option<Reader>,
    ) -> Result<()> {
        let reader = match reader {
            Some(reader) if count > 0 => reader,
            _ => {
                // SAFETY: a null reader clears it.
                return check(unsafe {
                    sys::plotcore_set_line_time_reader(
                        self.raw(),
                        line,
                        0,
                        None,
                        std::ptr::null_mut(),
                        None,
                    )
                });
            }
        };
        let context = Box::into_raw(Box::new(reader)).cast::<c_void>();
        // SAFETY: the C side owns `context` from here and gives it back to
        // release_reader exactly once -- or now, when the call fails.
        let status = unsafe {
            sys::plotcore_set_line_time_reader(
                self.raw(),
                line,
                count as i64,
                Some(call_reader),
                context,
                Some(release_reader),
            )
        };
        if status != sys::PLOTCORE_OK && status != sys::PLOTCORE_ERROR_INTERNAL {
            // Refused before the reader was taken: it is still ours to let go.
            // SAFETY: not handed over.
            unsafe { release_reader(context) };
        }
        check(status)
    }

    /// A line's own index axis, x = start + i * step, which beats the shared
    /// time base and index axis and costs nothing. A line's own time, or
    /// `set_line_time(line, None)`, puts it back on the shared axes.
    pub fn set_line_index_axis(&mut self, line: i32, start: f64, step: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_line_index_axis(self.raw(), line, start, step) })
    }

    /// Number an axis with the host's words instead of its own: a tick and a
    /// grid rule at each value in view, written as its label -- the parallel
    /// coordinates' axis per parameter. No values put the axis's own numbers
    /// back.
    pub fn set_ticks(&mut self, axis: Axis, values: &[f64], labels: &[&str]) -> Result<()> {
        if values.len() != labels.len() {
            return Err(Error {
                status: Status::Argument,
                message: "an axis's ticks need a label each".into(),
            });
        }
        let kept = labels.iter().map(|label| c_string(label)).collect::<Result<Vec<_>>>()?;
        let pointers: Vec<*const c_char> = kept.iter().map(|label| label.as_ptr()).collect();
        let axis = match axis {
            Axis::X => 0,
            Axis::Y => 1,
        };
        // SAFETY: the values and labels are read for this call only, and the
        // labels outlive it in `kept`.
        check(unsafe {
            sys::plotcore_set_ticks(
                self.raw(),
                axis,
                values.as_ptr(),
                pointers.as_ptr(),
                values.len() as i64,
            )
        })
    }

    /// What `axis` of this figure would be numbered at if it ran `low` to
    /// `high` over `extent` pixels, each value with what it is written as: for
    /// a host that draws a second axis beside the figure -- an overview of all
    /// of x under a pane that shows some of it -- and wants the two ruled and
    /// written alike.
    pub fn ticks_between(
        &self,
        axis: Axis,
        low: f64,
        high: f64,
        extent: f64,
    ) -> Result<Vec<(f64, String)>> {
        let axis = axis as i32;
        let mut count = 0;
        // SAFETY: no room is claimed, and one out-parameter.
        check(unsafe {
            sys::plotcore_ticks_between(
                self.raw(),
                axis,
                low,
                high,
                extent,
                std::ptr::null_mut(),
                0,
                &mut count,
            )
        })?;
        let mut values = vec![0.0; count.max(0) as usize];
        // SAFETY: room for as many values as there are.
        check(unsafe {
            sys::plotcore_ticks_between(
                self.raw(),
                axis,
                low,
                high,
                extent,
                values.as_mut_ptr(),
                count,
                &mut count,
            )
        })?;
        let mut ticks = Vec::with_capacity(values.len());
        for (tick, value) in values.into_iter().enumerate() {
            // SAFETY: the buffer is the length copied asks for.
            let text = copied(|buffer, capacity, length| unsafe {
                sys::plotcore_tick_text(
                    self.raw(),
                    axis,
                    low,
                    high,
                    extent,
                    tick as i64,
                    buffer,
                    capacity,
                    length,
                )
            })?;
            ticks.push((value, text));
        }
        Ok(ticks)
    }

    /// `value` as an axis running `low` to `high` writes one between its ticks.
    pub fn axis_text(&self, axis: Axis, value: f64, low: f64, high: f64) -> Result<String> {
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_axis_text(
                self.raw(),
                axis as i32,
                value,
                low,
                high,
                buffer,
                capacity,
                length,
            )
        })
    }

    // --- references, in the data's units ------------------------------------

    /// A rule across the pane at `value` on `axis`, at any zoom, on a
    /// logarithmic axis as on a linear one, with `label` beside it at the
    /// pane's edge. Like every reference it is no line -- no legend row, no
    /// picking, no reading, no part of a view's state -- and it keeps the
    /// number returned until it is removed.
    pub fn add_rule(&mut self, axis: Axis, value: f64, label: &str) -> Result<i32> {
        let label = c_string(label)?;
        let axis = match axis {
            Axis::X => 0,
            Axis::Y => 1,
        };
        let mut id = 0;
        // SAFETY: the label is read for this call only.
        check(unsafe { sys::plotcore_add_rule(self.raw(), axis, value, label.as_ptr(), &mut id) })?;
        Ok(id)
    }

    /// y = y0 + slope (x - x0) across the pane: y = x is the parity plot's.
    pub fn add_slope(&mut self, x0: f64, y0: f64, slope: f64, label: &str) -> Result<i32> {
        let label = c_string(label)?;
        let mut id = 0;
        // SAFETY: the label is read for this call only.
        check(unsafe {
            sys::plotcore_add_slope(self.raw(), x0, y0, slope, label.as_ptr(), &mut id)
        })?;
        Ok(id)
    }

    /// A box from x0 to x1 and y0 to y1. A corner at an infinity leaves it
    /// open on that side, its edge there undrawn.
    pub fn add_box(&mut self, x: [f64; 2], y: [f64; 2], label: &str) -> Result<i32> {
        let label = c_string(label)?;
        let mut id = 0;
        // SAFETY: the label is read for this call only.
        check(unsafe {
            sys::plotcore_add_box(self.raw(), x[0], x[1], y[0], y[1], label.as_ptr(), &mut id)
        })?;
        Ok(id)
    }

    /// Text at (x, y) in the data's units, moving with the data.
    pub fn add_text(&mut self, x: f64, y: f64, text: &str) -> Result<i32> {
        let text = c_string(text)?;
        let mut id = 0;
        // SAFETY: the text is read for this call only.
        check(unsafe { sys::plotcore_add_text(self.raw(), x, y, text.as_ptr(), &mut id) })?;
        Ok(id)
    }

    /// A marker at (x, y) in the data's units, with its label beside it, or
    /// with `tag` on a ground of its own where there is room for it.
    pub fn add_point(&mut self, x: f64, y: f64, label: &str) -> Result<i32> {
        let label = c_string(label)?;
        let mut id = 0;
        // SAFETY: the label is read for this call only.
        check(unsafe { sys::plotcore_add_point(self.raw(), x, y, label.as_ptr(), &mut id) })?;
        Ok(id)
    }

    /// The reference under (`px`, `py`), within `reach` of its mark, and which
    /// part of it: a tag before a mark, a mark before the inside of a box, and
    /// of two marks the nearer. Tags are where the last scene has them.
    pub fn reference_at(&mut self, px: f64, py: f64, reach: f64) -> Option<(i32, ReferencePart)> {
        let (mut id, mut part) = (-1, 0);
        // SAFETY: plain arguments, written to for this call only.
        let status =
            unsafe { sys::plotcore_reference_at(self.raw(), px, py, reach, &mut id, &mut part) };
        check(status).ok()?;
        let part = match part {
            0 => ReferencePart::Tag,
            1 => ReferencePart::Mark,
            _ => ReferencePart::Inside,
        };
        (id >= 0).then_some((id, part))
    }

    /// A reference's settings by name: `inFit`, `over`, `markerFilled`, and
    /// `tag`, its label on a ground of its own at a place nothing else is on,
    /// left out where there is none.
    pub fn set_reference_bool(&mut self, id: i32, name: &str, value: bool) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe {
            sys::plotcore_set_reference_bool(self.raw(), id, name.as_ptr(), i32::from(value))
        })
    }

    /// `x0`, `y0`, `x1`, `y1`, `slope`, `width`, `markerSize` and
    /// `labelWidth` (0 for the style's), and `line`, the line whose axes it is
    /// read on (-1 for the common ones).
    pub fn set_reference_number(&mut self, id: i32, name: &str, value: f64) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_reference_number(self.raw(), id, name.as_ptr(), value) })
    }

    /// `label`, `note` (after a tag's label), `dash` (solid, dashed, dotted),
    /// `marker` (a point's, as a line's), and `across` and `down` (start,
    /// middle, end: how a text stands on its place).
    pub fn set_reference_text(&mut self, id: i32, name: &str, value: &str) -> Result<()> {
        let (name, value) = (c_string(name)?, c_string(value)?);
        // SAFETY: plain arguments.
        check(unsafe {
            sys::plotcore_set_reference_text(self.raw(), id, name.as_ptr(), value.as_ptr())
        })
    }

    /// `colour`, None for the faint ink; `fill`, a box's inside; `ground` and
    /// `ink`, a tag's, None for `colour` and for what is read on it.
    pub fn set_reference_colour(&mut self, id: i32, name: &str, value: Option<Rgba>) -> Result<()> {
        let name = c_string(name)?;
        let value = value.map_or(
            sys::plotcore_rgba { red: 0.0, green: 0.0, blue: 0.0, alpha: -1.0 },
            Into::into,
        );
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_reference_colour(self.raw(), id, name.as_ptr(), value) })
    }

    pub fn remove_reference(&mut self, id: i32) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_remove_reference(self.raw(), id) })
    }

    pub fn clear_references(&mut self) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_clear_references(self.raw()) })
    }

    /// Draw a line dashed where `flags` is true, one an element and as many
    /// as the line has -- or none, to draw it whole again. A segment is
    /// dashed when both its ends are flagged, in the line's `dash`.
    pub fn set_line_dashed(&mut self, line: i32, flags: Option<&[bool]>) -> Result<()> {
        let bytes: Vec<u8> =
            flags.map_or_else(Vec::new, |f| f.iter().map(|&d| u8::from(d)).collect());
        let pointer = if flags.is_some() { bytes.as_ptr() } else { std::ptr::null() };
        // SAFETY: copied.
        check(unsafe {
            sys::plotcore_set_line_dashed(self.raw(), line, pointer, bytes.len() as i64)
        })
    }

    // --- holding

    pub fn set_appetite(&mut self, appetite: Appetite) -> Result<()> {
        let raw = match appetite {
            Appetite::Low => sys::PLOTCORE_APPETITE_LOW,
            Appetite::Medium => sys::PLOTCORE_APPETITE_MEDIUM,
            Appetite::Greedy => sys::PLOTCORE_APPETITE_GREEDY,
        };
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_appetite(self.raw(), raw) })
    }

    /// Pin what the lines may hold; zero goes back to the appetite.
    pub fn set_budget_bytes(&mut self, bytes: i64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_budget_bytes(self.raw(), bytes) })
    }

    pub fn budget_bytes(&self) -> i64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_budget_bytes(self.raw()) }
    }

    pub fn held_bytes(&self) -> i64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_held_bytes(self.raw()) }
    }

    /// A number that changes whenever a scene asked for now could differ from
    /// one asked for before, and stays put while nothing has changed: a host
    /// that keeps what it painted paints it again while this is what it was,
    /// and asks for no scene.
    pub fn generation(&self) -> u64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_generation(self.raw()) }
    }

    /// The same for the lines alone: everything but the pointer.
    pub fn lines_generation(&self) -> u64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_lines_generation(self.raw()) }
    }

    /// How many times the lines have been drawn.
    pub fn lines_drawn(&self) -> i64 {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_lines_drawn(self.raw()) }
    }

    // --- settings

    pub fn set_bool(&mut self, name: &str, value: bool) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_bool(self.raw(), name.as_ptr(), value as i32) })
    }

    pub fn set_number(&mut self, name: &str, value: f64) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_number(self.raw(), name.as_ptr(), value) })
    }

    pub fn set_text(&mut self, name: &str, value: &str) -> Result<()> {
        let (name, value) = (c_string(name)?, c_string(value)?);
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_text(self.raw(), name.as_ptr(), value.as_ptr()) })
    }

    /// A colour by name. `colourMissing`, `groundColour`, `paneColour`,
    /// `bandFillColour`, `bandEdgeColour`, `readoutGroundColour` and
    /// `readoutInkColour` take an alpha below 0 for none -- the faint ink, the
    /// figure's ground for the pane, the theme's for the rest -- and answer so
    /// in `get_colour`.
    pub fn set_colour(&mut self, name: &str, value: Rgba) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_colour(self.raw(), name.as_ptr(), value.into()) })
    }

    pub fn get_bool(&self, name: &str) -> Result<bool> {
        let name = c_string(name)?;
        let mut value = 0;
        // SAFETY: one out-parameter.
        check(unsafe { sys::plotcore_get_bool(self.raw(), name.as_ptr(), &mut value) })?;
        Ok(value != 0)
    }

    pub fn get_number(&self, name: &str) -> Result<f64> {
        let name = c_string(name)?;
        let mut value = 0.0;
        // SAFETY: one out-parameter.
        check(unsafe { sys::plotcore_get_number(self.raw(), name.as_ptr(), &mut value) })?;
        Ok(value)
    }

    pub fn get_text(&self, name: &str) -> Result<String> {
        let name = c_string(name)?;
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_get_text(self.raw(), name.as_ptr(), buffer, capacity, length)
        })
    }

    pub fn get_colour(&self, name: &str) -> Result<Rgba> {
        let name = c_string(name)?;
        let mut value = sys::plotcore_rgba::default();
        // SAFETY: one out-parameter.
        check(unsafe { sys::plotcore_get_colour(self.raw(), name.as_ptr(), &mut value) })?;
        Ok(value.into())
    }

    pub fn set_line_bool(&mut self, line: i32, name: &str, value: bool) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_line_bool(self.raw(), line, name.as_ptr(), value as i32) })
    }

    pub fn set_line_number(&mut self, line: i32, name: &str, value: f64) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_line_number(self.raw(), line, name.as_ptr(), value) })
    }

    pub fn set_line_text(&mut self, line: i32, name: &str, value: &str) -> Result<()> {
        let (name, value) = (c_string(name)?, c_string(value)?);
        // SAFETY: plain arguments.
        check(unsafe {
            sys::plotcore_set_line_text(self.raw(), line, name.as_ptr(), value.as_ptr())
        })
    }

    /// A colour of its own over whatever cycle is in force, or None for the
    /// cycle's.
    pub fn set_line_colour(&mut self, line: i32, colour: Option<Rgba>) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe {
            match colour {
                Some(c) => sys::plotcore_set_line_colour(self.raw(), line, c.into()),
                None => sys::plotcore_clear_line_colour(self.raw(), line),
            }
        })
    }

    /// Colour a line by what it is at: in each of these colours where it is at
    /// its value, mixed in a straight line up the pane from one to the next and
    /// the first's and the last's past them. The values must be finite and rise;
    /// none draws it in one colour again. The setting `valueBar` shows them
    /// beside the numbers of the line's axis.
    pub fn set_line_value_colours(&mut self, line: i32, colours: &[(f64, Rgba)]) -> Result<()> {
        let values: Vec<f64> = colours.iter().map(|(value, _)| *value).collect();
        let inks: Vec<sys::plotcore_rgba> = colours.iter().map(|(_, ink)| (*ink).into()).collect();
        // SAFETY: copied, as many of each as said.
        check(unsafe {
            sys::plotcore_set_line_value_colours(
                self.raw(),
                line,
                values.as_ptr(),
                inks.as_ptr(),
                colours.len() as i64,
            )
        })
    }

    pub fn line_value_colours(&self, line: i32) -> Vec<(f64, Rgba)> {
        let none = std::ptr::null_mut();
        // SAFETY: asked how many without room for any.
        let count = unsafe {
            sys::plotcore_line_value_colours(self.raw(), line, none, std::ptr::null_mut(), 0)
        };
        let mut values = vec![0.0; count as usize];
        let mut inks = vec![sys::plotcore_rgba::default(); count as usize];
        // SAFETY: room for as many of each as said.
        unsafe {
            sys::plotcore_line_value_colours(
                self.raw(),
                line,
                values.as_mut_ptr(),
                inks.as_mut_ptr(),
                count,
            )
        };
        values.into_iter().zip(inks.into_iter().map(Rgba::from)).collect()
    }

    /// A ramp of the host's own for the colour axis, in place of the one
    /// `colourMap` names: these colours, evenly apart along it. None gives it
    /// back to `colourMap`.
    pub fn set_colour_stops(&mut self, colours: &[Rgba]) -> Result<()> {
        let inks: Vec<sys::plotcore_rgba> = colours.iter().map(|&ink| ink.into()).collect();
        // SAFETY: copied, as many as said.
        check(unsafe {
            sys::plotcore_set_colour_stops(self.raw(), inks.as_ptr(), inks.len() as i64)
        })
    }

    pub fn colour_stops(&self) -> Vec<Rgba> {
        // SAFETY: asked how many without room for any, then with room for as many.
        let count = unsafe { sys::plotcore_colour_stops(self.raw(), std::ptr::null_mut(), 0) };
        let mut inks = vec![sys::plotcore_rgba::default(); count as usize];
        unsafe { sys::plotcore_colour_stops(self.raw(), inks.as_mut_ptr(), count) };
        inks.into_iter().map(Rgba::from).collect()
    }

    /// An edge around a line's stroke, so much wider to either side of it, or
    /// none.
    pub fn set_line_casing(&mut self, line: i32, casing: Option<(Rgba, f64)>) -> Result<()> {
        let (colour, width) = casing.unwrap_or((Rgba::new(0.0, 0.0, 0.0, 0.0), 0.0));
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_line_casing(self.raw(), line, colour.into()) })?;
        self.set_line_number(line, "casingWidth", width)
    }

    pub fn line_bool(&self, line: i32, name: &str) -> Result<bool> {
        let name = c_string(name)?;
        let mut value = 0;
        // SAFETY: one out-parameter.
        check(unsafe { sys::plotcore_get_line_bool(self.raw(), line, name.as_ptr(), &mut value) })?;
        Ok(value != 0)
    }

    pub fn line_number(&self, line: i32, name: &str) -> Result<f64> {
        let name = c_string(name)?;
        let mut value = 0.0;
        // SAFETY: one out-parameter.
        check(unsafe {
            sys::plotcore_get_line_number(self.raw(), line, name.as_ptr(), &mut value)
        })?;
        Ok(value)
    }

    pub fn line_text(&self, line: i32, name: &str) -> Result<String> {
        let name = c_string(name)?;
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_get_line_text(self.raw(), line, name.as_ptr(), buffer, capacity, length)
        })
    }

    pub fn line_colour(&self, line: i32) -> Result<Option<Rgba>> {
        let mut has = 0;
        let mut value = sys::plotcore_rgba::default();
        // SAFETY: two out-parameters.
        check(unsafe { sys::plotcore_get_line_colour(self.raw(), line, &mut has, &mut value) })?;
        Ok((has != 0).then(|| value.into()))
    }

    /// One of the frame's measurements, by name: `tickPixels`, `gapS`, ...
    pub fn set_style(&mut self, name: &str, value: f64) -> Result<()> {
        let name = c_string(name)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_style(self.raw(), name.as_ptr(), value) })
    }

    pub fn style(&self, name: &str) -> Result<f64> {
        self.get_number(name)
    }

    /// How the host measures text, in pane pixels; None for an approximation
    /// that needs no font.
    pub fn set_text_measure(&mut self, measure: Option<(WidthFn, HeightFn)>) -> Result<()> {
        let Some((width, height)) = measure else {
            // SAFETY: a null measure goes back to the approximation; the old
            // one is dropped only once the library has stopped holding it,
            // which it has not where it refused.
            check(unsafe {
                sys::plotcore_set_text_measure(self.raw(), None, None, std::ptr::null_mut())
            })?;
            self.measure = None;
            return Ok(());
        };
        self.measured_by(Measure { width, height, digits: None })
    }

    /// The same with how tall a digit is in each role, which is less than the
    /// line it is on: how close the numbers up an axis can be. Without it it
    /// is taken for three fifths of the line.
    pub fn set_text_measure_digits(
        &mut self,
        width: WidthFn,
        height: HeightFn,
        digits: HeightFn,
    ) -> Result<()> {
        self.measured_by(Measure { width, height, digits: Some(digits) })
    }

    fn measured_by(&mut self, measure: Measure) -> Result<()> {
        let digits: sys::plotcore_text_height =
            if measure.digits.is_some() { Some(measure_digits) } else { None };
        let boxed = Box::new(measure);
        let context = std::ptr::from_ref::<Measure>(&boxed).cast_mut().cast::<c_void>();
        // SAFETY: the Box is held by the figure, so its address outlives every
        // call the library makes with it.
        let status = unsafe {
            sys::plotcore_set_text_measure_digits(
                self.raw(),
                Some(measure_width),
                Some(measure_height),
                digits,
                context,
            )
        };
        if status == sys::PLOTCORE_OK {
            self.measure = Some(boxed);
        }
        check(status)
    }

    // --- the pane and the gestures, in pane pixels with y down

    pub fn set_size(&mut self, width: f64, height: f64, pixel_ratio: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_size(self.raw(), width, height, pixel_ratio) })
    }

    /// `angle_delta` in eighths of a degree: 120 is one notch. Shift zooms
    /// across the pane, Control up it; the setting `zoomModifiers` `keycaps`
    /// reads the axes off the keycaps, so Shift zooms data y and Control
    /// data x. Alt and Control scale the line under the pointer.
    pub fn wheel(&mut self, x: f64, y: f64, angle_delta: f64, modifiers: Modifiers) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_wheel(self.raw(), x, y, angle_delta, modifiers.0) })
    }

    pub fn press(&mut self, x: f64, y: f64, button: Button, modifiers: Modifiers) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_press(self.raw(), x, y, button.raw(), modifiers.0) })
    }

    pub fn move_to(&mut self, x: f64, y: f64, modifiers: Modifiers) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_move(self.raw(), x, y, modifiers.0) })
    }

    pub fn release(&mut self, x: f64, y: f64, button: Button, modifiers: Modifiers) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_release(self.raw(), x, y, button.raw(), modifiers.0) })
    }

    pub fn double_click(&mut self, x: f64, y: f64, button: Button) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_double_click(self.raw(), x, y, button.raw()) })
    }

    pub fn hover(&mut self, x: f64, y: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_hover(self.raw(), x, y) })
    }

    pub fn leave(&mut self) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_leave(self.raw()) })
    }

    pub fn reset_view(&mut self) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_reset_view(self.raw()) })
    }

    /// The window named in values, clipped to what the axes can draw -- or,
    /// while `viewAsStated` is on, as it was stated.
    pub fn set_view(&mut self, x0: f64, x1: f64, y0: f64, y1: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_view(self.raw(), x0, x1, y0, y1) })
    }

    /// x0, x1, y0, y1.
    pub fn view(&self) -> [f64; 4] {
        let mut v = [0.0; 4];
        let [x0, x1, y0, y1] = &mut v;
        // SAFETY: four out-parameters.
        unsafe { sys::plotcore_view(self.raw(), x0, x1, y0, y1) };
        v
    }

    /// A window of x, with y fitted to what the lines on the common axis hold
    /// inside it; y is left as it was when nothing lies there.
    pub fn set_x_view(&mut self, x0: f64, x1: f64) -> Result<()> {
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_set_x_view(self.raw(), x0, x1) })
    }

    /// How far the view is zoomed in on x and on y: 1 is not at all.
    pub fn zoom(&self) -> [f64; 2] {
        let mut v = [1.0; 2];
        let [x, y] = &mut v;
        // SAFETY: two out-parameters.
        unsafe { sys::plotcore_zoom(self.raw(), x, y) };
        v
    }

    /// Whether a wheel turned with these keys held is the figure's, or the
    /// page's around it (the setting `wheelZoom`), which a host leaves it to.
    pub fn takes_wheel(&self, modifiers: Modifiers) -> bool {
        // SAFETY: plain arguments.
        unsafe { sys::plotcore_takes_wheel(self.raw(), modifiers.0) != 0 }
    }

    /// The windows a line is seen through, as `view` says the common ones: of
    /// its own axes where it is on such (`ownXAxis`, `ownAxis`). Nothing for a
    /// line not drawn.
    pub fn line_view(&mut self, line: i32) -> Option<[f64; 4]> {
        let mut view = [0.0; 4];
        // SAFETY: plain arguments and room for the four numbers.
        let found = unsafe { sys::plotcore_line_view(self.raw(), line, view.as_mut_ptr()) };
        (found != 0).then_some(view)
    }

    /// The value under the pane pixel (x, y), through the axes as drawn or
    /// through `line`'s own window; nothing for a line not drawn.
    pub fn data_at(&mut self, x: f64, y: f64, line: Option<i32>) -> Option<[f64; 2]> {
        let mut v = [0.0; 2];
        let [vx, vy] = &mut v;
        // SAFETY: plain arguments and two out-parameters.
        let found = unsafe { sys::plotcore_data_at(self.raw(), x, y, line.unwrap_or(-1), vx, vy) };
        (found != 0).then_some(v)
    }

    /// Where the value (x, y) is drawn, in pane pixels: the inverse of
    /// `data_at`. Nothing where a logarithmic axis has no place for it.
    pub fn pixel_at(&mut self, x: f64, y: f64, line: Option<i32>) -> Option<[f64; 2]> {
        let mut v = [0.0; 2];
        let [px, py] = &mut v;
        // SAFETY: plain arguments and two out-parameters.
        let found = unsafe { sys::plotcore_pixel_at(self.raw(), x, y, line.unwrap_or(-1), px, py) };
        (found != 0).then_some(v)
    }

    /// The line drawn nearest (x, y) within `reach` pixels.
    pub fn line_at(&mut self, x: f64, y: f64, reach: f64) -> Option<i32> {
        // SAFETY: plain arguments.
        let found = unsafe { sys::plotcore_line_at(self.raw(), x, y, reach) };
        (found >= 0).then_some(found)
    }

    // --- a view, written down

    /// The settings, every line's settings and the window, as JSON.
    pub fn state(&self) -> Result<String> {
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_state(self.raw(), buffer, capacity, length)
        })
    }

    /// The settings and the window without the lines' settings: the view a
    /// host remembers apart from the lines it will make again, which restore()
    /// puts back leaving every line's settings as they are.
    pub fn state_without_lines(&self) -> Result<String> {
        // SAFETY: the buffer is the length copied asks for.
        copied(|buffer, capacity, length| unsafe {
            sys::plotcore_state_without_lines(self.raw(), buffer, capacity, length)
        })
    }

    /// Put back what state() wrote. A setting this build does not know is
    /// passed over.
    pub fn restore(&mut self, state: &str) -> Result<()> {
        let state = c_string(state)?;
        // SAFETY: plain arguments.
        check(unsafe { sys::plotcore_restore(self.raw(), state.as_ptr()) })
    }

    // --- the picture

    pub fn scene(&mut self) -> Result<Scene> {
        self.scene_for(&SceneRequest::default())
    }

    /// The picture as `request` asks for it: the forms of a line a host draws,
    /// or a picture -- the pane laid out again at another size, from what the
    /// lines hold for the pane, with a crosshair only where one is pinned.
    pub fn scene_for(&mut self, request: &SceneRequest) -> Result<Scene> {
        let raw = self.scene_handle(request, request.forms)?;
        // SAFETY: the scene is live until it is freed here, after it is copied
        // out whole.
        unsafe {
            let scene = copy_scene(raw);
            sys::plotcore_scene_free(raw);
            Ok(scene)
        }
    }

    /// The picture as an SVG document: what a host paints, element for
    /// element, its text set in `family` (a CSS font-family; "sans-serif" for
    /// none) at the figure's sizes. The request's picture, paper, transparency
    /// and reading are a scene's; its forms are a file's -- runs, bars, images
    /// and areas -- whatever it says, and no lines are held.
    pub fn svg(&mut self, request: &SceneRequest, family: Option<&str>) -> Result<String> {
        let family = family.map(c_string).transpose()?;
        let forms = FORM_RUNS | FORM_BARS | FORM_IMAGE | FORM_AREAS;
        let file = SceneRequest { lines_held: 0, ..*request };
        let raw = self.scene_handle(&file, forms)?;
        let named = family.as_ref().map_or(std::ptr::null(), |name| name.as_ptr());
        // SAFETY: the scene is live until it is freed here, and the buffer is
        // the length copied asks for.
        let svg = copied(|buffer, capacity, length| unsafe {
            sys::plotcore_scene_svg(raw, named, buffer, capacity, length)
        });
        // SAFETY: made above and freed once.
        unsafe { sys::plotcore_scene_free(raw) };
        svg
    }

    fn scene_handle(
        &mut self,
        request: &SceneRequest,
        forms: i32,
    ) -> Result<*mut sys::plotcore_scene> {
        let mut raw_request = sys::plotcore_scene_request {
            forms,
            paper: request.paper as i32,
            transparent: request.transparent as i32,
            lines_held: request.lines_held,
            ..Default::default()
        };
        if let Some((width, height)) = request.picture {
            raw_request.picture = 1;
            raw_request.width = width;
            raw_request.height = height;
            raw_request.pixel_ratio = request.pixel_ratio;
        }
        if let Some((line, x, y)) = request.reading {
            raw_request.pinned = 1;
            raw_request.reading_line = line;
            raw_request.reading_x = x;
            raw_request.reading_y = y;
        }
        // SAFETY: plain arguments; the caller frees what is made.
        let raw = unsafe { sys::plotcore_scene_request_new(self.raw(), &raw_request) };
        if raw.is_null() {
            return Err(Error { status: Status::Internal, message: last_error() });
        }
        Ok(raw)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ramp(count: usize, from: f64, step: f64) -> Vec<f64> {
        (0..count).map(|i| from + i as f64 * step).collect()
    }

    fn figure_of(lines: &[Vec<f64>]) -> Figure {
        let mut figure = Figure::new();
        for (i, values) in lines.iter().enumerate() {
            figure.add_line(values, &format!("line {i}")).unwrap();
        }
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.set_bool("legend", false).unwrap();
        figure
    }

    #[test]
    fn a_scene_names_the_y_axes_it_numbered() {
        let mut one = figure_of(&[ramp(20, 0.0, 1.0)]);
        let scene = one.scene().unwrap();
        assert_eq!(scene.y_axes.len(), 1);
        assert_eq!(scene.y_axes[0].line, -1);
        assert!(scene.y_axes[0].rect.width > 0.0);
        assert!(scene.y_axes[0].rect.x + scene.y_axes[0].rect.width <= scene.area.x + 0.5);

        let mut two = figure_of(&[ramp(20, 0.0, 1.0), ramp(20, 10.0, 1.0)]);
        two.set_line_bool(0, "ownAxis", true).unwrap();
        two.set_line_bool(1, "ownAxis", true).unwrap();
        let scene = two.scene().unwrap();
        assert_eq!(scene.y_axes.len(), 2);
        assert!(scene.y_axes.iter().all(|axis| axis.line >= 0));
        assert!(
            scene.y_axes[0].rect.x + scene.y_axes[0].rect.width <= scene.y_axes[1].rect.x + 0.5
        );
        assert!(scene.y_axes[1].rect.x + scene.y_axes[1].rect.width <= scene.area.x + 0.5);
    }

    #[test]
    fn a_front_line_is_drawn_last_and_a_side_axis_stands_where_its_order_puts_it() {
        let mut figure = figure_of(&[ramp(20, 0.0, 1.0), ramp(20, 10.0, 1.0), ramp(20, -4.0, 0.5)]);
        assert!(!figure.line_bool(0, "front").unwrap());
        assert_eq!(figure.scene().unwrap().lines.last().unwrap().line, 2);
        figure.set_line_bool(0, "front", true).unwrap();
        assert!(figure.line_bool(0, "front").unwrap());
        assert_eq!(figure.scene().unwrap().lines.last().unwrap().line, 0);
        assert!(figure.state().unwrap().contains("\"front\":true"));
        figure.set_line_bool(0, "front", false).unwrap();
        assert!(!figure.state().unwrap().contains("front"));

        figure.set_line_bool(1, "ownAxis", true).unwrap();
        figure.set_line_bool(2, "ownAxis", true).unwrap();
        let standing = |figure: &mut Figure| -> Vec<i32> {
            let mut axes = figure.scene().unwrap().y_axes;
            axes.sort_by(|a, b| a.rect.x.total_cmp(&b.rect.x));
            // Line 0 is on the common axis, which stands nearest the pane.
            assert_eq!(axes.pop().map(|axis| axis.line), Some(-1));
            axes.iter().map(|axis| axis.line).collect()
        };
        assert_eq!(standing(&mut figure), [1, 2]);
        figure.set_line_number(2, "axisOrder", 1.0).unwrap();
        assert_eq!(figure.line_number(2, "axisOrder").unwrap(), 1.0);
        assert_eq!(standing(&mut figure), [2, 1]);
        assert!(figure.state().unwrap().contains("\"axisOrder\":1"));
    }

    #[test]
    fn the_library_is_the_one_this_crate_speaks_to() {
        assert_eq!(abi_version(), sys::PLOTCORE_ABI_VERSION);
        assert_eq!(version(), "0.4.0");
        assert_eq!(palette_names()[0], "okabe-ito");
        assert_eq!(ramp_names()[1], "viridis");
        let okabe = palette("okabe-ito", true).unwrap();
        assert_eq!(okabe.len(), 8);
        assert_eq!(okabe[7], Rgba::new(1.0, 1.0, 1.0, 1.0));
        assert!(palette("plaid", true).is_none());
    }

    #[test]
    fn settings_are_named_and_read_back_as_written() {
        let mut figure = figure_of(&[ramp(10, 0.0, 1.0)]);
        figure.set_bool("xLog", true).unwrap();
        figure.set_number("xLogBase", 2.0).unwrap();
        figure.set_text("grid", "dense").unwrap();
        figure.set_colour("colours.single", Rgba::new(0.1, 0.2, 0.3, 1.0)).unwrap();
        assert!(figure.get_bool("xLog").unwrap());
        assert_eq!(figure.get_number("xLogBase").unwrap(), 2.0);
        assert_eq!(figure.get_text("grid").unwrap(), "dense");
        assert_eq!(figure.get_colour("colours.single").unwrap(), Rgba::new(0.1, 0.2, 0.3, 1.0));
        figure.set_line_text(0, "axisLabel", "volts").unwrap();
        assert_eq!(figure.line_text(0, "axisLabel").unwrap(), "volts");
        assert_eq!(figure.line_name(0).unwrap(), "line 0");
        figure.set_line_colour(0, Some(Rgba::new(1.0, 0.0, 0.0, 1.0))).unwrap();
        assert!(figure.line_colour(0).unwrap().is_some());
        figure.set_line_colour(0, None).unwrap();
        assert!(figure.line_colour(0).unwrap().is_none());
    }

    #[test]
    fn what_cannot_be_done_is_an_error_that_says_why() {
        let mut figure = figure_of(&[ramp(10, 0.0, 1.0)]);
        let refused = figure.set_bool("noSuchThing", true).unwrap_err();
        assert_eq!(refused.status, Status::Argument);
        assert!(refused.message.contains("no such setting"));
        assert_eq!(figure.set_line_bool(7, "visible", true).unwrap_err().status, Status::Range);
        assert_eq!(figure.append_line(0, &[1.0]).unwrap_err().status, Status::State);
        assert_eq!(figure.set_text("title", "a\0b").unwrap_err().status, Status::Argument);
    }

    #[test]
    fn a_map_is_coloured_in_colours_of_the_host_s_own() {
        let mut figure = Figure::new();
        figure.set_size(400.0, 300.0, 1.0).unwrap();
        figure.add_grid(&[0.0, 1.0], &[0.0, 1.0], &[0.0, 1.0, 2.0, 3.0], "map").unwrap();
        let shown = |figure: &mut Figure| {
            let scene = figure.scene().unwrap();
            let image = &scene.lines[0].image.as_ref().unwrap().rgba;
            // The value at the foot, at the left, is the least.
            image[image.len() - 4 * scene.lines[0].image.as_ref().unwrap().width..][..4].to_vec()
        };
        let ramp = shown(&mut figure);
        let [blue, red] = [Rgba::new(0.0, 0.0, 1.0, 1.0), Rgba::new(1.0, 0.0, 0.0, 1.0)];
        figure.set_colour_stops(&[blue, red]).unwrap();
        assert_eq!(figure.colour_stops(), [blue, red]);
        assert_eq!(shown(&mut figure), [0, 0, 255, 255]);
        figure.set_colour_stops(&[]).unwrap();
        assert_eq!(shown(&mut figure), ramp);
    }

    #[test]
    fn a_line_is_coloured_by_what_it_is_at() {
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.add_line(&[0.0, 100.0, 0.0], "ramp").unwrap();
        figure.set_view(0.0, 2.0, 0.0, 100.0).unwrap();
        let [blue, red] = [Rgba::new(0.0, 0.0, 1.0, 1.0), Rgba::new(1.0, 0.0, 0.0, 1.0)];
        let colours = [(25.0, blue), (75.0, red)];
        assert!(figure.set_line_value_colours(0, &[(1.0, blue), (1.0, red)]).is_err());
        figure.set_line_value_colours(0, &colours).unwrap();
        figure.set_line_casing(0, Some((Rgba::new(1.0, 1.0, 1.0, 1.0), 0.5))).unwrap();
        assert_eq!(figure.line_value_colours(0), colours);
        let scene = figure.scene().unwrap();
        let [edge, line] = &scene.lines[..] else { panic!("an edge and a line") };
        assert!(edge.casing && !line.casing && edge.shades.is_empty());
        assert_eq!(line.shades.len(), 2);
        let height = |value: f64| scene.area.y + (1.0 - value / 100.0) * scene.area.height;
        assert_eq!(line.colour_at([0.0, height(90.0)]), red);
        assert_eq!(line.colour_at([0.0, height(10.0)]), blue);
        let half = line.colour_at([0.0, height(50.0)]);
        assert!((half.red - 0.5).abs() < 1e-9 && (half.blue - 0.5).abs() < 1e-9);
        assert_eq!(edge.colour_at([0.0, height(50.0)]), edge.colour);
        figure.set_line_value_colours(0, &[]).unwrap();
        figure.set_line_casing(0, None).unwrap();
        let scene = figure.scene().unwrap();
        assert!(scene.lines.len() == 1 && scene.lines[0].shades.is_empty());
    }

    #[test]
    fn a_reader_is_asked_below_the_base_and_dropped_exactly_once() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use std::sync::Arc;

        struct Counted(Arc<AtomicUsize>);
        impl Drop for Counted {
            fn drop(&mut self) {
                self.0.fetch_add(1, Ordering::SeqCst);
            }
        }

        let values = ramp(1 << 20, 0.0, 1.0);
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.set_budget_bytes(1 << 20).unwrap();
        figure.add_line(&values, "tight").unwrap();
        assert!(figure.line_base_bucket(0) > 1);
        let dropped = Arc::new(AtomicUsize::new(0));
        let asked = Arc::new(AtomicUsize::new(0));
        let guard = Counted(dropped.clone());
        let counter = asked.clone();
        let source = values.clone();
        figure
            .set_line_reader(
                0,
                Some(Box::new(move |first, out: &mut [f64]| {
                    let _ = &guard;
                    counter.fetch_add(1, Ordering::SeqCst);
                    let first = first as usize;
                    out.copy_from_slice(&source[first..first + out.len()]);
                    true
                })),
            )
            .unwrap();
        figure.set_view(4000.0, 4100.0, 0.0, (1 << 20) as f64).unwrap();
        let scene = figure.scene().unwrap();
        assert!(asked.load(Ordering::SeqCst) > 0);
        for p in &scene.lines[0].values[0] {
            assert!((p[0] - p[1]).abs() < 1e-6, "every value is its element");
        }
        assert_eq!(dropped.load(Ordering::SeqCst), 0);
        figure.remove_line(0).unwrap();
        assert_eq!(dropped.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn a_time_base_read_through_a_reader_is_drawn_as_the_whole_one() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use std::sync::Arc;

        struct Counted(Arc<AtomicUsize>);
        impl Drop for Counted {
            fn drop(&mut self) {
                self.0.fetch_add(1, Ordering::SeqCst);
            }
        }

        // Steps of their own, so that it is no stretch, under a budget too
        // small to hold it whole: held at a stride, and read again under a
        // narrow view.
        let count = 400_000;
        let mut state: u32 = 3;
        let mut at = 2.0;
        let times: Vec<f64> = (0..count)
            .map(|_| {
                let t = at;
                state = state.wrapping_mul(1_103_515_245).wrapping_add(12_345);
                at += 1e-3 * (1.0 + f64::from((state >> 16) & 0xff) / 256.0);
                t
            })
            .collect();
        let values: Vec<f64> = (0..count).map(|i| (i % 211) as f64).collect();
        let dropped = Arc::new(AtomicUsize::new(0));
        let asked = Arc::new(AtomicUsize::new(0));
        let mut figures = [Figure::new(), Figure::new()];
        for figure in &mut figures {
            figure.set_size(800.0, 400.0, 1.0).unwrap();
            figure.set_budget_bytes(1 << 20).unwrap();
            figure.add_line(&values, "a").unwrap();
        }
        figures[0].set_line_time(0, Some(&times)).unwrap();
        let guard = Counted(dropped.clone());
        let counter = asked.clone();
        let source = times.clone();
        figures[1]
            .set_line_time_reader(
                0,
                count,
                Some(Box::new(move |first, out: &mut [f64]| {
                    let _ = &guard;
                    counter.fetch_add(1, Ordering::SeqCst);
                    let first = first as usize;
                    out.copy_from_slice(&source[first..first + out.len()]);
                    true
                })),
            )
            .unwrap();
        assert_eq!(asked.load(Ordering::SeqCst), 1, "read once, whole");

        let drawn = |figure: &mut Figure| -> Vec<[f64; 2]> {
            figure.scene().unwrap().lines[0].values.concat()
        };
        for figure in &mut figures {
            figure.set_x_view(times[300_000], times[303_000]).unwrap();
        }
        let whole = drawn(&mut figures[0]);
        let read = drawn(&mut figures[1]);
        assert!(whole.len() > 100);
        assert_eq!(whole, read);
        assert!(asked.load(Ordering::SeqCst) > 1, "the run drawn is read");

        assert_eq!(dropped.load(Ordering::SeqCst), 0);
        figures[1].set_line_time(0, None).unwrap();
        assert_eq!(dropped.load(Ordering::SeqCst), 1);
        let refused = figures[1].set_line_time_reader(0, count, Some(Box::new(|_, _| false)));
        assert_eq!(refused.unwrap_err().status, Status::Internal);
    }

    #[test]
    fn a_reader_a_scatter_refuses_is_dropped_once() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use std::sync::Arc;

        struct Counted(Arc<AtomicUsize>);
        impl Drop for Counted {
            fn drop(&mut self) {
                self.0.fetch_add(1, Ordering::SeqCst);
            }
        }

        // Refused before the C side takes it, so ours to drop, and dropped by
        // nobody else: the C side once let go of it too.
        let mut figure = Figure::new();
        figure.add_points(&[1.0, 2.0], &[3.0, 4.0], "points").unwrap();
        let dropped = Arc::new(AtomicUsize::new(0));
        let guard = Counted(dropped.clone());
        let refused = figure.set_line_reader(
            0,
            Some(Box::new(move |_, _: &mut [f64]| {
                let _ = &guard;
                true
            })),
        );
        assert_eq!(refused.unwrap_err().status, Status::State);
        assert_eq!(dropped.load(Ordering::SeqCst), 1);
        let guard = Counted(dropped.clone());
        let refused = figure.set_line_time_reader(
            0,
            2,
            Some(Box::new(move |_, _: &mut [f64]| {
                let _ = &guard;
                true
            })),
        );
        assert_eq!(refused.unwrap_err().status, Status::State);
        assert_eq!(dropped.load(Ordering::SeqCst), 2);
    }

    #[test]
    fn a_reader_that_panics_as_it_is_read_or_dropped_is_no_end_of_the_process() {
        struct Panics;
        impl Drop for Panics {
            fn drop(&mut self) {
                panic!("a host's own, on its way out");
            }
        }
        let quiet = std::panic::take_hook();
        std::panic::set_hook(Box::new(|_| {}));
        let mut figure = Figure::new();
        figure.set_size(600.0, 300.0, 1.0).unwrap();
        figure.set_budget_bytes(200_000).unwrap();
        figure.add_line(&ramp(400_000, 0.0, 1.0), "ramp").unwrap();
        let held = Panics;
        let reader: Reader = Box::new(move |_, _: &mut [f64]| {
            let _ = &held;
            panic!("a host's own, while it reads");
        });
        figure.set_line_reader(0, Some(reader)).unwrap();
        figure.set_view(1000.0, 1100.0, 1000.0, 1100.0).unwrap();
        let drawn = figure.scene().map(|scene| scene.lines.len());
        figure.set_line_reader(0, None).unwrap();
        std::panic::set_hook(quiet);
        assert_eq!(drawn.unwrap(), 1);
        assert_eq!(figure.scene().unwrap().lines.len(), 1);
    }

    #[test]
    fn an_envelope_is_a_band_of_its_lines_with_their_mean_through_it() {
        let a: Vec<f64> = (0..300).map(|i| f64::from(i % 17)).collect();
        let b: Vec<f64> = (0..200).map(|i| f64::from(i % 23) - 5.0).collect();
        let mut figure = figure_of(&[a, b]);
        figure.set_line_index_axis(1, 50.0, 0.5).unwrap();
        let envelope = figure.add_envelope(&[0, 1], "spread", true).unwrap();
        assert_eq!(figure.line_kind(envelope), LineKind::Band);
        let scene = figure.scene().unwrap();
        let drawn = &scene.lines[envelope as usize];
        assert!(!drawn.area.is_empty() && !drawn.rings.is_empty());
        assert_eq!(drawn.runs.len(), 1, "its mean");
        assert_eq!(figure.envelope_of(envelope).unwrap(), vec![0, 1]);
        assert!(figure.envelope_of(0).unwrap().is_empty());
        let bare = figure.add_envelope(&[0, 1], "bare", false).unwrap();
        assert!(figure.scene().unwrap().lines[bare as usize].runs.is_empty());
        assert_eq!(figure.add_envelope(&[0, 9], "", false).unwrap_err().status, Status::Range);
    }

    #[test]
    fn the_host_s_measure_lays_the_frame_out() {
        let mut figure = figure_of(&[ramp(1000, 0.0, 1.0)]);
        let narrow = figure.scene().unwrap();
        figure
            .set_text_measure(Some((
                Box::new(|text, _role| 30.0 * text.chars().count() as f64),
                Box::new(|_role| 20.0),
            )))
            .unwrap();
        let wide = figure.scene().unwrap();
        assert!(wide.area.x > narrow.area.x);
        figure.set_text_measure(None).unwrap();
        assert_eq!(figure.scene().unwrap().area, narrow.area);
    }

    #[test]
    fn the_numbers_up_a_plot_are_as_close_as_its_digits_are_low() {
        let mut figure = figure_of(&[ramp(1000, 0.0, 1.0)]);
        let mut numbers = |digit: f64| {
            let width = Box::new(|text: &str, _role| 6.0 * text.chars().count() as f64);
            figure
                .set_text_measure_digits(width, Box::new(|_| 30.0), Box::new(move |_| digit))
                .unwrap();
            figure.ticks_between(Axis::Y, 0.0, 999.0, 60.0).unwrap().len()
        };
        assert!(numbers(4.0) > numbers(12.0));
        assert!(numbers(12.0) >= 2);
    }

    #[test]
    fn a_view_written_down_reads_back() {
        let mut figure = figure_of(&[ramp(20_000, 0.0, 1.0), ramp(20_000, 1e6, 1.0)]);
        figure.set_line_bool(1, "ownAxis", true).unwrap();
        figure.wheel(400.0, 250.0, 360.0, Modifiers::NONE).unwrap();
        let state = figure.state().unwrap();
        let view = figure.view();
        figure.reset_view().unwrap();
        figure.restore(&state).unwrap();
        assert_eq!(figure.view(), view);
        assert!(figure.line_bool(1, "ownAxis").unwrap());
        assert_eq!(figure.restore("{]").unwrap_err().status, Status::Argument);
    }

    #[test]
    fn a_view_without_its_lines_a_zoom_and_a_window_of_x_with_y_fitted() {
        let mut figure = figure_of(&[ramp(1000, 0.0, 1.0), ramp(1000, 1e6, 1.0)]);
        figure.set_line_bool(1, "ownAxis", true).unwrap();
        assert_eq!(figure.zoom(), [1.0, 1.0]);
        figure.set_x_view(100.0, 200.0).unwrap();
        let [x0, x1, y0, y1] = figure.view();
        assert!((x0 - 100.0).abs() < 1e-9 && (x1 - 200.0).abs() < 1e-9);
        assert!(90.0 < y0 && y0 < 100.0 && 200.0 < y1 && y1 < 210.0);
        assert!(figure.zoom()[0] > 1.0 && figure.zoom()[1] > 1.0);
        let view = figure.state_without_lines().unwrap();
        assert!(!view.contains("\"lines\"") && figure.state().unwrap().contains("\"lines\""));
        figure.reset_view().unwrap();
        figure.set_line_bool(1, "ownAxis", false).unwrap();
        figure.restore(&view).unwrap();
        assert!((figure.view()[0] - 100.0).abs() < 1e-9);
        assert!(!figure.line_bool(1, "ownAxis").unwrap());
    }

    #[test]
    fn a_line_on_axes_of_its_own_is_seen_through_those() {
        let mut figure = figure_of(&[ramp(101, 0.0, 1.0), ramp(101, 1e6, 1.0)]);
        figure.set_line_index_axis(1, 500.0, 2.0).unwrap();
        figure.set_line_bool(1, "ownXAxis", true).unwrap();
        figure.set_line_text(1, "xAxisLabel", "Frequency [Hz]").unwrap();
        figure.set_line_bool(1, "ownAxis", true).unwrap();
        figure.scene().unwrap();
        figure.set_x_view(50.0, 100.0).unwrap();
        assert_eq!(figure.line_view(0).unwrap(), figure.view());
        let [x0, x1, y0, y1] = figure.line_view(1).unwrap();
        assert!((x0 - 600.0).abs() < 1e-9 && (x1 - 700.0).abs() < 1e-9, "{x0} {x1}");
        assert!(y0 > 1e6 - 100.0 && y1 > y0);
        assert!(figure.line_view(7).is_none());
        let scene = figure.scene().unwrap();
        assert_eq!(scene.lines.iter().map(|l| l.own_x).collect::<Vec<_>>(), [false, true]);
        assert!((scene.lines[1].x_low - 600.0).abs() < 1e-9);
        assert!((scene.lines[1].x_high - 700.0).abs() < 1e-9);
    }

    #[test]
    fn a_pixel_s_value_and_a_value_s_pixel_and_the_wheel_left_to_the_page() {
        let mut figure = figure_of(&[ramp(1000, 0.0, 1.0), ramp(1000, 1e6, 1.0)]);
        figure.set_line_bool(1, "ownAxis", true).unwrap();
        let area = figure.scene().unwrap().area;
        let [x, y] = figure.data_at(area.x, area.y + area.height, None).unwrap();
        let view = figure.view();
        assert!((x - view[0]).abs() < 1e-9 && (y - view[2]).abs() < 1e-9);
        let [px, py] = figure.pixel_at(x, y, None).unwrap();
        assert!((px - area.x).abs() < 1e-6 && (py - area.y - area.height).abs() < 1e-6);
        assert!(figure.data_at(area.x, area.y + area.height, Some(1)).unwrap()[1] > 1e6 - 100.0);
        assert!(figure.data_at(0.0, 0.0, Some(5)).is_none());
        assert!(figure.takes_wheel(Modifiers::NONE));
        figure.set_text("wheelZoom", "control").unwrap();
        assert!(!figure.takes_wheel(Modifiers::NONE) && figure.takes_wheel(Modifiers::CONTROL));
        assert!(figure.set_text("wheelZoom", "sometimes").is_err());
    }

    #[test]
    fn a_figure_is_written_as_svg_in_the_family_asked_for() {
        let mut figure = Figure::new();
        figure.set_size(600.0, 300.0, 1.0).unwrap();
        figure.add_line(&ramp(500, 0.0, 0.5), "rising & <named>").unwrap();
        let svg = figure.svg(&SceneRequest::default(), None).unwrap();
        assert!(svg.starts_with("<?xml") && svg.ends_with("</svg>\n"));
        assert_eq!(svg.matches("<polyline").count(), 1);
        assert!(svg.contains(">rising &amp; &lt;named&gt;</text>"));
        assert!(svg.contains("font-family=\"sans-serif\""));
        let picture = SceneRequest { picture: Some((300.0, 200.0)), ..SceneRequest::default() };
        let small = figure.svg(&picture, Some("monospace")).unwrap();
        assert!(small.contains(" width=\"300\" height=\"200\""));
        assert!(small.contains("font-family=\"monospace\"") && !small.contains("sans-serif"));
        assert!(figure.svg(&picture, Some("a\0b")).is_err());
    }

    #[test]
    fn a_line_reserved_is_numbered_first_and_drawn_as_it_arrives() {
        let mut figure = Figure::new();
        figure.set_size(600.0, 300.0, 1.0).unwrap();
        let first = figure.reserve_line("first").unwrap();
        let values: Vec<f64> = (0..300_000).map(f64::from).collect();
        let second = figure.add_line(&values[..1000], "second").unwrap();
        assert_eq!((first, second), (0, 1));
        assert!(!figure.line_ready(first));
        assert!(figure.append_line(first, &values[..1]).is_err());
        figure.begin_reserved_line(first, values.len()).unwrap();
        figure.append_line(first, &values[..30_000]).unwrap();
        let drawn = |figure: &mut Figure| -> Vec<i32> {
            figure.scene().unwrap().lines.iter().map(|line| line.line).collect()
        };
        assert_eq!(drawn(&mut figure), vec![second]);
        figure.set_bool("drawArriving", true).unwrap();
        assert!(figure.get_bool("drawArriving").unwrap());
        assert_eq!(drawn(&mut figure), vec![first, second]);
        // On an x axis of the whole line, a tenth of the way along it.
        assert!(figure.view()[1] >= 299_999.0);
        figure.append_line(first, &values[30_000..]).unwrap();
        figure.finish_line(first).unwrap();
        assert_eq!(figure.line_length(first), 300_000);
    }

    #[test]
    fn a_line_on_an_index_axis_of_its_own() {
        let mut figure = figure_of(&[ramp(100, 0.0, 1.0), ramp(50, 0.0, 1.0)]);
        figure.set_line_index_axis(1, 10.0, 2.0).unwrap();
        figure.scene().unwrap();
        assert!((figure.view()[1] - 108.0).abs() < 1e-9);
        assert!(figure.set_line_index_axis(1, 0.0, 0.0).is_err());
    }

    #[test]
    fn a_fit_takes_in_what_it_is_asked_and_nan_is_nothing() {
        let mut figure = figure_of(&[ramp(101, 0.0, 0.01)]);
        assert!(figure.get_number("fitYHigh").unwrap().is_nan());
        figure.set_number("fitYHigh", 5.0).unwrap();
        figure.scene().unwrap();
        assert!(figure.view()[3] >= 5.0);
        figure.set_number("fitYHigh", f64::NAN).unwrap();
        figure.scene().unwrap();
        assert!(figure.view()[3] < 1.2);
        assert!(figure.set_number("gridStepX", f64::NAN).is_err());
    }

    #[test]
    fn a_line_s_width_and_dash_and_stretches_of_it_dashed() {
        let mut figure = figure_of(&[ramp(100, 0.0, 1.0)]);
        figure.set_line_number(0, "width", 2.5).unwrap();
        figure.set_line_text(0, "dash", "dashed").unwrap();
        let drawn = &figure.scene().unwrap().lines[0];
        assert!(drawn.width == 2.5 && drawn.runs.len() > 10);
        figure.set_line_text(0, "dash", "solid").unwrap();
        assert_eq!(figure.scene().unwrap().lines[0].runs.len(), 1);
        let flags: Vec<bool> = (0..100).map(|i| i >= 60).collect();
        figure.set_line_dashed(0, Some(&flags)).unwrap();
        assert!(figure.line_has_dashes(0) && figure.scene().unwrap().lines[0].runs.len() > 3);
        figure.set_line_dashed(0, None).unwrap();
        assert!(!figure.line_has_dashes(0));
        assert!(figure.set_line_dashed(0, Some(&flags[..50])).is_err());
    }

    #[test]
    fn a_reference_is_drawn_in_the_data_s_units_and_is_no_line() {
        let mut figure = figure_of(&[ramp(101, 0.0, 0.01)]);
        let upper = figure.add_rule(Axis::Y, 0.5, "upper").unwrap();
        let bounds = figure.add_box([f64::NEG_INFINITY, 50.0], [0.25, 0.75], "").unwrap();
        assert_eq!((upper, bounds), (0, 1));
        figure.set_reference_text(upper, "dash", "dashed").unwrap();
        assert!(figure.set_reference_text(upper, "dash", "wavy").is_err());
        figure.set_reference_colour(upper, "colour", None).unwrap();
        let data = |scene: &Scene| scene.under.iter().filter(|m| m.layer == Layer::Data).count();
        let scene = figure.scene().unwrap();
        assert!(data(&scene) > 30);
        assert!(scene.legend.len() <= 1);
        figure.set_reference_bool(upper, "over", true).unwrap();
        assert_eq!(figure.scene().unwrap().over[0].layer, Layer::Data);
        figure.remove_reference(upper).unwrap();
        assert!(figure.remove_reference(upper).is_err());
        figure.clear_references().unwrap();

        // A point, its label a tag, on the axes of the line; and found again.
        let peak = figure.add_point(50.0, 0.5, "peak").unwrap();
        figure.set_reference_bool(peak, "tag", true).unwrap();
        figure.set_reference_text(peak, "note", "the highest").unwrap();
        figure.set_reference_number(peak, "line", 0.0).unwrap();
        assert!(figure.set_reference_number(peak, "line", 7.0).is_err());
        let scene = figure.scene().unwrap();
        let marks = || scene.over.iter().chain(&scene.under).filter(|m| m.layer == Layer::Data);
        let at = marks().find(|m| m.kind == MarkKind::Marker).unwrap();
        let tag = marks().find(|m| m.kind == MarkKind::Box).unwrap();
        let on_tag = [(tag.x0 + tag.x1) / 2.0, tag.y0 + 2.0];
        let (px, py) = (at.x0, at.y0);
        assert!(marks().any(|m| m.text == "peak"));
        assert_eq!(figure.reference_at(px, py, 4.0), Some((peak, ReferencePart::Mark)));
        let found = figure.reference_at(on_tag[0], on_tag[1], 4.0);
        assert_eq!(found, Some((peak, ReferencePart::Tag)));
        assert_eq!(figure.reference_at(-9.0, -9.0, 4.0), None);
        figure.clear_references().unwrap();
        assert_eq!(data(&figure.scene().unwrap()), 0);
    }

    #[test]
    fn a_scatter_s_points_are_labelled_beside_them_and_a_crowd_keeps_the_top_ones() {
        let x: Vec<f64> = (0..400).map(|i| f64::from(i % 20)).collect();
        let y: Vec<f64> = (0..400).map(|i| f64::from(i / 20)).collect();
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.add_points(&x, &y, "runs").unwrap();
        let names: Vec<String> = (0..400).map(|k| format!("run {k}")).collect();
        let said: Vec<&str> = names.iter().map(String::as_str).collect();
        figure.set_point_labels(0, &said).unwrap();
        figure.set_selection(0, &[42]).unwrap();
        let labels = |figure: &mut Figure| -> Vec<String> {
            let scene = figure.scene().unwrap();
            scene
                .over
                .into_iter()
                .filter(|m| m.layer == Layer::Data && m.kind == MarkKind::Text)
                .map(|m| m.text)
                .collect()
        };
        let drawn = labels(&mut figure);
        assert!(!drawn.is_empty() && drawn.len() < 400);
        assert_eq!(drawn[0], "run 42");
        assert!(figure.set_point_labels(0, &["one"]).is_err());
        figure.set_point_labels(0, &[]).unwrap();
        assert!(labels(&mut figure).is_empty());
    }

    #[test]
    fn a_scatter_s_marker_is_its_shape_and_its_swatch_is_that_marker() {
        let x: Vec<f64> = (0..300).map(|i| f64::from(i % 20)).collect();
        let y: Vec<f64> = (0..300).map(|i| f64::from(i / 20)).collect();
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.add_points(&x, &y, "pending").unwrap();
        figure.set_text("pointDrawing", "markers").unwrap();
        figure.set_bool("legend", true).unwrap();
        figure.set_line_text(0, "marker", "plus").unwrap();
        figure.set_line_number(0, "markerSize", 9.0).unwrap();
        assert!(figure.set_line_text(0, "marker", "star").is_err());
        let scene = figure.scene().unwrap();
        let line = &scene.lines[0];
        assert_eq!(line.marker_shape, MarkerShape::Plus);
        assert!((line.marker_radius - 4.5).abs() < 1e-12 && line.marker_edge > 0.0);
        assert_eq!(scene.legend[0].marker, MarkerShape::Plus);
        let swatch = scene.over.iter().find(|m| m.kind == MarkKind::Marker).unwrap();
        assert_eq!(swatch.shape, MarkerShape::Plus);
        assert!(swatch.fill.alpha == 0.0 && swatch.stroke.alpha > 0.0);
    }

    #[test]
    fn a_selection_marked_squares_its_points_and_a_focus_rings_one() {
        let x: Vec<f64> = (0..400).map(|i| (i % 20) as f64).collect();
        let y: Vec<f64> = (0..400).map(|i| (i / 20) as f64).collect();
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.add_points(&x, &y, "grid").unwrap();
        figure.add_line(&[0.0, 19.0], "trend").unwrap();
        figure.set_text("pointDrawing", "markers").unwrap();
        figure.set_selection(0, &[3, 30, 300]).unwrap();
        figure.set_text("selectionStyle", "mark").unwrap();
        let over = |figure: &mut Figure, kind: MarkKind| -> Vec<Mark> {
            let scene = figure.scene().unwrap();
            scene.over.into_iter().filter(|m| m.layer == Layer::Data && m.kind == kind).collect()
        };
        assert_eq!(over(&mut figure, MarkKind::Box).len(), 3);
        figure.set_number("focusLine", 0.0).unwrap();
        figure.set_number("focusElement", 30.0).unwrap();
        let rings = over(&mut figure, MarkKind::Circle);
        let [px, py] = figure.pixel_at(x[30], y[30], None).unwrap();
        assert_eq!(rings.len(), 1);
        assert!((rings[0].x0 - px).abs() < 1e-9 && (rings[0].y0 - py).abs() < 1e-9);
        figure.set_line_bool(1, "emphasised", true).unwrap();
        assert_eq!(figure.scene().unwrap().lines.last().unwrap().line, 1);
        figure.set_text("selectionStyle", "dim").unwrap();
        assert!(over(&mut figure, MarkKind::Box).is_empty());
    }

    #[test]
    fn an_axis_the_host_names_is_numbered_with_its_words() {
        let mut figure = figure_of(&[vec![0.2, 0.9, 0.4, 0.6]]);
        let said = ["mass", "speed", "drag", "cost"];
        figure.set_ticks(Axis::X, &[0.0, 1.0, 2.0, 3.0], &said).unwrap();
        let written = |figure: &mut Figure| -> Vec<String> {
            figure.scene().unwrap().over.iter().map(|m| m.text.clone()).collect()
        };
        assert!(said.iter().all(|word| written(&mut figure).iter().any(|t| t == word)));
        assert!(figure.set_ticks(Axis::Y, &[1.0, 2.0], &["one"]).is_err());
        assert!(figure.set_ticks(Axis::Y, &[f64::NAN], &["nan"]).is_err());
        figure.set_ticks(Axis::X, &[], &[]).unwrap();
        assert!(!written(&mut figure).iter().any(|t| t == "mass"));
    }

    #[test]
    fn a_scaled_line_keeps_its_sample_under_the_pointer() {
        let sine: Vec<f64> = (0..400).map(|i| 1000.0 * (i as f64 / 30.0).sin() + 5000.0).collect();
        let mut figure = figure_of(&[ramp(400, 0.0, 1.0), sine]);
        let first = figure.scene().unwrap();
        let [x, y] = first.lines[1].runs[0][200];
        figure.wheel(x, y, 240.0, Modifiers::ALT | Modifiers::CONTROL).unwrap();
        let scaled = figure.scene().unwrap();
        assert!(figure.line_number(1, "scale").unwrap() > 1.0);
        assert!((scaled.lines[1].runs[0][200][1] - y).abs() < 1e-6);
        figure.press(x, y, Button::Left, Modifiers::CONTROL).unwrap();
        figure.release(x, y, Button::Left, Modifiers::CONTROL).unwrap();
        assert_eq!(figure.line_number(1, "scale").unwrap(), 1.0);
    }

    #[test]
    fn a_scatter_is_drawn_as_dots_that_say_which_point_each_is() {
        let n = 1000;
        let x: Vec<f64> = (0..n).map(|i| (i % 40) as f64).collect();
        let y: Vec<f64> = (0..n).map(|i| (i / 40) as f64).collect();
        let mut figure = Figure::new();
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        assert_eq!(figure.add_points(&x, &y, "grid").unwrap(), 0);
        assert_eq!(figure.line_kind(0), LineKind::Points);
        assert!(figure.add_points(&x, &y[..10], "short").is_err());
        figure.set_text("pointDrawing", "markers").unwrap();
        let values: Vec<f64> = (0..n).map(|i| i as f64).collect();
        figure.set_point_values(0, Some(&values)).unwrap();
        let scene = figure.scene().unwrap();
        let dots = &scene.lines[0];
        assert_eq!(dots.kind, LineKind::Points);
        assert_eq!(dots.markers.len(), n);
        assert_eq!(dots.marker_colours.len(), n);
        assert!(dots.runs.is_empty() && dots.image.is_none());
        let axis = scene.colour_axis.expect("a bar for the values");
        assert_eq!((axis.low, axis.high), (0.0, (n - 1) as f64));
        // The point under a dot, and a click that selects it.
        let [px, py] = dots.markers[123];
        let picked = figure.point_at(px, py, 12.0, true).expect("a point under the dot");
        assert_eq!(picked.element, dots.marker_elements[123]);
        let version = figure.selection_version();
        figure.press(px, py, Button::Left, Modifiers::NONE).unwrap();
        figure.release(px, py, Button::Left, Modifiers::NONE).unwrap();
        assert_eq!(figure.selection(0).unwrap(), vec![picked.element]);
        assert!(figure.selection_version() > version);
        figure.set_selection(0, &[5, 4]).unwrap();
        assert_eq!(figure.selection(0).unwrap(), vec![4, 5]);
        figure.clear_selection().unwrap();
        assert!(figure.selection(0).unwrap().is_empty());
        // The points a box holds, which selects nothing.
        let held = figure.points_in(px - 40.0, py - 40.0, px + 40.0, py + 40.0).unwrap();
        assert!(!held.is_empty() && held.iter().all(|&(line, _)| line == 0));
        assert!(held.windows(2).all(|pair| pair[0].1 < pair[1].1));
        assert!(figure.selection(0).unwrap().is_empty());
        figure.set_bool("pointClicks", false).unwrap();
        figure.press(px, py, Button::Left, Modifiers::NONE).unwrap();
        figure.release(px, py, Button::Left, Modifiers::NONE).unwrap();
        assert!(figure.selection(0).unwrap().is_empty());
        figure.set_bool("pointClicks", true).unwrap();
        // As an image, the points are pixels; a host without images gets dots.
        figure.set_text("pointDrawing", "image").unwrap();
        let image = figure.scene().unwrap().lines[0].image.clone().expect("an image");
        assert_eq!(image.rgba.len(), image.width * image.height * 4);
        let request = SceneRequest { forms: FORM_ALL & !FORM_IMAGE, ..SceneRequest::default() };
        assert_eq!(figure.scene_for(&request).unwrap().lines[0].markers.len(), n);
    }

    #[test]
    fn an_overview_is_numbered_as_the_axis_it_is_of() {
        let mut figure = Figure::new();
        figure.set_size(800.0, 400.0, 1.0).unwrap();
        let line = figure.add_line(&[1.0; 7201], "a").unwrap();
        figure.set_line_index_axis(line, 0.0, 1.0).unwrap();
        let said = |ticks: Vec<(f64, String)>| -> Vec<String> {
            ticks.into_iter().map(|(_, text)| text).collect()
        };
        for clock in [false, true] {
            figure.set_bool("xClock", clock).unwrap();
            let scene = figure.scene().unwrap();
            let [x0, x1, ..] = scene.view;
            let ticks = figure.ticks_between(Axis::X, x0, x1, scene.area.width).unwrap();
            let drawn: Vec<String> = scene.texts().map(|mark| mark.text.clone()).collect();
            assert!(ticks.len() > 2);
            for text in said(ticks) {
                assert!(drawn.contains(&text), "{text} is not one of {drawn:?}");
            }
        }
        let ticks = said(figure.ticks_between(Axis::X, 0.0, 7200.0, 800.0).unwrap());
        assert_eq!(ticks[..3], ["0 s", "15:00", "30:00"]);
        assert_eq!(ticks[4], "1:00:00");
        assert_eq!(figure.axis_text(Axis::X, 65.25, 0.0, 4.0).unwrap(), "1:05.250");
        assert!(figure.ticks_between(Axis::X, 1.0, 1.0, 800.0).unwrap().is_empty());
        figure.set_bool("decimalComma", true).unwrap();
        assert_eq!(figure.axis_text(Axis::X, 65.25, 0.0, 4.0).unwrap(), "1:05,250");
    }

    #[test]
    fn a_host_states_the_view_the_steps_and_the_ground() {
        let mut figure = Figure::new();
        figure.set_size(800.0, 400.0, 1.0).unwrap();
        let line = figure.add_line(&[1.0, 3.0, 2.0], "a").unwrap();

        figure.set_x_view(-5.0, 10.0).unwrap();
        assert!(figure.view()[1] < 5.0, "clipped until asked");
        figure.set_bool("viewAsStated", true).unwrap();
        figure.set_x_view(-5.0, 10.0).unwrap();
        let [x0, x1, ..] = figure.view();
        assert!((x0 + 5.0).abs() < 1e-9 && (x1 - 10.0).abs() < 1e-9, "{x0} {x1}");

        assert!(!figure.line_bool(line, "steps").unwrap());
        assert_eq!(figure.scene().unwrap().lines[0].runs[0].len(), 3);
        figure.set_line_bool(line, "steps", true).unwrap();
        assert_eq!(figure.scene().unwrap().lines[0].runs[0].len(), 5);

        assert!(figure.get_colour("paneColour").unwrap().alpha < 0.0);
        let before = figure.scene().unwrap().under.len();
        let ground = Rgba::new(0.1, 0.1, 0.1, 1.0);
        let pane = Rgba::new(0.2, 0.2, 0.2, 1.0);
        figure.set_colour("groundColour", ground).unwrap();
        figure.set_colour("paneColour", pane).unwrap();
        let scene = figure.scene().unwrap();
        assert_eq!(scene.ground, ground);
        assert_eq!(scene.under.len(), before + 1);
        assert_eq!(scene.under[0].fill, pane);
    }

    #[test]
    fn the_band_and_the_readout_take_a_host_s_colours() {
        let mut figure = figure_of(&[ramp(40, 0.0, 1.0)]);
        let names = ["bandFillColour", "bandEdgeColour", "readoutGroundColour", "readoutInkColour"];
        let colours = [0.1, 0.2, 0.3, 0.4].map(|v| Rgba::new(v, v, v, 1.0));
        for (name, colour) in names.into_iter().zip(colours) {
            assert!(figure.get_colour(name).unwrap().alpha < 0.0);
            figure.set_colour(name, colour).unwrap();
            assert_eq!(figure.get_colour(name).unwrap(), colour);
        }
        let area = figure.scene().unwrap().area;
        figure.press(area.x + 50.0, area.y + 40.0, Button::Right, Modifiers::NONE).unwrap();
        figure.move_to(area.x + 250.0, area.y + 160.0, Modifiers::NONE).unwrap();
        let over = figure.scene().unwrap().over;
        assert!(over.iter().any(|m| m.fill == colours[0] && m.stroke == colours[1]), "the band");
        assert!(over.iter().any(|m| m.fill == colours[2]), "the ground of its numbers");
        assert!(over.iter().any(|m| m.colour == colours[3]), "and the numbers");
        figure.set_colour(names[0], Rgba::new(0.0, 0.0, 0.0, -1.0)).unwrap();
        let over = figure.scene().unwrap().over;
        assert!(!over.iter().any(|m| m.fill == colours[0]), "and the theme's again");
    }

    #[test]
    fn lines_on_the_colour_axis_take_their_value_s_colour() {
        let mut figure = figure_of(&[ramp(40, 0.0, 1.0), ramp(40, 1.0, 1.0), ramp(40, 2.0, 1.0)]);
        for (line, value) in [(0, 1.0), (1, 4.0), (2, f64::NAN)] {
            figure.set_line_bool(line, "colourByValue", true).unwrap();
            figure.set_line_number(line, "colourValue", value).unwrap();
        }
        let scene = figure.scene().unwrap();
        let axis = scene.colour_axis.as_ref().unwrap();
        assert_eq!((axis.low, axis.high), (1.0, 4.0));
        let first = ramp_colour("viridis", 0.0, false).unwrap();
        let last = ramp_colour("viridis", 1.0, false).unwrap();
        assert_eq!(ramp_colour("viridis", 0.0, true).unwrap(), last);
        let close =
            |a: Rgba, b: Rgba| (a.red - b.red).abs() < 1e-9 && (a.blue - b.blue).abs() < 1e-9;
        assert!(close(scene.lines[0].colour, first));
        assert!(close(scene.lines[1].colour, last));
        assert!(figure.get_colour("colourMissing").unwrap().alpha < 0.0);
        figure.set_colour("colourMissing", Rgba::new(1.0, 0.0, 0.0, 1.0)).unwrap();
        let again = figure.scene().unwrap();
        assert!(close(again.lines[2].colour, Rgba::new(1.0, 0.0, 0.0, 1.0)));
        assert!(figure.line_number(2, "colourValue").unwrap().is_nan());
        assert!(ramp_colour("rainbow", 0.5, false).is_err());
    }

    #[test]
    fn a_path_turns_back_on_itself_and_is_picked_by_its_segments() {
        let mut figure = Figure::new();
        let x = [0.0, 4.0, 4.0, 0.0, 0.0, 2.0];
        let y = [0.0, 0.0, 4.0, 4.0, 0.0, 2.0];
        let line = figure.add_path(&x, &y, "contour").unwrap();
        assert_eq!(figure.line_kind(line), LineKind::Path);
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.set_bool("legend", false).unwrap();
        let scene = figure.scene().unwrap();
        let drawn = &scene.lines[0];
        assert_eq!(drawn.kind, LineKind::Path);
        assert_eq!(drawn.runs.len(), 1);
        assert_eq!(drawn.runs[0].len(), x.len());
        // Two thirds along the first side, off it a little: the side's far end.
        let (a, b) = (drawn.runs[0][0], drawn.runs[0][1]);
        let picked = figure.point_at(a[0] + (b[0] - a[0]) * 0.66, a[1] - 3.0, 12.0, false).unwrap();
        assert_eq!((picked.line, picked.element), (0, 1));
        assert!(figure.set_line_time(line, Some(&[0.0; 6])).is_err());
        assert!(figure.add_path(&[0.0, 1.0], &[0.0], "short").is_err());
    }

    #[test]
    fn bins_are_an_area_under_every_line_and_its_edge() {
        let mut figure = Figure::new();
        let line = figure
            .add_bins(&[0.0, 1.0, 2.0, 3.0, 4.0], &[2.0, 5.0, f64::NAN, 1.0], "counts")
            .unwrap();
        assert_eq!(figure.line_kind(line), LineKind::Bins);
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        let scene = figure.scene().unwrap();
        let bins = &scene.lines[0];
        assert_eq!(bins.kind, LineKind::Bins);
        assert_eq!((bins.area.len(), bins.rings.len(), bins.runs.len()), (18, 2, 2));
        // From the first bar's top, through pixels and back.
        let start = bins.ring_values[0][0];
        assert!(start[0].abs() < 1e-9 && (start[1] - 2.0).abs() < 1e-9);
        assert!((bins.fill.alpha - bins.colour.alpha * 0.35).abs() < 1e-12);
        assert!(figure.add_bins(&[0.0, 1.0], &[1.0, 2.0], "short").is_err());
        assert!(figure.add_bins(&[0.0, 2.0, 1.0], &[1.0, 2.0], "backwards").is_err());
    }

    #[test]
    fn a_band_is_an_area_between_two_curves_read_as_both() {
        let mut figure = Figure::new();
        let low: Vec<f64> = (0..=100).map(|i| i as f64 / 10.0).collect();
        let high: Vec<f64> = low.iter().map(|v| v + 2.0).collect();
        let line = figure.add_band(&low, &high, "spread").unwrap();
        assert_eq!(figure.line_kind(line), LineKind::Band);
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.set_bool("legend", false).unwrap();
        let scene = figure.scene().unwrap();
        let band = &scene.lines[0];
        assert_eq!(band.kind, LineKind::Band);
        assert_eq!(band.rings.len(), 1);
        assert!(!band.area.is_empty() && band.runs.is_empty());
        assert!((band.fill.alpha - band.colour.alpha * 0.25).abs() < 1e-12);
        let [x, y] = figure.pixel_at(40.0, 5.0, None).unwrap();
        figure.hover(x, y).unwrap();
        let reading = figure.scene().unwrap().reading.unwrap();
        assert_eq!(reading.element, 40);
        assert_eq!(reading.y_text, "4\u{2013}6");
        assert!(figure.add_band(&[0.0, 1.0], &[1.0], "short").is_err());
    }

    #[test]
    fn a_map_is_an_image_of_tiles_read_as_the_value_under_the_pointer() {
        let mut figure = Figure::new();
        let values = [0.0, 1.0, 2.0, 3.0, 4.0, 5.0];
        let line = figure.add_grid(&[0.0, 1.0, 2.0], &[0.0, 10.0], &values, "map").unwrap();
        assert_eq!(figure.line_kind(line), LineKind::Grid);
        figure.set_size(800.0, 500.0, 1.0).unwrap();
        figure.set_bool("legend", false).unwrap();
        let mask = [true, false, false, false, false, false];
        figure.set_grid_mask(line, Some(&mask), Rgba::new(0.5, 0.5, 0.5, 1.0), true).unwrap();
        let scene = figure.scene().unwrap();
        assert_eq!(scene.lines[0].kind, LineKind::Grid);
        assert!(scene.lines[0].image.is_some() && scene.lines[0].runs.is_empty());
        let [x, y] = figure.pixel_at(1.2, 9.0, None).unwrap();
        figure.hover(x, y).unwrap();
        let reading = figure.scene().unwrap().reading.unwrap();
        assert_eq!(reading.element, 4);
        assert_eq!(reading.value, 4.0);
        figure.set_grid(line, &[0.0, 2.0], &[0.0, 10.0], &[1.0, 2.0, 3.0, 4.0]).unwrap();
        figure.set_grid_mask(line, None, Rgba::default(), false).unwrap();
        assert!(figure.add_grid(&[0.0, 1.0], &[0.0], &[1.0], "short").is_err());
        assert!(figure.add_grid(&[1.0, 0.0], &[0.0], &[1.0, 2.0], "back").is_err());
    }

    #[test]
    fn a_figure_can_move_to_another_thread() {
        let mut figure = figure_of(&[ramp(100, 0.0, 1.0)]);
        let scene = std::thread::spawn(move || figure.scene().unwrap()).join().unwrap();
        assert_eq!(scene.lines.len(), 1);
    }
}
