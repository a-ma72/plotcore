// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

//! A plotcore figure in egui.
//!
//! [`PlotView`] does what a host does and nothing more: it tells the figure
//! its size and how egui's fonts measure, hands it egui's pointer and wheel
//! events, and paints the [`Scene`] that comes back. Nothing here decides
//! where a tick goes or what a gesture does, which is what makes this the
//! plot the Qt and Python hosts draw.
//!
//! A line is painted as plotcore's own triangles ([`Strokes::Triangles`]), the
//! stroke the C++ library builds for a host that fills them -- or as a
//! polyline egui feathers itself ([`Strokes::Feathered`]), which antialiases a
//! hairline where a mesh cannot.
//!
//! A scatter is its markers, each a shape egui feathers, in its own colour --
//! or, when it is dense, the image of the pane plotcore painted, which is
//! uploaded into a texture kept from frame to frame ([`Pictures`]) and drawn
//! on the pane's device pixels.
//!
//! One rule about where a scene is made: plotcore measures text by calling
//! back into egui's fonts, which takes the context's lock, so the figure is
//! never asked for a scene from inside `ui.input(...)` or any other closure
//! that holds it.

use std::collections::HashMap;

use egui::epaint::{Mesh, PathStroke, TextShape};
use egui::{
    Color32, ColorImage, CornerRadius, Event, FontFamily, FontId, MouseWheelUnit, Painter,
    PointerButton, Pos2, Rect, Response, Sense, Shape, Stroke, StrokeKind, TextureHandle,
    TextureId, TextureOptions, Ui, Vec2,
};
use plotcore::{
    Align, Button, DrawnLine, Figure, Image, LineKind, Mark, MarkKind, MarkerShape, Modifiers,
    Rgba, Scene, SceneRequest, TextRole, FORM_AREAS, FORM_BARS, FORM_IMAGE, FORM_RUNS,
    FORM_TRIANGLES, MARKER_SQUARE,
};

/// The textures a scene's images are painted from, kept from frame to frame:
/// a scatter's image is uploaded into the texture it had last frame rather than
/// into a new one, and a texture is let go of only with this.
#[derive(Default)]
pub struct Pictures {
    textures: Vec<TextureHandle>,
}

impl Pictures {
    /// Image `slot` of a scene, uploaded.
    fn texture(&mut self, ctx: &egui::Context, slot: usize, image: &Image) -> TextureId {
        let pixels = pixels_of(image, ctx.input(|i| i.max_texture_side));
        // On the pane's own device pixels, so each texel is one: nothing to blend.
        let options = TextureOptions::NEAREST;
        if let Some(handle) = self.textures.get_mut(slot) {
            handle.set(pixels, options);
            return handle.id();
        }
        let handle = ctx.load_texture(format!("plotcore image {slot}"), pixels, options);
        let id = handle.id();
        self.textures.push(handle);
        id
    }
}

/// An image's pixels in as many texels as a texture may have a side: all of
/// them but where a pane is wider than that, which egui panics at. There every
/// so many are left out, and the image is painted as large as it is, coarser.
fn pixels_of(image: &Image, most: usize) -> ColorImage {
    let (width, height) = (image.width.min(most), image.height.min(most));
    if (width, height) == (image.width, image.height) {
        return ColorImage::from_rgba_premultiplied([width, height], &image.rgba);
    }
    let mut rgba = Vec::with_capacity(width * height * 4);
    for y in 0..height {
        let row = &image.rgba[y * image.height / height * image.width * 4..];
        for x in 0..width {
            rgba.extend_from_slice(&row[x * image.width / width * 4..][..4]);
        }
    }
    ColorImage::from_rgba_premultiplied([width, height], &rgba)
}

/// How a line's stroke is painted.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Strokes {
    /// plotcore's triangles, as an egui mesh.
    #[default]
    Triangles,
    /// The runs as polylines, feathered by egui's tessellator.
    Feathered,
}

/// A figure, its input state and its last frame, as one egui widget.
pub struct PlotView {
    pub figure: Figure,
    pub strokes: Strokes,
    last: Option<Scene>,
    /// The button held down on the plot, and where it went down.
    held: Option<(Button, [f64; 2])>,
    inside: bool,
    families: [FontFamily; ROLES],
    measured: Option<[FontId; ROLES]>,
    changed: bool,
    pictures: Pictures,
    selection: u64,
    label: Option<String>,
    painted: Option<Painted>,
    asked: u64,
}

/// What a view keeps of the frame it painted last, so that it paints it again
/// rather than asking for it again: the figure's generation and the lines' at
/// the time, where and how they were painted, and the lines' shapes.
///
/// 6.9 of docs/metasim-needs.md. A figure shown was asked for its scene in
/// every frame, and 200 lines of 500 points cost 8.4 ms of plotcore's time,
/// past an 8 ms frame, whether anything had moved or not -- metasim-predict
/// drew more than 50 runs as their envelope for it, and a page of 36 figures
/// or of two or three paid it for each. Now a frame in which nothing changed
/// asks for nothing, and one in which only the pointer moved asks for a scene
/// without its lines and paints the lines' shapes it kept.
struct Painted {
    generation: u64,
    lines: u64,
    offset: Vec2,
    strokes: Strokes,
    pixels_per_point: f32,
    shapes: Vec<Shape>,
    /// The shapes of each drawing, found by its stamp: a line whose stamp is
    /// what it was is painted from these rather than meshed again.
    held: HeldShapes,
}

/// What a wheel notch is in egui's units, as Qt counts it: 120 eighths of a
/// degree. egui reports a notch as one line, or as this many points.
const POINTS_PER_NOTCH: f32 = 50.0;

pub fn colour(c: Rgba) -> Color32 {
    let byte = |v: f64| (v.clamp(0.0, 1.0) * 255.0).round() as u8;
    Color32::from_rgba_unmultiplied(byte(c.red), byte(c.green), byte(c.blue), byte(c.alpha))
}

fn modifiers(m: egui::Modifiers) -> Modifiers {
    let mut out = Modifiers::NONE;
    if m.shift {
        out |= Modifiers::SHIFT;
    }
    if m.ctrl || m.mac_cmd {
        out |= Modifiers::CONTROL;
    }
    if m.alt {
        out |= Modifiers::ALT;
    }
    out
}

fn button(b: PointerButton) -> Option<Button> {
    match b {
        PointerButton::Primary => Some(Button::Left),
        PointerButton::Middle => Some(Button::Middle),
        PointerButton::Secondary => Some(Button::Right),
        _ => None,
    }
}

fn egui_button(b: Button) -> PointerButton {
    match b {
        Button::Left => PointerButton::Primary,
        Button::Middle => PointerButton::Middle,
        Button::Right => PointerButton::Secondary,
    }
}

/// The sizes a letter is written in, in points.
const LEAST_FONT: f64 = 1.0;
const LARGEST_FONT: f64 = 200.0;

/// How many faces a scene is set in.
const ROLES: usize = TextRole::ALL.len();

/// How tall a digit of a font is: what is inked of it, and not the line it is
/// on. For [`Figure::set_text_measure_digits`], where a host measures a figure
/// of its own as a [`PlotView`] does.
pub fn digit_height(ctx: &egui::Context, font: &FontId) -> f64 {
    // egui knows of a glyph how many whole pixels it is in. Of a small one that
    // is as much as a tenth too many.
    const LARGE: f32 = 64.0;
    let large = FontId::new(LARGE, font.family.clone());
    let digit = ctx.fonts_mut(|f| f.layout_no_wrap("0".to_owned(), large, Color32::WHITE));
    f64::from(digit.mesh_bounds.height() * font.size / LARGE)
}

fn role_slot(role: TextRole) -> usize {
    TextRole::ALL.iter().position(|r| *r == role).unwrap_or(0)
}

impl PlotView {
    pub fn new(figure: Figure) -> Self {
        Self {
            figure,
            strokes: Strokes::default(),
            last: None,
            held: None,
            inside: false,
            families: std::array::from_fn(|_| FontFamily::Proportional),
            measured: None,
            changed: false,
            pictures: Pictures::default(),
            selection: 0,
            label: None,
            painted: None,
            asked: 0,
        }
    }

    /// How many scenes this view has asked its figure for: a frame in which
    /// nothing changed asks for none.
    pub fn scenes_asked(&self) -> u64 {
        self.asked
    }

    /// The name the plot is found by -- by a screen reader, and by a test
    /// that finds widgets by AccessKit role and name. It is an image to
    /// AccessKit, the role a chart has, named this; with none it is a widget
    /// of no name, as any egui widget that gives none.
    #[must_use]
    pub fn with_label(mut self, label: impl Into<String>) -> Self {
        self.label = Some(label.into());
        self
    }

    pub fn set_label(&mut self, label: Option<String>) {
        self.label = label;
    }

    pub fn label(&self) -> Option<&str> {
        self.label.as_deref()
    }

    /// Whether a click or a band changed what is selected of a scatter since
    /// this was last asked.
    pub fn selection_changed(&mut self) -> bool {
        let version = self.figure.selection_version();
        let changed = version != self.selection;
        self.selection = version;
        changed
    }

    /// The last frame painted, for the reading, the view or a test.
    pub fn last_scene(&self) -> Option<&Scene> {
        self.last.as_ref()
    }

    /// Whether the last `show` moved the view, a line or the reading.
    pub fn changed(&self) -> bool {
        self.changed
    }

    /// The face a role is set in: its family, egui's proportional font until
    /// [`set_family`](Self::set_family) says another, at the figure's size for
    /// it -- held to what egui can write in: a letter larger than the texture
    /// its letters are kept in is a panic, and one of no size as well.
    pub fn font(&self, role: TextRole) -> FontId {
        let size = self.figure.style(role.style_name()).unwrap_or(10.0);
        let size = size.clamp(LEAST_FONT, LARGEST_FONT) as f32;
        FontId::new(size, self.families[role_slot(role)].clone())
    }

    /// Set a role in another family: numbers in a monospaced one, names in the
    /// host's own. The exponent of a power on a logarithmic axis is in
    /// `TickMinor`'s, beside its base in `Tick`'s. egui panics on a family its
    /// fonts do not have, when it is first written in.
    pub fn set_family(&mut self, role: TextRole, family: FontFamily) {
        self.families[role_slot(role)] = family;
    }

    fn fonts(&self) -> [FontId; ROLES] {
        TextRole::ALL.map(|role| self.font(role))
    }

    /// Hand plotcore egui's fonts to measure with, again when a size or a
    /// family changes.
    fn measure_with(&mut self, ctx: &egui::Context) {
        let fonts = self.fonts();
        if self.measured.as_ref() == Some(&fonts) {
            return;
        }
        let (across, down, digit) = (fonts.clone(), fonts.clone(), fonts.clone());
        let (wide, tall, high) = (ctx.clone(), ctx.clone(), ctx.clone());
        let width =
            Box::new(move |text: &str, role: TextRole| {
                let font = across[role_slot(role)].clone();
                f64::from(wide.fonts_mut(|f| {
                    f.layout_no_wrap(text.to_owned(), font, Color32::WHITE).size().x
                }))
            });
        let height = Box::new(move |role: TextRole| {
            let font = &down[role_slot(role)];
            f64::from(tall.fonts_mut(|f| f.row_height(font)))
        });
        let digits = Box::new(move |role: TextRole| digit_height(&high, &digit[role_slot(role)]));
        if self.figure.set_text_measure_digits(width, height, digits).is_ok() {
            self.measured = Some(fonts);
        }
    }

    /// Lay the figure out in all the room `ui` has, hand it this frame's
    /// input, and paint it.
    pub fn show(&mut self, ui: &mut Ui) -> Response {
        let (rect, response) = ui.allocate_exact_size(ui.available_size(), Sense::click_and_drag());
        self.show_in(ui, rect, response)
    }

    fn show_in(&mut self, ui: &mut Ui, rect: Rect, response: Response) -> Response {
        self.changed = false;
        let ctx = ui.ctx().clone();
        self.measure_with(&ctx);
        let _ = self.figure.set_size(
            f64::from(rect.width()),
            f64::from(rect.height()),
            f64::from(ctx.pixels_per_point()),
        );

        // Cloned out of the input first: the figure measures text through the
        // context, and must not be called while the input holds it.
        let events = ui.input(|i| i.events.clone());
        let local = |p: Pos2| (f64::from(p.x - rect.min.x), f64::from(p.y - rect.min.y));
        // The events are the window's and not this widget's: one in its
        // rectangle is for a menu, a window or a dialog where that is over it,
        // and for nothing where the widget is disabled.
        let enabled = ui.is_enabled();
        let layer = ui.layer_id();
        let on = |p: Pos2| {
            enabled && rect.contains(p) && ctx.layer_id_at(p).is_none_or(|top| top == layer)
        };
        // A button that came up while the plot was not shown -- on another page,
        // in a window that was closed -- is let go of first, or the plot would
        // go on dragging after a pointer that holds nothing. Nobody said where
        // it came up, so it is a drag that went back to where it began.
        if let Some((which, [x, y])) = self.held {
            let held = egui_button(which);
            let said = events.iter().any(|event| {
                matches!(event, Event::PointerButton { button, pressed: false, .. } if *button == held)
            });
            if !said && !ui.input(|i| i.pointer.button_down(held)) {
                let _ = self.figure.move_to(x + 100.0, y + 100.0, Modifiers::NONE);
                let _ = self.figure.move_to(x, y, Modifiers::NONE);
                let _ = self.figure.release(x, y, which, Modifiers::NONE);
                self.held = None;
                self.changed = true;
            }
        }
        for event in events {
            match event {
                Event::PointerMoved(pos) => {
                    if self.held.is_some() || on(pos) {
                        let (x, y) = local(pos);
                        let keys = modifiers(ui.input(|i| i.modifiers));
                        let _ = self.figure.move_to(x, y, keys);
                        self.inside = true;
                        self.changed |= self.held.is_some();
                    } else if self.inside {
                        let _ = self.figure.leave();
                        self.inside = false;
                    }
                }
                Event::PointerGone if self.inside && self.held.is_none() => {
                    let _ = self.figure.leave();
                    self.inside = false;
                }
                Event::PointerButton { pos, button: which, pressed, modifiers: keys } => {
                    let Some(which) = button(which) else { continue };
                    let (x, y) = local(pos);
                    if pressed && on(pos) && self.held.is_none() {
                        let _ = self.figure.press(x, y, which, modifiers(keys));
                        self.held = Some((which, [x, y]));
                    } else if !pressed && self.held.is_some_and(|(held, _)| held == which) {
                        let _ = self.figure.release(x, y, which, modifiers(keys));
                        self.held = None;
                        self.changed = true;
                    }
                }
                Event::MouseWheel { unit, delta, modifiers: keys, .. } => {
                    let Some(pos) = ui.input(|i| i.pointer.latest_pos()) else { continue };
                    if !on(pos) || !self.figure.takes_wheel(modifiers(keys)) {
                        continue;
                    }
                    // Shift turns a vertical wheel horizontal on some platforms.
                    let notches = if delta.y != 0.0 { delta.y } else { delta.x };
                    let notches = match unit {
                        MouseWheelUnit::Point => notches / POINTS_PER_NOTCH,
                        MouseWheelUnit::Line => notches,
                        MouseWheelUnit::Page => notches * 3.0,
                    };
                    let (x, y) = local(pos);
                    let _ = self.figure.wheel(x, y, f64::from(notches) * 120.0, modifiers(keys));
                    self.changed = true;
                }
                _ => {}
            }
        }
        // egui scrolls a ScrollArea by the wheel's smoothed delta, frames after
        // the event, wherever the pointer is over it. While the figure takes
        // the wheel that is the figure's, and the page under it stays where it
        // is; a wheel the figure leaves (wheelZoom) scrolls the page.
        let over = ui.input(|i| i.pointer.latest_pos()).is_some_and(on);
        if over && self.figure.takes_wheel(modifiers(ui.input(|i| i.modifiers))) {
            ui.input_mut(|i| i.smooth_scroll_delta = Vec2::ZERO);
        }
        if response.double_clicked_by(PointerButton::Primary) {
            if let Some(pos) = response.interact_pointer_pos() {
                let (x, y) = local(pos);
                let _ = self.figure.double_click(x, y, Button::Left);
                self.changed = true;
            }
        }

        let painter = ui.painter_at(rect);
        let offset = rect.min.to_vec2();
        let pixels_per_point = ctx.pixels_per_point();
        let strokes = self.strokes;
        let placed = |p: &Painted| {
            p.offset == offset && p.strokes == strokes && p.pixels_per_point == pixels_per_point
        };
        let generation = self.figure.generation();
        let unchanged = self.last.is_some()
            && self.painted.as_ref().is_some_and(|p| p.generation == generation && placed(p));
        if !unchanged {
            // The lines held, which the figure leaves out while they are what
            // it would draw in these forms.
            let held = self.painted.as_ref().map_or(0, |p| p.lines);
            let request =
                SceneRequest { forms: forms(strokes), lines_held: held, ..SceneRequest::default() };
            self.asked += 1;
            if let Ok(mut scene) = self.figure.scene_for(&request) {
                let kept = scene.lines_left_out && self.last.is_some();
                if kept {
                    // The scene is the whole frame for last_scene: its lines are
                    // the ones held, and go on being.
                    scene.lines = self.last.take().map(|last| last.lines).unwrap_or_default();
                }
                let (shapes, held) = match self.painted.take() {
                    Some(painted) if kept && placed(&painted) => (painted.shapes, painted.held),
                    Some(painted) if placed(&painted) => line_shapes_held(
                        &painter,
                        offset,
                        &scene,
                        strokes,
                        &mut self.pictures,
                        &painted.held,
                    ),
                    _ => line_shapes_held(
                        &painter,
                        offset,
                        &scene,
                        strokes,
                        &mut self.pictures,
                        &HashMap::new(),
                    ),
                };
                self.painted = Some(Painted {
                    generation: self.figure.generation(),
                    lines: scene.lines_generation,
                    offset,
                    strokes,
                    pixels_per_point,
                    shapes,
                    held,
                });
                self.last = Some(scene);
            }
        }
        if let (Some(scene), Some(painted)) = (&self.last, &self.painted) {
            let fonts = self.fonts();
            paint_frame(&painter, offset, scene, &fonts, &painted.shapes);
        }
        if let Some(label) = &self.label {
            let enabled = ui.is_enabled();
            response.widget_info(|| egui::WidgetInfo::labeled(egui::Role::Image, enabled, label));
        }
        response
    }
}

/// The forms of a line a view asks plotcore for: what it paints, and the runs.
///
/// Each form is the whole of every line again, and a scene is made in every
/// frame a view is shown. Asked for all of them, a frame of 200 lines of 500
/// points cost 13.7 ms of plotcore's time, more than an 8 ms frame, a third of
/// it on strips and values that nothing here paints; asked for these, 8.4 ms
/// with triangles and 0.8 ms feathered, where the triangles are not wanted.
/// The runs are kept whichever way a line is painted: a host's tests read them
/// from [`last_scene`](PlotView::last_scene) to click on a line, and they cost
/// a tenth of the triangles.
fn forms(strokes: Strokes) -> i32 {
    let stroke = match strokes {
        Strokes::Triangles => FORM_TRIANGLES,
        Strokes::Feathered => 0,
    };
    FORM_RUNS | FORM_BARS | FORM_IMAGE | FORM_AREAS | stroke
}

fn pos(offset: Vec2, x: f64, y: f64) -> Pos2 {
    Pos2::new(x as f32, y as f32) + offset
}

fn draw_text(painter: &Painter, offset: Vec2, text: &Mark, fonts: &[FontId; ROLES]) {
    let ink = colour(text.colour);
    let base = if text.base.is_empty() { text.text.clone() } else { text.base.clone() };
    let base = painter.layout_no_wrap(base, fonts[role_slot(text.role)].clone(), ink);
    let exponent = (!text.exponent.is_empty()).then(|| {
        painter.layout_no_wrap(
            text.exponent.clone(),
            fonts[role_slot(TextRole::TickMinor)].clone(),
            ink,
        )
    });
    let width = base.size().x + exponent.as_ref().map_or(0.0, |e| e.size().x);
    let height = base.size().y;
    let shift = |align: Align, extent: f32| match align {
        Align::Start => 0.0,
        Align::Middle => -extent / 2.0,
        Align::End => -extent,
    };
    let (left, top) = (shift(text.across, width), shift(text.down, height));
    let at = pos(offset, text.x0, text.y0);
    // Turned clockwise about `at`, and aligned in the turned frame.
    let angle = (text.turn as f32).to_radians();
    let (sin, cos) = angle.sin_cos();
    let place = |dx: f32, dy: f32| at + Vec2::new(dx * cos - dy * sin, dx * sin + dy * cos);
    let raise = text.raise as f32;
    painter.add(TextShape::new(place(left, top), base.clone(), ink).with_angle(angle));
    if let Some(exponent) = exponent {
        painter.add(
            TextShape::new(place(left + base.size().x, top - raise), exponent, ink)
                .with_angle(angle),
        );
    }
}

/// One marker, as plotcore's MarkerShape says: `radius` and `edge` in points,
/// a band or bars `edge` wide inside the outline where it is not an area.
fn paint_marker(
    painter: &Painter,
    centre: Pos2,
    shape: MarkerShape,
    filled: bool,
    radius: f64,
    edge: f64,
    ink: Color32,
) {
    let mut shapes = Vec::with_capacity(2);
    marker_shapes(&mut shapes, centre, shape, filled, radius, edge, ink);
    painter.extend(shapes);
}

/// The same marker as shapes, for a list that is kept and painted again.
fn marker_shapes(
    out: &mut Vec<Shape>,
    centre: Pos2,
    shape: MarkerShape,
    filled: bool,
    radius: f64,
    edge: f64,
    ink: Color32,
) {
    let (r, e) = (radius as f32, edge as f32);
    let bar = Stroke::new(e, ink);
    let side = r * MARKER_SQUARE as f32;
    match shape {
        MarkerShape::Circle if filled => {
            out.push(Shape::circle_filled(centre, r, ink));
        }
        MarkerShape::Circle => {
            out.push(Shape::circle_stroke(centre, r - e / 2.0, bar));
        }
        MarkerShape::Square => {
            let square = Rect::from_center_size(centre, Vec2::splat(2.0 * side));
            if filled {
                out.push(Shape::rect_filled(square, CornerRadius::ZERO, ink));
            } else {
                out.push(Shape::rect_stroke(square, CornerRadius::ZERO, bar, StrokeKind::Inside));
            }
        }
        MarkerShape::Diamond => {
            // The band's middle is half an edge inside the outline, which on a
            // side turned 45 degrees is sqrt(2) times as far along an axis.
            let inset = if filled { 0.0 } else { e / 2.0 };
            let reach = (side - inset) * std::f32::consts::SQRT_2;
            let corners = vec![
                centre + Vec2::new(0.0, -reach),
                centre + Vec2::new(reach, 0.0),
                centre + Vec2::new(0.0, reach),
                centre + Vec2::new(-reach, 0.0),
            ];
            if filled {
                out.push(Shape::convex_polygon(corners, ink, Stroke::NONE));
            } else {
                out.push(Shape::closed_line(corners, bar));
            }
        }
        MarkerShape::Plus => {
            out.push(Shape::line_segment(
                [centre - Vec2::new(r, 0.0), centre + Vec2::new(r, 0.0)],
                bar,
            ));
            out.push(Shape::line_segment(
                [centre - Vec2::new(0.0, r), centre + Vec2::new(0.0, r)],
                bar,
            ));
        }
        MarkerShape::Cross => {
            out.push(Shape::line_segment(
                [centre - Vec2::new(r, r), centre + Vec2::new(r, r)],
                bar,
            ));
            out.push(Shape::line_segment(
                [centre + Vec2::new(-r, r), centre + Vec2::new(r, -r)],
                bar,
            ));
        }
    }
}

/// How far past what is painted a dashed box still has its outline, in points.
const FAR_DASHES: f32 = 1000.0;

fn paint_mark(
    painter: &Painter,
    pane: &Painter,
    offset: Vec2,
    mark: &Mark,
    fonts: &[FontId; ROLES],
) {
    let painter = if mark.clipped { pane } else { painter };
    let edge = Stroke::new(mark.width as f32, colour(mark.stroke));
    let fill = colour(mark.fill);
    match mark.kind {
        MarkKind::Segment => {
            painter
                .line_segment([pos(offset, mark.x0, mark.y0), pos(offset, mark.x1, mark.y1)], edge);
        }
        MarkKind::Box => {
            let r =
                Rect::from_two_pos(pos(offset, mark.x0, mark.y0), pos(offset, mark.x1, mark.y1));
            let corners = CornerRadius::same(mark.radius.round().clamp(0.0, 255.0) as u8);
            if mark.fill_to.alpha > 0.0 {
                // The colour bar's ramp: a quad from the fill at its top to
                // fill_to at its foot, which egui blends between its vertices.
                let (top, foot) = (fill, colour(mark.fill_to));
                let mut ramp = Mesh::default();
                ramp.colored_vertex(r.left_top(), top);
                ramp.colored_vertex(r.right_top(), top);
                ramp.colored_vertex(r.right_bottom(), foot);
                ramp.colored_vertex(r.left_bottom(), foot);
                ramp.add_triangle(0, 1, 2);
                ramp.add_triangle(0, 2, 3);
                painter.add(Shape::mesh(ramp));
            } else if mark.fill.alpha > 0.0 {
                painter.rect_filled(r, corners, fill);
            }
            // Filled to its bounds, and edged inside them.
            if mark.width > 0.0 {
                if mark.dashed {
                    // As many dashes as can be seen: egui walks the outline dash
                    // by dash, out of sight as well, and for a dash of no
                    // length without end.
                    let near = r.intersect(painter.clip_rect().expand(FAR_DASHES));
                    let inner = near.shrink(mark.width as f32 / 2.0);
                    let path = [
                        inner.left_top(),
                        inner.right_top(),
                        inner.right_bottom(),
                        inner.left_bottom(),
                        inner.left_top(),
                    ];
                    let dash = (4.0 * mark.width as f32).max(1.0);
                    painter.extend(Shape::dashed_line(&path, edge, dash, dash));
                } else {
                    painter.rect_stroke(r, corners, edge, StrokeKind::Inside);
                }
            }
        }
        MarkKind::Circle => {
            let centre = pos(offset, mark.x0, mark.y0);
            if mark.fill.alpha > 0.0 {
                painter.circle_filled(centre, mark.radius as f32, fill);
            }
            if mark.width > 0.0 {
                painter.circle_stroke(centre, mark.radius as f32, edge);
            }
        }
        MarkKind::Marker => {
            let filled = mark.fill.alpha > 0.0;
            let ink = colour(if filled { mark.fill } else { mark.stroke });
            let centre = pos(offset, mark.x0, mark.y0);
            paint_marker(painter, centre, mark.shape, filled, mark.radius, mark.width, ink);
        }
        MarkKind::Text => draw_text(painter, offset, mark, fonts),
    }
}

/// Paint `scene` with `painter`, `offset` from its pane origin: all a host
/// other than [`PlotView`] needs to draw a figure in egui. Every colour, width
/// and place is the scene's; `pictures` holds the textures a scatter's image
/// is painted from, and lives as long as the host draws.
pub fn paint_scene(
    painter: &Painter,
    offset: Vec2,
    scene: &Scene,
    fonts: &[FontId; ROLES],
    strokes: Strokes,
    pictures: &mut Pictures,
) {
    let lines = line_shapes(painter, offset, scene, strokes, pictures);
    paint_frame(painter, offset, scene, fonts, &lines);
}

/// The scene around its lines: the ground, what is under the lines, `lines`
/// -- the shapes [`line_shapes`] made of them, for this scene or for the lines
/// it left out because they were held -- and what is over them.
pub fn paint_frame(
    painter: &Painter,
    offset: Vec2,
    scene: &Scene,
    fonts: &[FontId; ROLES],
    lines: &[Shape],
) {
    let whole =
        Rect::from_min_size(offset.to_pos2(), Vec2::new(scene.width as f32, scene.height as f32));
    if scene.ground.alpha > 0.0 {
        painter.rect_filled(whole, CornerRadius::ZERO, colour(scene.ground));
    }
    let pane = painter.with_clip_rect(pane_rect(offset, scene));
    for mark in &scene.under {
        paint_mark(painter, &pane, offset, mark, fonts);
    }
    // A mesh is an Arc: painted again, it is shared, not copied.
    pane.extend(lines.iter().cloned());
    for mark in &scene.over {
        paint_mark(painter, &pane, offset, mark, fonts);
    }
}

fn pane_rect(offset: Vec2, scene: &Scene) -> Rect {
    Rect::from_min_size(
        pos(offset, scene.area.x, scene.area.y),
        Vec2::new(scene.area.width as f32, scene.area.height as f32),
    )
}

/// The shapes a scene's lines are painted as, in order, for a painter clipped
/// to the pane: every map's image, then every line's area, then every line --
/// its bars, its stroke and its markers, a scatter's image in its place among
/// them. What [`PlotView`] keeps and paints again while the lines are the ones
/// it holds.
pub fn line_shapes(
    painter: &Painter,
    offset: Vec2,
    scene: &Scene,
    strokes: Strokes,
    pictures: &mut Pictures,
) -> Vec<Shape> {
    // A map's image is the ground, under every area and every line.
    let mut shapes = Vec::new();
    let mut slot = 0;
    let mut blit = |image: &Image, slot: usize| {
        // On the device pixels it was painted for: its corner is one, and the
        // offset is put on one first, as the bars' is.
        let scale = painter.pixels_per_point();
        let origin = (offset * scale).round() / scale;
        let at = Rect::from_min_size(
            Pos2::new(image.rect.x as f32, image.rect.y as f32) + origin,
            Vec2::new(image.rect.width as f32, image.rect.height as f32),
        );
        let texture = pictures.texture(painter.ctx(), slot, image);
        let whole = Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0));
        Shape::image(texture, at, whole, Color32::WHITE)
    };
    for line in &scene.lines {
        if let (LineKind::Grid, Some(image)) = (line.kind, &line.image) {
            shapes.push(blit(image, slot));
            slot += 1;
        }
    }

    // Every line's area before any line, so a line drawn over a histogram
    // reads through it: triangles, since egui fills a path only where it is
    // convex, and one mesh, so no seam is blended twice.
    let mut areas = Mesh::default();
    for line in &scene.lines {
        if line.fill.alpha <= 0.0 {
            continue;
        }
        let fill = colour(line.fill);
        for p in &line.area {
            areas.colored_vertex(pos(offset, p[0], p[1]), fill);
        }
    }
    if !areas.vertices.is_empty() {
        areas.indices = (0..areas.vertices.len() as u32).collect();
        shapes.push(Shape::mesh(areas));
    }

    // What follows on one another as triangles is one mesh, for as many lines
    // as that is: egui copies every mesh it is given into one of its own, which
    // for a mesh a line is made room for again and again.
    let mut mesh = Mesh::default();
    let done = |mesh: &mut Mesh, shapes: &mut Vec<Shape>| {
        if !mesh.vertices.is_empty() {
            shapes.push(Shape::mesh(std::mem::take(mesh)));
        }
    };
    for (k, line) in scene.lines.iter().enumerate() {
        let ink = colour(line.colour);
        let at = |p: [f64; 2]| if line.shades.is_empty() { ink } else { colour(line.colour_at(p)) };
        if let Some(image) = line.image.as_ref().filter(|_| line.kind != LineKind::Grid) {
            // A dense scatter, in its place among the lines.
            done(&mut mesh, &mut shapes);
            shapes.push(blit(image, slot));
            slot += 1;
        }
        if mesh.vertices.is_empty() {
            reserve_for(&mut mesh, &scene.lines[k..], strokes);
        }
        if !line.bars.is_empty() {
            bars_into(&mut mesh, line, offset, painter.pixels_per_point());
        }
        match strokes {
            Strokes::Triangles => {
                let first = mesh.vertices.len() as u32;
                for p in &line.triangles {
                    mesh.colored_vertex(pos(offset, p[0], p[1]), at(*p));
                }
                mesh.indices.extend(first..mesh.vertices.len() as u32);
            }
            Strokes::Feathered => {
                if !line.runs.is_empty() {
                    done(&mut mesh, &mut shapes);
                }
                for run in &line.runs {
                    let points: Vec<Pos2> = run.iter().map(|p| pos(offset, p[0], p[1])).collect();
                    shapes.push(Shape::line(points, stroke_of(line, offset)));
                }
            }
        }
        if !line.markers.is_empty() {
            done(&mut mesh, &mut shapes);
        }
        // A scatter's markers each in a colour of their own, when they have
        // one, in the order given: the later over the earlier.
        let own = line.marker_colours.len() == line.markers.len();
        for (k, m) in line.markers.iter().enumerate() {
            let fill = if own { colour(line.marker_colours[k]) } else { ink };
            marker_shapes(
                &mut shapes,
                pos(offset, m[0], m[1]),
                line.marker_shape,
                line.marker_filled,
                line.marker_radius,
                line.marker_edge,
                fill,
            );
        }
    }
    done(&mut mesh, &mut shapes);

    shapes
}

/// The shapes of each drawing of a line, by its stamp and whether it is the
/// casing.
type HeldShapes = HashMap<(u64, bool), Vec<Shape>>;

/// The same shapes as [`line_shapes`], each drawing kept by its stamp: a line
/// whose stamp is what it was is taken from `held` rather than meshed again.
/// Maps and scatter images stay on the whole-scene path, whose textures are
/// numbered in the order they are painted.
fn line_shapes_held(
    painter: &Painter,
    offset: Vec2,
    scene: &Scene,
    strokes: Strokes,
    pictures: &mut Pictures,
    held: &HeldShapes,
) -> (Vec<Shape>, HeldShapes) {
    let pictured = scene.lines.iter().any(|line| line.image.is_some());
    if pictured {
        return (line_shapes(painter, offset, scene, strokes, pictures), HashMap::new());
    }
    let mut next = HashMap::new();
    let mut areas = Vec::new();
    let mut lines = Vec::new();
    for line in &scene.lines {
        let key = (line.stamp, line.casing);
        let shapes = if line.stamp != 0 { held.get(&key).cloned() } else { None }
            .unwrap_or_else(|| shapes_of_line(painter, offset, line, strokes));
        next.insert(key, shapes.clone());
        if line.fill.alpha > 0.0 && !line.area.is_empty() {
            areas.push(area_of_line(offset, line));
        }
        lines.extend(shapes);
    }
    let mut shapes = areas;
    shapes.extend(lines);
    (shapes, next)
}

fn area_of_line(offset: Vec2, line: &DrawnLine) -> Shape {
    let mut areas = Mesh::default();
    let fill = colour(line.fill);
    for p in &line.area {
        areas.colored_vertex(pos(offset, p[0], p[1]), fill);
    }
    areas.indices = (0..areas.vertices.len() as u32).collect();
    Shape::mesh(areas)
}

fn shapes_of_line(
    painter: &Painter,
    offset: Vec2,
    line: &DrawnLine,
    strokes: Strokes,
) -> Vec<Shape> {
    let mut shapes = Vec::new();
    let mut mesh = Mesh::default();
    reserve_for(&mut mesh, std::slice::from_ref(line), strokes);
    let done = |mesh: &mut Mesh, shapes: &mut Vec<Shape>| {
        if !mesh.vertices.is_empty() {
            shapes.push(Shape::mesh(std::mem::take(mesh)));
        }
    };
    let ink = colour(line.colour);
    let at = |p: [f64; 2]| if line.shades.is_empty() { ink } else { colour(line.colour_at(p)) };
    if !line.bars.is_empty() {
        bars_into(&mut mesh, line, offset, painter.pixels_per_point());
    }
    match strokes {
        Strokes::Triangles => {
            let first = mesh.vertices.len() as u32;
            for p in &line.triangles {
                mesh.colored_vertex(pos(offset, p[0], p[1]), at(*p));
            }
            mesh.indices.extend(first..mesh.vertices.len() as u32);
        }
        Strokes::Feathered => {
            if !line.runs.is_empty() {
                done(&mut mesh, &mut shapes);
            }
            for run in &line.runs {
                let points: Vec<Pos2> = run.iter().map(|p| pos(offset, p[0], p[1])).collect();
                shapes.push(Shape::line(points, stroke_of(line, offset)));
            }
        }
    }
    if !line.markers.is_empty() {
        done(&mut mesh, &mut shapes);
    }
    let own = line.marker_colours.len() == line.markers.len();
    for (k, m) in line.markers.iter().enumerate() {
        let fill = if own { colour(line.marker_colours[k]) } else { ink };
        marker_shapes(
            &mut shapes,
            pos(offset, m[0], m[1]),
            line.marker_shape,
            line.marker_filled,
            line.marker_radius,
            line.marker_edge,
            fill,
        );
    }
    done(&mut mesh, &mut shapes);
    shapes
}

/// Make room in `mesh` for the first of `lines` and those after it that go into
/// the same one, so that it is made once and not grown.
fn reserve_for(mesh: &mut Mesh, lines: &[DrawnLine], strokes: Strokes) {
    let (mut corners, mut indices) = (0, 0);
    for line in lines {
        // A bar is seldom more than what covers its pixels whole and an end of
        // it either way.
        corners += line.bars.len() / 2 * 12;
        indices += line.bars.len() / 2 * 18;
        if strokes == Strokes::Triangles {
            corners += line.triangles.len();
            indices += line.triangles.len();
        } else if !line.runs.is_empty() {
            break;
        }
        if !line.markers.is_empty() {
            break;
        }
    }
    mesh.reserve_vertices(corners);
    mesh.reserve_triangles(indices / 3);
}

/// What a line's runs are stroked with, the plot drawn `offset` from where its
/// scene has it: its colour, or its colours by height, which egui asks for at
/// every corner. The runs are cut where one colour changes into the next, so
/// what is between two corners is right too.
pub fn stroke_of(line: &DrawnLine, offset: Vec2) -> PathStroke {
    let width = line.width as f32;
    if line.shades.is_empty() {
        return PathStroke::new(width, colour(line.colour));
    }
    let line = DrawnLine {
        colour: line.colour,
        shades: line.shades.clone(),
        shades_across: line.shades_across,
        ..DrawnLine::default()
    };
    PathStroke::new_uv(width, move |_, p| {
        let p = p - offset;
        colour(line.colour_at([f64::from(p.x), f64::from(p.y)]))
    })
}

/// The whole number at or below `v`, which is a place on a screen. `f32::floor`
/// is a call where the processor is not said to have an instruction for it, and
/// a frame of dense lines asks for a million.
fn below(v: f32) -> f32 {
    let toward_zero = v as i32 as f32;
    if toward_zero > v {
        toward_zero - 1.0
    } else {
        toward_zero
    }
}

/// A run of device pixels from `from` to `to`, as the whole-pixel stretch of it
/// and the part-covered pixel at each end: (start, end, how much is covered).
fn device_spans(from: f32, to: f32) -> impl Iterator<Item = (f32, f32, f32)> {
    // Within this of a whole pixel is that pixel: a coordinate that has been
    // through a scale in f32 is seldom exactly on one, and a sliver of a pixel
    // would be painted as a quad of its own.
    const NEAR: f32 = 1.0 / 256.0;
    let snap = |v: f32| {
        let near = below(v + 0.5);
        if (v - near).abs() < NEAR {
            near
        } else {
            v
        }
    };
    let (from, to) = (snap(from), snap(to));
    let (whole_from, whole_to) = (-below(-from), below(to));
    let spans = if whole_from > whole_to {
        // Inside one pixel, touching neither of its edges.
        [(below(from), below(from) + 1.0, to - from), (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)]
    } else {
        [
            (whole_from - 1.0, whole_from, whole_from - from),
            (whole_from, whole_to, 1.0),
            (whole_to, whole_to + 1.0, to - whole_to),
        ]
    };
    spans.into_iter().filter(|&(start, end, cover)| end > start && cover > 0.0)
}

/// Add a line's bars to a mesh, on device pixels.
///
/// A mesh is not antialiased, so what QPainter works out for itself is written
/// down here: the pixel each end of a bar part covers is a quad of its own, at
/// that part of the strength. Without it the ends round to a whole pixel, and a
/// gently sloping stretch of line, every bar of which is about a pixel tall, is
/// a staircase. The offset is put on a device pixel first, because a widget may
/// sit between two, and every bar would then be between two as well.
fn bars_into(mesh: &mut Mesh, line: &DrawnLine, offset: Vec2, pixels_per_point: f32) {
    let scale = pixels_per_point;
    let origin = (offset * scale).round();
    let covered = |ink: Color32, cover: f32| {
        if cover == 1.0 {
            ink
        } else {
            ink.gamma_multiply(cover)
        }
    };
    let ink = colour(line.colour);
    let mut inks = (!line.shades.is_empty()).then(|| Inks::new(line, origin, scale));
    // The end of the last quad: its left corner, the right one after it, and
    // where and how much of it there is. A bar that is cut where its colours
    // change goes on from there, with the same two corners.
    let mut last: Option<(u32, [f32; 4])> = None;
    let mut end = |mesh: &mut Mesh, [x0, x1, y, cover]: [f32; 4], one: Color32| {
        if let Some((first, _)) = last.filter(|(_, there)| *there == [x0, x1, y, cover]) {
            return first;
        }
        let first = mesh.vertices.len() as u32;
        // Each corner in the colour it is at; two at one height are in the
        // same, unless the colours go across.
        let [a, b] = match &mut inks {
            None => [one, one],
            Some(inks) if line.shades_across => [x0, x1].map(|x| covered(inks.at(x), cover)),
            Some(inks) => [covered(inks.at(y), cover); 2],
        };
        mesh.colored_vertex(Pos2::new(x0 / scale, y / scale), a);
        mesh.colored_vertex(Pos2::new(x1 / scale, y / scale), b);
        last = Some((first, [x0, x1, y, cover]));
        first
    };
    // The pieces of one bar are all as wide.
    let mut wide = [f64::NAN; 2];
    let mut across = [(0.0, 0.0, 0.0); 3];
    let mut parts = 0;
    for corners in line.bars.chunks_exact(2) {
        if wide != [corners[0][0], corners[1][0]] {
            wide = [corners[0][0], corners[1][0]];
            let [from, to] = wide.map(|x| origin.x + x as f32 * scale);
            parts = 0;
            for part in device_spans(from, to) {
                across[parts] = part;
                parts += 1;
            }
        }
        for &(x0, x1, cover_x) in &across[..parts] {
            let along = device_spans(
                origin.y + corners[0][1] as f32 * scale,
                origin.y + corners[1][1] as f32 * scale,
            );
            for (y0, y1, cover_y) in along {
                let cover = cover_x * cover_y;
                let one = covered(ink, cover);
                let top = end(mesh, [x0, x1, y0, cover], one);
                let bottom = end(mesh, [x0, x1, y1, cover], one);
                mesh.add_triangle(top, top + 1, bottom);
                mesh.add_triangle(bottom, top + 1, bottom + 1);
            }
        }
    }
}

/// The colours of a line that is coloured by its values, by the device pixel
/// they begin at along the way they change: every corner of a bar is at one,
/// and a dense line has a thousand corners at each.
struct Inks<'a> {
    line: &'a DrawnLine,
    /// The place in the scene of a device pixel is `(pixel - origin) / scale`.
    origin: f32,
    scale: f32,
    first: f32,
    held: Vec<Option<Color32>>,
}

impl<'a> Inks<'a> {
    fn new(line: &'a DrawnLine, origin: Vec2, scale: f32) -> Self {
        let (axis, origin) = if line.shades_across { (0, origin.x) } else { (1, origin.y) };
        let least = line.bars.iter().map(|p| p[axis]).fold(f64::INFINITY, f64::min);
        let first = below(origin + least as f32 * scale) - 1.0;
        Inks { line, origin, scale, first, held: Vec::new() }
    }

    fn at(&mut self, pixel: f32) -> Color32 {
        /// More than the pixels of any screen, for a bar that is where none is.
        const MOST: usize = 1 << 16;
        let k = (pixel - self.first) as usize;
        if let Some(Some(ink)) = self.held.get(k) {
            return *ink;
        }
        let place = f64::from(pixel / self.scale - self.origin / self.scale);
        let ink = colour(self.line.colour_at([place, place]));
        if k < MOST {
            if self.held.len() <= k {
                self.held.resize(k + 1, None);
            }
            self.held[k] = Some(ink);
        }
        ink
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use egui::{RawInput, TouchPhase};

    fn input(events: Vec<Event>) -> RawInput {
        RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(800.0, 500.0))),
            events,
            ..RawInput::default()
        }
    }

    fn view_of(lines: &[Vec<f64>]) -> PlotView {
        let mut figure = Figure::new();
        for (i, values) in lines.iter().enumerate() {
            figure.add_line(values, &format!("line {i}")).unwrap();
        }
        PlotView::new(figure)
    }

    /// One headless frame, and the shapes it painted. Its texture deltas have
    /// no renderer to go to, which egui insists is said rather than implied.
    fn frame(
        ctx: &egui::Context,
        view: &mut PlotView,
        events: Vec<Event>,
    ) -> Vec<egui::epaint::ClippedShape> {
        let output = ctx.run_ui(input(events), |ui| {
            view.show(ui);
        });
        let shapes = output.shapes.clone();
        output.drop_without_applying_deltas();
        shapes
    }

    #[test]
    fn a_line_coloured_by_its_values_is_painted_in_the_colour_of_each_height() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[vec![0.0, 100.0, 0.0]]);
        let [blue, red] = [Rgba::new(0.0, 0.0, 1.0, 1.0), Rgba::new(1.0, 0.0, 0.0, 1.0)];
        view.figure.set_line_value_colours(0, &[(25.0, blue), (75.0, red)]).unwrap();
        let reddest = |shapes: &[egui::epaint::ClippedShape]| {
            let mut seen: Vec<(f32, Color32)> = Vec::new();
            for clipped in shapes {
                match &clipped.shape {
                    Shape::Mesh(mesh) => {
                        seen.extend(mesh.vertices.iter().map(|v| (v.pos.y, v.color)));
                    }
                    Shape::Path(path) => {
                        if let egui::epaint::ColorMode::UV(of) = &path.stroke.color {
                            seen.extend(path.points.iter().map(|p| (p.y, of(Rect::ZERO, *p))));
                        }
                    }
                    _ => {}
                }
            }
            seen.sort_by(|a, b| a.0.total_cmp(&b.0));
            (seen.first().unwrap().1, seen.last().unwrap().1)
        };
        for strokes in [Strokes::Feathered, Strokes::Triangles] {
            view.strokes = strokes;
            let (top, bottom) = reddest(&frame(&ctx, &mut view, vec![]));
            assert_eq!((top, bottom), (colour(red), colour(blue)), "{strokes:?}");
        }
    }

    #[test]
    fn bars_of_a_line_coloured_by_its_values_go_from_one_colour_to_the_next() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..200_000).map(|i| (i as f64 * 0.7).sin()).collect()]);
        view.figure.set_text("drawing", "bars").unwrap();
        let [blue, red] = [Rgba::new(0.0, 0.0, 1.0, 1.0), Rgba::new(1.0, 0.0, 0.0, 1.0)];
        view.figure.set_line_value_colours(0, &[(-0.5, blue), (0.5, red)]).unwrap();
        frame(&ctx, &mut view, vec![]);
        let line = &view.last_scene().unwrap().lines[0];
        assert!(!line.bars.is_empty());
        let mut mesh = Mesh::default();
        bars_into(&mut mesh, line, Vec2::ZERO, 1.0);
        let at = |y: f32| line.colour_at([0.0, f64::from(y)]);
        let whole = mesh.vertices.iter().filter(|v| v.color.a() == 255);
        for vertex in whole {
            assert_eq!(vertex.color, colour(at(vertex.pos.y)));
        }
        let inks: std::collections::HashSet<_> = mesh.vertices.iter().map(|v| v.color).collect();
        assert!(inks.len() > 20, "{}", inks.len());
        // Where it is cut two pieces have the same corners: fewer than four each.
        assert!(mesh.vertices.len() < mesh.indices.len() / 6 * 4 - line.bars.len() / 4);
    }

    #[test]
    fn dense_lines_that_follow_one_another_are_one_mesh() {
        let ctx = egui::Context::default();
        let dense = |of: f64| (0..200_000).map(|i| (i as f64 * of).sin()).collect::<Vec<_>>();
        let few = || (0..40).map(|i| (f64::from(i) * 0.2).sin()).collect::<Vec<_>>();
        // Each line is its own mesh, so a later frame can keep the ones whose
        // stamp did not move. The one in the middle is a stroke, which egui
        // makes the triangles of or plotcore does.
        for (middle, strokes, meshes) in [
            (dense(0.9), Strokes::Triangles, 3),
            (dense(0.9), Strokes::Feathered, 3),
            (few(), Strokes::Triangles, 3),
            (few(), Strokes::Feathered, 2),
        ] {
            let step = 200_000.0 / middle.len() as f64;
            let mut view = view_of(&[dense(0.7), middle, dense(1.1)]);
            view.figure.set_line_index_axis(1, 0.0, step).unwrap();
            view.figure.set_text("drawing", "adaptive").unwrap();
            view.figure.set_bool("markers", false).unwrap();
            view.strokes = strokes;
            let shapes = frame(&ctx, &mut view, vec![]);
            let made = shapes.iter().filter(|clipped| match &clipped.shape {
                Shape::Mesh(mesh) => {
                    // Room was made for it once, and not much more than it takes.
                    assert!(mesh.vertices.capacity() < mesh.vertices.len() * 2);
                    true
                }
                _ => false,
            });
            assert_eq!(made.count(), meshes, "{strokes:?} {step}");
        }
    }

    #[test]
    fn a_frame_paints_each_line_as_its_triangles() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..10_000).map(|i| (i as f64 / 100.0).sin()).collect()]);
        let shapes = frame(&ctx, &mut view, vec![]);
        let scene = view.last_scene().expect("a frame was painted");
        assert_eq!(scene.lines.len(), 1);
        let meshes = shapes
            .iter()
            .filter(|clipped| matches!(&clipped.shape, Shape::Mesh(mesh) if mesh.vertices.len() == scene.lines[0].triangles.len()))
            .count();
        assert_eq!(meshes, 1, "the line is plotcore's own triangles");
        // egui measured the numbers: the left gutter is as wide as they are.
        assert!(scene.area.x > 0.0 && scene.texts().next().is_some());
    }

    #[test]
    fn a_digit_is_measured_without_the_line_it_is_on() {
        let ctx = egui::Context::default();
        let mut out = ctx.run_ui(RawInput::default(), |ui| {
            let font = FontId::monospace(12.0);
            let digit = digit_height(ui.ctx(), &font);
            let line = f64::from(ui.ctx().fonts_mut(|f| f.row_height(&font)));
            assert!(digit > 7.5 && digit < 9.5 && digit < 0.8 * line, "{digit} of {line}");
        });
        out.textures_delta.clear();
    }

    #[test]
    fn a_role_set_in_another_family_is_measured_and_painted_in_it() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..100).map(|i| f64::from(i) * 1111.1).collect()]);
        frame(&ctx, &mut view, vec![]);
        let before = view.last_scene().expect("a frame was painted").area.x;
        let (tick, title) = (view.font(TextRole::Tick), view.font(TextRole::Title));
        assert_eq!(tick.family, FontFamily::Proportional);

        view.set_family(TextRole::Tick, FontFamily::Monospace);
        assert_eq!(view.font(TextRole::Tick), FontId::monospace(tick.size));
        assert_eq!(view.font(TextRole::Title), title, "the other roles keep theirs");
        let shapes = frame(&ctx, &mut view, vec![]);
        let after = view.last_scene().expect("a frame was painted").area.x;
        assert_ne!(before, after, "the gutter is as wide as the numbers are in it");
        let painted = shapes.iter().any(|clipped| match &clipped.shape {
            Shape::Text(text) => text
                .galley
                .job
                .sections
                .iter()
                .any(|s| s.format.font_id.family == FontFamily::Monospace),
            _ => false,
        });
        assert!(painted, "and the numbers are painted in it");
    }

    #[test]
    fn a_view_asks_plotcore_only_for_the_forms_it_paints() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..1_000).map(|i| (i as f64 / 50.0).sin()).collect()]);
        frame(&ctx, &mut view, vec![]);
        let line = &view.last_scene().expect("a frame was painted").lines[0];
        assert!(!line.triangles.is_empty() && !line.runs.is_empty());
        assert_eq!((line.strips.len(), line.values.len()), (0, 0), "nothing here paints them");

        view.strokes = Strokes::Feathered;
        frame(&ctx, &mut view, vec![]);
        let line = &view.last_scene().expect("a frame was painted").lines[0];
        assert!(!line.runs.is_empty(), "a feathered line is its runs");
        assert_eq!(line.triangles.len(), 0, "and has no use for plotcore's triangles");
    }

    #[test]
    fn a_dense_line_is_painted_as_bars_on_whole_pixels() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..200_000).map(|i| ((i % 977) as f64).sqrt()).collect()]);
        view.figure.set_text("drawing", "bars").unwrap();
        let shapes = frame(&ctx, &mut view, vec![]);
        let scene = view.last_scene().expect("a frame was painted");
        assert!(!scene.lines[0].bars.is_empty());
        assert!(scene.lines[0].triangles.is_empty(), "bars in place of the stroke");
        let mesh = shapes
            .iter()
            .find_map(|clipped| match &clipped.shape {
                Shape::Mesh(mesh) if !mesh.vertices.is_empty() => Some(mesh),
                _ => None,
            })
            .expect("the bars are a mesh");
        for vertex in &mesh.vertices {
            assert_eq!(vertex.pos.x, vertex.pos.x.round(), "a bar is on whole pixels across");
            assert_eq!(vertex.pos.y, vertex.pos.y.round(), "and each part of it along");
        }
    }

    #[test]
    fn a_line_with_both_forms_is_painted_as_both() {
        let ctx = egui::Context::default();
        let values: Vec<f64> = (0..400_000)
            .map(|i| {
                if (150_000..250_000).contains(&i) {
                    if i % 2 == 0 {
                        -1.0
                    } else {
                        1.0
                    }
                } else {
                    (f64::from(i) * 2e-5).sin()
                }
            })
            .collect();
        let mut view = view_of(&[values]);
        view.figure.set_text("drawing", "adaptive").unwrap();
        let shapes = frame(&ctx, &mut view, vec![]);
        let scene = view.last_scene().expect("a frame was painted");
        let line = &scene.lines[0];
        assert!(!line.bars.is_empty() && !line.triangles.is_empty());
        let corners: Vec<usize> = shapes
            .iter()
            .filter_map(|clipped| match &clipped.shape {
                Shape::Mesh(mesh) => Some(mesh.vertices.len()),
                _ => None,
            })
            .collect();
        let mut bars = Mesh::default();
        bars_into(&mut bars, line, Vec2::ZERO, 1.0);
        let both = bars.vertices.len() + line.triangles.len();
        assert_eq!(corners, [both], "the bars, and the stroke beside them");
    }

    #[test]
    fn a_bar_s_ends_are_the_part_of_a_pixel_they_cover() {
        let spans: Vec<_> = device_spans(10.25, 13.5).collect();
        assert_eq!(spans, vec![(10.0, 11.0, 0.75), (11.0, 13.0, 1.0), (13.0, 14.0, 0.5)]);
        let inside: Vec<_> = device_spans(10.25, 10.75).collect();
        assert_eq!(inside, vec![(10.0, 11.0, 0.5)]);
        let whole: Vec<_> = device_spans(4.0, 5.0).collect();
        assert_eq!(whole, vec![(4.0, 5.0, 1.0)]);
        let nearly: Vec<_> = device_spans(4.001, 4.999).collect();
        assert_eq!(nearly, vec![(4.0, 5.0, 1.0)], "not a sliver of a pixel at each side");
    }

    #[test]
    fn a_dense_scatter_is_painted_as_one_texture_and_a_sparse_one_as_dots() {
        let n = 200_000;
        let mut state = 7u32;
        let mut draw = || {
            state = state.wrapping_mul(1_103_515_245).wrapping_add(12_345);
            f64::from((state >> 16) & 0x7fff) / 32767.0
        };
        let x: Vec<f64> = (0..n).map(|_| draw()).collect();
        let y: Vec<f64> = (0..n).map(|_| draw()).collect();
        let mut figure = Figure::new();
        figure.add_points(&x, &y, "cloud").unwrap();
        figure.add_points(&x[..200], &y[..200], "few").unwrap();
        let mut view = PlotView::new(figure);
        let ctx = egui::Context::default();
        let output = frame(&ctx, &mut view, vec![]);
        let scene = view.last_scene().unwrap();
        assert!(scene.lines[0].image.is_some());
        assert_eq!(scene.lines[1].markers.len(), 200);
        let textured = output
            .iter()
            .filter(|clipped| {
                matches!(&clipped.shape, Shape::Mesh(mesh) if mesh.texture_id != TextureId::default())
            })
            .count();
        assert_eq!(textured, 1, "the dense one, as one texture");
        let dots =
            output.iter().filter(|clipped| matches!(&clipped.shape, Shape::Circle(_))).count();
        assert!(dots >= 200, "the sparse one, a dot each");
        // The texture is the one it had, next frame.
        let again = frame(&ctx, &mut view, vec![]);
        let ids: Vec<TextureId> = [&output, &again]
            .iter()
            .flat_map(|shapes| shapes.iter())
            .filter_map(|clipped| match &clipped.shape {
                Shape::Mesh(mesh) if mesh.texture_id != TextureId::default() => {
                    Some(mesh.texture_id)
                }
                _ => None,
            })
            .collect();
        assert_eq!(ids.len(), 2);
        assert_eq!(ids[0], ids[1]);
    }

    #[test]
    fn each_marker_shape_is_painted_as_egui_s_shape_of_it() {
        let x: Vec<f64> = (0..50).map(|i| f64::from(i % 10)).collect();
        let y: Vec<f64> = (0..50).map(|i| f64::from(i / 10)).collect();
        let mut figure = Figure::new();
        for (line, shape) in ["square", "diamond", "cross"].iter().enumerate() {
            figure.add_points(&x, &y, shape).unwrap();
            figure.set_line_text(line as i32, "marker", shape).unwrap();
        }
        figure.set_text("pointDrawing", "markers").unwrap();
        let mut view = PlotView::new(figure);
        let ctx = egui::Context::default();
        let output = frame(&ctx, &mut view, vec![]);
        let count =
            |test: &dyn Fn(&Shape) -> bool| output.iter().filter(|c| test(&c.shape)).count();
        assert!(count(&|s| matches!(s, Shape::Rect(_))) >= 50, "a square a point");
        assert!(count(&|s| matches!(s, Shape::Path(_))) >= 50, "a diamond a point");
        assert!(count(&|s| matches!(s, Shape::LineSegment { .. })) >= 100, "two bars a cross");
    }

    #[test]
    fn egui_s_wheel_and_drag_are_the_figure_s_gestures() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..10_000).map(f64::from).collect()]);
        frame(&ctx, &mut view, vec![]);
        let before = view.figure.view();
        let middle = Pos2::new(400.0, 250.0);
        frame(&ctx, &mut view, vec![Event::PointerMoved(middle)]);
        frame(
            &ctx,
            &mut view,
            vec![Event::MouseWheel {
                unit: MouseWheelUnit::Line,
                delta: Vec2::new(0.0, 2.0),
                phase: TouchPhase::Move,
                source: egui::MouseWheelSource::Unknown,
                modifiers: egui::Modifiers::NONE,
            }],
        );
        let zoomed = view.figure.view();
        assert!(zoomed[1] - zoomed[0] < before[1] - before[0]);
        assert!(view.changed());

        let press = |pressed, at| Event::PointerButton {
            pos: at,
            button: PointerButton::Primary,
            pressed,
            modifiers: egui::Modifiers::NONE,
        };
        let moved = middle + Vec2::new(60.0, 0.0);
        frame(&ctx, &mut view, vec![press(true, middle)]);
        frame(&ctx, &mut view, vec![Event::PointerMoved(moved)]);
        frame(&ctx, &mut view, vec![press(false, moved)]);
        assert!(view.figure.view()[0] < zoomed[0], "a drag to the right shows what is to the left");
    }

    #[test]
    fn a_plot_given_a_name_is_an_image_of_that_name_to_accesskit() {
        let named = |view: &mut PlotView| -> Vec<(egui::Role, String)> {
            let ctx = egui::Context::default();
            ctx.enable_accesskit();
            let mut output = ctx.run_ui(input(vec![]), |ui| {
                view.show(ui);
            });
            output.textures_delta.clear();
            output
                .platform_output
                .accesskit_update
                .map(|update| {
                    update
                        .nodes
                        .iter()
                        .filter_map(|(_, node)| {
                            node.label().map(|label| (node.role(), label.to_owned()))
                        })
                        .collect()
                })
                .unwrap_or_default()
        };
        let mut view = view_of(&[vec![0.0, 1.0, 4.0]]);
        assert!(view.label().is_none());
        assert!(!named(&mut view).iter().any(|(_, label)| label == "pressure"));
        let mut view = view.with_label("pressure");
        assert_eq!(view.label(), Some("pressure"));
        assert!(named(&mut view).contains(&(egui::Role::Image, "pressure".to_owned())));
    }

    #[test]
    fn a_wheel_the_figure_leaves_scrolls_the_page_and_one_it_takes_does_not() {
        for (setting, page_moves) in [("never", true), ("control", true), ("always", false)] {
            let ctx = egui::Context::default();
            let mut view = view_of(&[(0..1000).map(f64::from).collect()]);
            view.figure.set_text("wheelZoom", setting).unwrap();
            // A page taller than the window, the figure at its top; time runs
            // on, so that egui's smoothed scroll arrives.
            let mut time = 0.0;
            let mut page = |view: &mut PlotView, events: Vec<Event>| -> f32 {
                time += 1.0 / 60.0;
                let mut offset = 0.0;
                let output = ctx.run_ui(RawInput { time: Some(time), ..input(events) }, |ui| {
                    let shown = egui::ScrollArea::vertical().id_salt("page").show(ui, |ui| {
                        ui.allocate_ui(Vec2::new(600.0, 300.0), |ui| {
                            ui.set_min_size(Vec2::new(600.0, 300.0));
                            view.show(ui);
                        });
                        ui.allocate_space(Vec2::new(600.0, 2000.0));
                    });
                    offset = shown.state.clamped_offset().y;
                });
                output.drop_without_applying_deltas();
                offset
            };
            page(&mut view, vec![Event::PointerMoved(Pos2::new(200.0, 150.0))]);
            // Zoomed in first: a wheel turned down, which scrolls a page down,
            // zooms a figure out, and the whole line is as far as that goes.
            view.figure.set_x_view(100.0, 200.0).unwrap();
            let before = view.figure.view();
            page(
                &mut view,
                vec![Event::MouseWheel {
                    unit: MouseWheelUnit::Line,
                    delta: Vec2::new(0.0, -3.0),
                    phase: TouchPhase::Move,
                    source: egui::MouseWheelSource::Unknown,
                    modifiers: egui::Modifiers::NONE,
                }],
            );
            let mut offset = 0.0;
            for _ in 0..60 {
                offset = page(&mut view, vec![]);
            }
            assert_eq!(offset > 0.0, page_moves, "{setting}: the page scrolled");
            assert_eq!(view.figure.view() == before, page_moves, "{setting}: the figure zoomed");
        }
    }

    #[test]
    fn the_reading_follows_the_pointer_and_leaves_with_it() {
        let ctx = egui::Context::default();
        let values: Vec<f64> = (0..300).map(|i| 10.0 + 0.5 * f64::from(i)).collect();
        let mut view = view_of(std::slice::from_ref(&values));
        frame(&ctx, &mut view, vec![]);
        let [x, y] = view.last_scene().unwrap().lines[0].runs[0][120];
        frame(&ctx, &mut view, vec![Event::PointerMoved(Pos2::new(x as f32, y as f32))]);
        let reading = view.last_scene().unwrap().reading.clone().expect("a reading");
        assert_eq!((reading.x, reading.y), (120.0, values[120]));
        frame(&ctx, &mut view, vec![Event::PointerGone]);
        assert!(view.last_scene().unwrap().reading.is_none());
    }

    #[test]
    fn what_is_over_the_figure_keeps_the_pointer_and_the_wheel_to_itself() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[(0..1000).map(f64::from).collect()]);
        // A menu over the middle of the figure, as a popup is one.
        let shown = |view: &mut PlotView, events: Vec<Event>| {
            let output = ctx.run_ui(input(events), |ui| {
                view.show(ui);
                egui::Area::new(egui::Id::unique("menu"))
                    .order(egui::Order::Foreground)
                    .fixed_pos(Pos2::new(150.0, 100.0))
                    .show(ui.ctx(), |ui| ui.allocate_space(Vec2::new(100.0, 100.0)));
            });
            output.drop_without_applying_deltas();
        };
        let wheel = |down: f32| Event::MouseWheel {
            unit: MouseWheelUnit::Line,
            delta: Vec2::new(0.0, down),
            phase: TouchPhase::Move,
            source: egui::MouseWheelSource::Unknown,
            modifiers: egui::Modifiers::NONE,
        };
        let press = |pos: Pos2, pressed: bool| Event::PointerButton {
            pos,
            button: PointerButton::Primary,
            pressed,
            modifiers: egui::Modifiers::NONE,
        };
        shown(&mut view, vec![]);
        shown(&mut view, vec![]);
        let whole = view.figure.view();
        let (on_menu, beside) = (Pos2::new(200.0, 150.0), Pos2::new(350.0, 150.0));
        shown(&mut view, vec![Event::PointerMoved(on_menu)]);
        assert!(view.last_scene().unwrap().reading.is_none(), "nothing read through it");
        shown(&mut view, vec![wheel(3.0)]);
        shown(&mut view, vec![press(on_menu, true)]);
        shown(&mut view, vec![Event::PointerMoved(beside)]);
        shown(&mut view, vec![press(beside, false)]);
        assert_eq!(view.figure.view(), whole);
        // Beside it the figure is as it always is, and over it again it is left.
        shown(&mut view, vec![Event::PointerMoved(beside)]);
        assert!(view.last_scene().unwrap().reading.is_some());
        shown(&mut view, vec![wheel(3.0)]);
        assert_ne!(view.figure.view(), whole);
        shown(&mut view, vec![Event::PointerMoved(on_menu)]);
        assert!(view.last_scene().unwrap().reading.is_none());
    }

    #[test]
    fn a_frame_in_which_nothing_changed_asks_for_nothing_and_paints_the_same() {
        let ctx = egui::Context::default();
        let lines: Vec<Vec<f64>> = (0..200)
            .map(|k| (0..500).map(|i| (f64::from(i) * 0.01 + f64::from(k)).sin()).collect())
            .collect();
        let mut view = view_of(&lines);
        let first = frame(&ctx, &mut view, vec![]);
        assert_eq!((view.scenes_asked(), view.figure.lines_drawn()), (1, 1));
        // Nine frames more, and nothing changed: no scene, and the same shapes.
        for _ in 0..9 {
            let again = frame(&ctx, &mut view, vec![]);
            assert_eq!(again.len(), first.len());
        }
        assert_eq!((view.scenes_asked(), view.figure.lines_drawn()), (1, 1));
        assert_eq!(view.last_scene().unwrap().lines.len(), 200);
    }

    #[test]
    fn a_pointer_that_moves_lays_out_the_reading_and_not_the_lines() {
        let ctx = egui::Context::default();
        let values: Vec<f64> = (0..300).map(|i| 10.0 + 0.5 * f64::from(i)).collect();
        let mut view = view_of(&[values.clone(), values.iter().map(|v| v * 2.0).collect()]);
        frame(&ctx, &mut view, vec![]);
        let drawn = view.figure.lines_drawn();
        for k in [60, 120, 180] {
            let [x, y] = view.last_scene().unwrap().lines[0].runs[0][k];
            frame(&ctx, &mut view, vec![Event::PointerMoved(Pos2::new(x as f32, y as f32))]);
            let scene = view.last_scene().unwrap();
            // Read off the lines held, as it would be off lines drawn again.
            let reading = scene.reading.clone().expect("a reading");
            assert_eq!((reading.x, reading.y), (k as f64, values[k]));
            assert_eq!(scene.lines.len(), 2, "the lines held are the frame's lines");
        }
        assert_eq!(view.figure.lines_drawn(), drawn, "the pointer drew no lines");
        // A change to what is drawn draws them again.
        view.figure.set_bool("markers", false).unwrap();
        frame(&ctx, &mut view, vec![]);
        assert_eq!(view.figure.lines_drawn(), drawn + 1);
    }

    #[test]
    fn highlighting_one_line_keeps_the_other_lines_stamp() {
        let ctx = egui::Context::default();
        let values: Vec<f64> = (0..300).map(|i| 10.0 + 0.5 * f64::from(i)).collect();
        let mut view = view_of(&[values.clone(), values.iter().map(|v| v * 2.0).collect()]);
        frame(&ctx, &mut view, vec![]);
        let stamp = view.last_scene().unwrap().lines[1].stamp;
        assert_ne!(stamp, 0);
        view.figure.set_line_bool(0, "front", true).unwrap();
        view.figure
            .set_line_casing(0, Some((plotcore::Rgba::new(1.0, 1.0, 1.0, 1.0), 0.75)))
            .unwrap();
        frame(&ctx, &mut view, vec![]);
        let scene = view.last_scene().unwrap();
        assert_eq!(scene.lines.last().unwrap().line, 0);
        let held = scene.lines.iter().find(|line| line.line == 1).expect("line 1");
        assert_eq!(held.stamp, stamp);
    }

    /// A frame, and egui's own triangles of it, which is where a shape no
    /// tessellator can take shows itself.
    fn painted(ctx: &egui::Context, view: &mut PlotView, asked: RawInput) -> usize {
        let output = ctx.run_ui(asked, |ui| {
            view.show(ui);
        });
        let shapes = output.shapes.clone();
        output.drop_without_applying_deltas();
        ctx.tessellate(shapes, 1.0).len()
    }

    #[test]
    fn a_picture_wider_than_a_texture_may_be_is_painted_all_the_same() {
        let ctx = egui::Context::default();
        let mut figure = Figure::new();
        let nodes: Vec<f64> = (0..8).map(f64::from).collect();
        let values: Vec<f64> = (0..64).map(f64::from).collect();
        figure.add_grid(&nodes, &nodes, &values, "map").unwrap();
        let mut view = PlotView::new(figure);
        let asked = RawInput {
            max_texture_side: Some(1024),
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(3000.0, 500.0))),
            ..RawInput::default()
        };
        painted(&ctx, &mut view, asked);
        let image = view.last_scene().unwrap().lines[0].image.as_ref().unwrap();
        assert!(image.width > 1024, "wider than the texture: {}", image.width);
        for texture in &view.pictures.textures {
            let [width, height] = texture.resolution();
            assert!(width <= 1024 && height <= 1024, "{width} by {height}");
        }
    }

    #[test]
    fn text_of_any_size_is_painted() {
        for size in [0.0, 1e-9, 0.4, 300.0, 5_000.0, 1e9] {
            let ctx = egui::Context::default();
            let mut view = view_of(&[vec![0.0, 1.0, 0.5]]);
            view.figure.set_text("title", "A title").unwrap();
            for role in TextRole::ALL {
                view.figure.set_style(role.style_name(), size).unwrap();
            }
            painted(&ctx, &mut view, input(vec![]));
        }
    }

    #[test]
    fn a_dashed_box_of_a_hair_s_width_ends() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[vec![0.0, 1.0, 0.5]]);
        painted(&ctx, &mut view, input(vec![]));
        for width in [1e-300, 1e-9] {
            let edge = Mark {
                kind: MarkKind::Box,
                dashed: true,
                x1: 700.0,
                y1: 400.0,
                stroke: Rgba::new(1.0, 0.0, 0.0, 1.0),
                width,
                ..Mark::default()
            };
            let scene = Scene { over: vec![edge], ..Scene::default() };
            let output = ctx.run_ui(input(vec![]), |ui| {
                let fonts = view.fonts();
                paint_frame(ui.painter(), Vec2::ZERO, &scene, &fonts, &[]);
            });
            assert!(output.shapes.len() < 10_000, "{}", output.shapes.len());
            output.drop_without_applying_deltas();
        }
    }

    #[test]
    fn a_button_let_go_while_the_plot_was_not_shown_is_let_go() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[vec![0.0, 1.0, 0.5]]);
        let button = |pos, pressed| Event::PointerButton {
            pos,
            button: PointerButton::Primary,
            pressed,
            modifiers: egui::Modifiers::NONE,
        };
        let (from, to) = (Pos2::new(300.0, 200.0), Pos2::new(500.0, 300.0));
        frame(&ctx, &mut view, vec![]);
        frame(&ctx, &mut view, vec![Event::PointerMoved(from), button(from, true)]);
        // On another page while the button comes up.
        ctx.run_ui(input(vec![button(from, false)]), |_| {}).drop_without_applying_deltas();
        let whole = view.figure.view();
        frame(&ctx, &mut view, vec![Event::PointerMoved(to)]);
        assert_eq!(view.figure.view(), whole, "nothing dragged without a button");
        // And the next press is one.
        frame(&ctx, &mut view, vec![button(from, true)]);
        frame(&ctx, &mut view, vec![Event::PointerMoved(to)]);
        assert_ne!(view.figure.view(), whole);
    }

    #[test]
    fn a_plot_with_no_room_is_shown() {
        let ctx = egui::Context::default();
        let mut view = view_of(&[vec![0.0, 1.0, 0.5]]);
        for (width, height) in [(0.0, 0.0), (1.0, 500.0), (800.0, 1.0), (3.0, 3.0)] {
            let screen = Rect::from_min_size(Pos2::ZERO, Vec2::new(width, height));
            painted(&ctx, &mut view, RawInput { screen_rect: Some(screen), ..RawInput::default() });
        }
    }
}
