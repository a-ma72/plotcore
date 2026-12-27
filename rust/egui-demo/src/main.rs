// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

//! The whole of plotcore on one egui window.
//!
//!     egui-demo                 the window
//!     egui-demo --self-test     every control and gesture, checked, headless
//!
//! The plot in the middle and a control for every setting beside it. Each
//! control reads the figure and writes it back when it is changed, so the
//! figure is the one place a setting lives -- the immediate-mode way of what
//! the Qt examples do with signals.

// A window and nothing else when the release build is opened on Windows, as
// the Qt demos are: without this a console opens beside it. --self-test then
// writes only where its output is piped or redirected, as theirs does.
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod signals;

use std::f64::consts::E;

use egui::{Color32, ComboBox, DragValue, Ui};
use plotcore::{Appetite, Axis, Figure, LineKind, Rgba, SceneRequest};
use plotcore_egui::{PlotView, Strokes};

const GRIDS: [&str; 4] = ["none", "loose", "dense", "custom"];
const CORNERS: [&str; 4] = ["top-left", "top-right", "bottom-left", "bottom-right"];
const X_AXES: [&str; 4] =
    ["Index from 0", "Index from 1", "Shared time, steady", "Shared time, wandering"];
const TIMES: [&str; 5] =
    ["shared", "own, steady", "own, wandering", "own index axis", "own, wandering, read"];
const DASHES: [&str; 4] = ["solid", "dashed", "dotted", "last third dashed"];
const MARKS: [(&str, &str); 3] = [("", "figure's"), ("on", "on"), ("off", "off")];
const FITS: [&str; 4] = ["fitXLow", "fitXHigh", "fitYLow", "fitYHigh"];
const SHAPES: [&str; 5] = ["circle", "square", "diamond", "cross", "plus"];
/// The words a parallel coordinates' axis is numbered in.
const NAMED: [&str; 5] = ["one", "two", "three", "four", "five"];
/// The most points the demo labels with their ids: a label each is a string
/// each, and ten million of them are a gigabyte.
const MOST_LABELLED: i64 = 500_000;

struct Stream {
    line: i32,
    at: usize,
    values: Vec<f64>,
}

pub struct DemoApp {
    view: PlotView,
    signal: usize,
    cloud: usize,
    x_axis: usize,
    appetite: Appetite,
    line_times: Vec<usize>,
    stream: Option<Stream>,
    open_path: String,
    view_path: String,
    picture_path: String,
    svg_path: String,
    status: String,
    plot_rect: egui::Rect,
    /// What a fit takes in beside the lines, as typed.
    fit: [String; 4],
    save_lines: bool,
    in_view: String,
    /// Every line on the colour axis, by its number.
    lines_by_value: bool,
    /// The map's line, and the box its nodes span, which a finer map spans
    /// too.
    map_line: Option<i32>,
    map_box: [f64; 4],
}

/// The demo's map: a model's value over two inputs u and v from -1 to 1, on
/// `nx` by `ny` nodes placed over `bounds` (x0, x1, y0, y1); the values along
/// x first, and where it extrapolates -- outside the circle the inputs were
/// sampled in.
struct DemoMap {
    x: Vec<f64>,
    y: Vec<f64>,
    values: Vec<f64>,
    outside: Vec<bool>,
}

fn demo_map(nx: usize, ny: usize, bounds: [f64; 4]) -> DemoMap {
    let at = |k: usize, n: usize| -1.0 + 2.0 * k as f64 / (n - 1) as f64;
    let x = (0..nx).map(|i| bounds[0] + (bounds[1] - bounds[0]) * (at(i, nx) + 1.0) / 2.0);
    let y = (0..ny).map(|j| bounds[2] + (bounds[3] - bounds[2]) * (at(j, ny) + 1.0) / 2.0);
    let mut values = Vec::with_capacity(nx * ny);
    let mut outside = Vec::with_capacity(nx * ny);
    for j in 0..ny {
        for i in 0..nx {
            let (u, v) = (at(i, nx), at(j, ny));
            values.push((3.0 * u).sin() * (2.0 * v).cos() + 0.5 * u * v);
            outside.push(u * u + v * v > 0.8);
        }
    }
    DemoMap { x: x.collect(), y: y.collect(), values, outside }
}

fn rgba(c: Color32) -> Rgba {
    let [r, g, b, a] = c.to_srgba_unmultiplied();
    Rgba::new(
        f64::from(r) / 255.0,
        f64::from(g) / 255.0,
        f64::from(b) / 255.0,
        f64::from(a) / 255.0,
    )
}

/// A checkbox over a boolean setting.
fn toggle(ui: &mut Ui, figure: &mut Figure, name: &str, label: &str) {
    let mut on = figure.get_bool(name).unwrap_or(false);
    if ui.checkbox(&mut on, label).changed() {
        let _ = figure.set_bool(name, on);
    }
}

/// A text box over a text setting.
fn text(ui: &mut Ui, figure: &mut Figure, name: &str, label: &str) {
    let mut value = figure.get_text(name).unwrap_or_default();
    ui.horizontal(|ui| {
        ui.label(label);
        if ui.text_edit_singleline(&mut value).changed() {
            let _ = figure.set_text(name, &value);
        }
    });
}

/// A drop-down over a text setting with a fixed set of values.
fn choice(ui: &mut Ui, figure: &mut Figure, name: &str, label: &str, options: &[String]) {
    let current = figure.get_text(name).unwrap_or_default();
    ComboBox::from_label(label).selected_text(&current).show_ui(ui, |ui| {
        for option in options {
            if ui.selectable_label(*option == current, option).clicked() {
                let _ = figure.set_text(name, option);
            }
        }
    });
}

/// A box over a style measurement.
fn measure(ui: &mut Ui, figure: &mut Figure, name: &str, label: &str, range: (f64, f64)) {
    let mut value = figure.style(name).unwrap_or(0.0);
    ui.label(label);
    if ui.add(DragValue::new(&mut value).speed(0.01).range(range.0..=range.1)).changed() {
        let _ = figure.set_style(name, value);
    }
}

/// A checkbox over a style switch, which the style holds as 0 or 1.
fn switch(ui: &mut Ui, figure: &mut Figure, name: &str, label: &str) {
    let mut on = figure.style(name).unwrap_or(0.0) != 0.0;
    if ui.checkbox(&mut on, label).changed() {
        let _ = figure.set_style(name, f64::from(u8::from(on)));
    }
}

/// A swatch over a colour setting.
fn colour(ui: &mut Ui, figure: &mut Figure, name: &str) {
    let mut value = plotcore_egui::colour(figure.get_colour(name).unwrap_or_default());
    if ui.color_edit_button_srgba(&mut value).changed() {
        let _ = figure.set_colour(name, rgba(value));
    }
}

/// A logarithmic switch and its base: 10, 2, e or the reader's own.
fn scale(ui: &mut Ui, figure: &mut Figure, axis: &str) {
    ui.horizontal(|ui| {
        toggle(ui, figure, &format!("{axis}Log"), &format!("{axis} logarithmic"));
        let name = format!("{axis}LogBase");
        let mut base = figure.get_number(&name).unwrap_or(10.0);
        let named = [(10.0, "10"), (2.0, "2"), (E, "e")];
        let label = named.iter().find(|(b, _)| *b == base).map_or("custom", |(_, l)| l);
        ComboBox::from_id_salt(format!("{axis}-base"))
            .selected_text(format!("base {label}"))
            .show_ui(ui, |ui| {
                for (value, text) in named {
                    if ui.selectable_label(base == value, text).clicked() {
                        let _ = figure.set_number(&name, value);
                    }
                }
                if ui.selectable_label(label == "custom", "custom").clicked() {
                    let _ = figure.set_number(&name, 3.0);
                }
            });
        if label == "custom"
            && ui.add(DragValue::new(&mut base).speed(0.05).range(1.01..=1000.0)).changed()
        {
            let _ = figure.set_number(&name, base);
        }
    });
}

impl DemoApp {
    pub fn new() -> Self {
        let mut app = Self {
            // The name a screen reader says, and the one the self-test finds
            // it by.
            view: PlotView::new(Figure::new()).with_label("plot"),
            signal: 0,
            cloud: 0,
            x_axis: 0,
            appetite: Appetite::Medium,
            line_times: Vec::new(),
            stream: None,
            open_path: String::new(),
            view_path: "view.json".into(),
            picture_path: "plot.png".into(),
            svg_path: "plot.svg".into(),
            status: String::new(),
            plot_rect: egui::Rect::NOTHING,
            fit: Default::default(),
            save_lines: true,
            in_view: String::new(),
            lines_by_value: false,
            map_line: None,
            map_box: [0.0, 1.0, 0.0, 1.0],
        };
        app.add_signal(0);
        app.add_signal(1);
        app
    }

    fn figure(&mut self) -> &mut Figure {
        &mut self.view.figure
    }

    fn add_line(&mut self, name: &str, values: &[f64]) {
        if self.figure().add_line(values, name).is_ok() {
            self.line_times.push(0);
        }
    }

    fn add_signal(&mut self, which: usize) {
        let seed = self.view.figure.line_count() as u32 + 1;
        let signal = signals::make(which, seed);
        self.add_line(&signal.name, &signal.values);
    }

    fn add_points(&mut self, which: usize) {
        let cloud = signals::make_cloud(which);
        let figure = self.figure();
        let Ok(line) = figure.add_points(&cloud.x, &cloud.y, &cloud.name) else { return };
        if let Some(values) = &cloud.values {
            let _ = figure.set_point_values(line, Some(values));
        }
        if let Some(rgba) = &cloud.rgba {
            let _ = figure.set_point_colours(line, Some(rgba));
        }
        self.line_times.push(0);
    }

    fn add_every_signal(&mut self) {
        for which in 0..signals::NAMES.len() {
            self.add_signal(which);
        }
    }

    fn start_stream(&mut self) {
        // A line that arrives in pieces is folded as it lands and drawn once
        // it is whole -- or as it lands, while drawArriving is on -- what a
        // reader of a socket or a slow file would do. Its place is reserved
        // first and its length given with its first piece, as a reader that
        // learns a line's length from its first block would.
        let values = signals::random_walk(5_000_000, 77).values;
        if let Ok(line) = self.figure().reserve_line("streamed") {
            self.line_times.push(0);
            self.stream = Some(Stream { line, at: 0, values });
        }
    }

    fn stream_step(&mut self) {
        let Some(stream) = self.stream.as_mut() else { return };
        if stream.at == 0 {
            let _ = self.view.figure.begin_reserved_line(stream.line, stream.values.len());
        }
        let end = (stream.at + 100_000).min(stream.values.len());
        let _ = self.view.figure.append_line(stream.line, &stream.values[stream.at..end]);
        stream.at = end;
        if end >= stream.values.len() {
            let _ = self.view.figure.finish_line(stream.line);
            self.stream = None;
        }
    }

    fn apply_x_axis(&mut self) {
        let longest = (0..self.view.figure.line_count())
            .map(|i| self.view.figure.line_length(i))
            .max()
            .unwrap_or(1)
            .max(1) as usize;
        let mode = self.x_axis;
        let figure = self.figure();
        let _ = match mode {
            0 | 1 => figure.set_time(None).and_then(|()| figure.set_index_axis(mode as f64, 1.0)),
            2 => figure.set_time(Some(&signals::regular_time(longest, 0.001))),
            _ => figure.set_time(Some(&signals::irregular_time(longest, 5))),
        };
        let _ = self.figure().reset_view();
    }

    fn set_line_time(&mut self, line: i32, mode: usize) {
        let length = self.view.figure.line_length(line).max(0) as usize;
        if mode == 3 {
            // An even axis of its own, which holds nothing: a run of a study
            // with a step of its own.
            let step = 0.0005 * f64::from(line + 1);
            let _ = self.figure().set_line_index_axis(line, 0.0, step);
            let _ = self.figure().reset_view();
            return;
        }
        if mode == 4 {
            // The wandering time, read through a reader as a file would be
            // rather than handed over: held in stretches, or at a stride under
            // a tight budget with the run in view read again.
            let time = signals::irregular_time(length, 11 + line as u32);
            let _ = self.figure().set_line_time_reader(
                line,
                time.len(),
                Some(Box::new(move |first, out: &mut [f64]| {
                    let first = first as usize;
                    out.copy_from_slice(&time[first..first + out.len()]);
                    true
                })),
            );
            let _ = self.figure().reset_view();
            return;
        }
        let time = match mode {
            0 => None,
            1 => Some(signals::regular_time(length, 0.0005)),
            _ => Some(signals::irregular_time(length, 11 + line as u32)),
        };
        let _ = self.figure().set_line_time(line, time.as_deref());
        let _ = self.figure().reset_view();
    }

    /// Dashed all along, or solid with its last third dashed -- what a model
    /// extrapolates, say.
    fn set_line_dash(&mut self, line: i32, mode: usize) {
        let figure = self.figure();
        let _ = figure.set_line_text(line, "dash", if mode == 3 { "solid" } else { DASHES[mode] });
        let length = figure.line_length(line).max(0) as usize;
        let flags: Option<Vec<bool>> =
            (mode == 3).then(|| (0..length).map(|i| i >= length * 2 / 3).collect());
        let _ = figure.set_line_dashed(line, flags.as_deref());
    }

    /// The fit's values from the figure, which is the one that knows.
    fn read_fit(&mut self) {
        for (text, name) in self.fit.iter_mut().zip(FITS) {
            let value = self.view.figure.get_number(name).unwrap_or(f64::NAN);
            *text = if value.is_nan() { String::new() } else { format!("{value}") };
        }
    }

    // --- the panels ---------------------------------------------------------

    fn data_panel(&mut self, ui: &mut Ui) {
        ui.horizontal(|ui| {
            ComboBox::from_id_salt("signal").selected_text(signals::NAMES[self.signal]).show_ui(
                ui,
                |ui| {
                    for (i, name) in signals::NAMES.iter().enumerate() {
                        ui.selectable_value(&mut self.signal, i, *name);
                    }
                },
            );
            if ui.button("Add").clicked() {
                self.add_signal(self.signal);
            }
        });
        ui.horizontal(|ui| {
            ComboBox::from_id_salt("cloud").selected_text(signals::CLOUDS[self.cloud]).show_ui(
                ui,
                |ui| {
                    for (i, name) in signals::CLOUDS.iter().enumerate() {
                        ui.selectable_value(&mut self.cloud, i, *name);
                    }
                },
            );
            if ui.button("Add points").clicked() {
                self.add_points(self.cloud);
            }
        });
        ui.horizontal(|ui| {
            if ui
                .add_enabled(
                    self.stream.is_none(),
                    egui::Button::new("Stream five million samples"),
                )
                .clicked()
            {
                self.start_stream();
            }
            toggle(ui, &mut self.view.figure, "drawArriving", "drawn as it arrives");
        });
        ui.horizontal(|ui| {
            ui.text_edit_singleline(&mut self.open_path).on_hover_text(".npy or CSV");
            if ui.button("Open").clicked() {
                match signals::load(&self.open_path) {
                    Ok(lines) => {
                        for line in lines {
                            self.add_line(&line.name, &line.values);
                        }
                    }
                    Err(error) => self.status = error,
                }
            }
        });
        if ui.button("Remove every line").clicked() {
            self.stream = None;
            self.line_times.clear();
            let _ = self.figure().clear();
        }
        let before = self.x_axis;
        ComboBox::from_label("x").selected_text(X_AXES[self.x_axis]).show_ui(ui, |ui| {
            for (i, name) in X_AXES.iter().enumerate() {
                ui.selectable_value(&mut self.x_axis, i, *name);
            }
        });
        if self.x_axis != before {
            self.apply_x_axis();
        }
        let before = self.appetite;
        ui.horizontal(|ui| {
            ui.label("RAM budget");
            ui.selectable_value(&mut self.appetite, Appetite::Low, "low");
            ui.selectable_value(&mut self.appetite, Appetite::Medium, "medium");
            ui.selectable_value(&mut self.appetite, Appetite::Greedy, "greedy");
        });
        if self.appetite != before {
            let appetite = self.appetite;
            let _ = self.figure().set_appetite(appetite);
        }
        ui.label(
            "Wheel zooms about the pointer; Shift across, Control up. Drag pans. Right-drag zooms to a band. \
             Double-click puts the view back. Alt-drag or middle-drag moves a line, Alt+Control+wheel scales \
             it, Control-click puts it back.",
        );
    }

    fn axes_panel(&mut self, ui: &mut Ui) {
        let figure = &mut self.view.figure;
        scale(ui, figure, "x");
        scale(ui, figure, "y");
        let grids: Vec<String> = GRIDS.iter().map(|g| (*g).to_owned()).collect();
        choice(ui, figure, "grid", "grid", &grids);
        if figure.get_text("grid").unwrap_or_default() == "custom" {
            ui.horizontal(|ui| {
                for name in ["gridStepX", "gridStepY"] {
                    let mut step = figure.get_number(name).unwrap_or(0.0);
                    ui.label(name);
                    if ui.add(DragValue::new(&mut step).speed(1.0).range(0.0..=1e12)).changed() {
                        let _ = figure.set_number(name, step);
                    }
                }
            });
        }
        toggle(ui, figure, "minorNumbers", "number what lies between powers");
        toggle(ui, figure, "flipped", "flipped: x up, y across");
        text(ui, figure, "title", "title");
        text(ui, figure, "xLabel", "x label");
        text(ui, figure, "yLabel", "y label");
        ui.horizontal(|ui| {
            // bare: the pane and its border -- a cell of a grid of figures.
            choice(ui, figure, "frame", "frame", &["full".to_owned(), "bare".to_owned()]);
            toggle(ui, figure, "xAxis", "x numbered");
            toggle(ui, figure, "yAxis", "y numbered");
        });
    }

    fn gestures_panel(&mut self, ui: &mut Ui) {
        let figure = &mut self.view.figure;
        toggle(ui, figure, "viewGestures", "the pointer pans, zooms and fits");
        let wheels: Vec<String> = ["always", "control", "never"].map(str::to_owned).into();
        choice(ui, figure, "wheelZoom", "the wheel zooms", &wheels);
        choice(
            ui,
            figure,
            "zoomModifiers",
            "zoom keys",
            &["viewer".to_owned(), "keycaps".to_owned()],
        );
        toggle(ui, figure, "pointClicks", "a click selects the point under it");
        choice(ui, figure, "bandButton", "Shift-band button", &["right".into(), "left".into()]);
        choice(ui, figure, "doubleClick", "a double click", &["fit".into(), "empty".into()]);
        ui.horizontal(|ui| {
            if ui.button("Count the points in view").clicked() {
                self.in_view = self.count_points_in_view();
            }
            ui.label(&self.in_view);
        });
    }

    /// How many points the pane holds, as a host asks for a band of its own.
    fn count_points_in_view(&mut self) -> String {
        let Some(area) = self.view.last_scene().map(|scene| scene.area) else {
            return String::new();
        };
        let (x1, y1) = (area.x + area.width, area.y + area.height);
        match self.view.figure.points_in(area.x, area.y, x1, y1) {
            Ok(held) => format!("{} points", held.len()),
            Err(error) => error.to_string(),
        }
    }

    /// Every scatter of at most MOST_LABELLED points labelled with its ids, or
    /// none.
    fn label_points(&mut self, on: bool) {
        let figure = &mut self.view.figure;
        for line in 0..figure.line_count() {
            let length = figure.line_length(line);
            if figure.line_kind(line) != LineKind::Points || length > MOST_LABELLED {
                continue;
            }
            let names: Vec<String> =
                if on { (0..length).map(|k| format!("#{k}")).collect() } else { Vec::new() };
            let said: Vec<&str> = names.iter().map(String::as_str).collect();
            let _ = figure.set_point_labels(line, &said);
        }
    }

    /// A rule across the middle of the view each way, a slope of the view's
    /// own through its middle, dashed, a box over its middle third, and a note:
    /// what a host draws in the data's units.
    fn add_references(&mut self) {
        let figure = &mut self.view.figure;
        let [x0, x1, y0, y1] = figure.view();
        let (mx, my) = ((x0 + x1) / 2.0, (y0 + y1) / 2.0);
        let _ = figure.add_rule(Axis::X, mx, "middle");
        if let Ok(rule) = figure.add_rule(Axis::Y, y0 + 0.75 * (y1 - y0), "three quarters") {
            let _ = figure.set_reference_text(rule, "dash", "dotted");
        }
        if let Ok(slope) = figure.add_slope(mx, my, (y1 - y0) / (x1 - x0), "slope") {
            let _ = figure.set_reference_text(slope, "dash", "dashed");
        }
        let third = (x1 - x0) / 3.0;
        if let Ok(window) = figure.add_box([x0 + third, x1 - third], [y0, y1], "a window") {
            let veil = Rgba { red: 0.3, green: 0.6, blue: 1.0, alpha: 0.12 };
            let _ = figure.set_reference_colour(window, "fill", Some(veil));
        }
        let _ = figure.add_text(x0 + third / 2.0, my, "a note");
    }

    /// The x axis numbered in words at five places across the view, or in its
    /// own numbers again.
    fn name_ticks(&mut self, on: bool) {
        let figure = &mut self.view.figure;
        if !on {
            let _ = figure.set_ticks(Axis::X, &[], &[]);
            return;
        }
        let [x0, x1, ..] = figure.view();
        let values: Vec<f64> = (0..5).map(|k| x0 + (x1 - x0) * (0.1 + 0.2 * k as f64)).collect();
        let _ = figure.set_ticks(Axis::X, &values, &NAMED);
    }

    /// A contour, a histogram, a band, a map or an envelope, placed in the
    /// view.
    fn add_kind(&mut self, which: usize) {
        let [x0, x1, y0, y1] = self.view.figure.view();
        let (w, h) = (x1 - x0, y1 - y0);
        let (mx, my) = ((x0 + x1) / 2.0, (y0 + y1) / 2.0);
        let turn = std::f64::consts::TAU;
        let figure = &mut self.view.figure;
        match which {
            0 => {
                // A contour that turns back and closes on itself: a rose round
                // the middle of the view.
                let n = 2000;
                let t: Vec<f64> = (0..=n).map(|i| turn * f64::from(i) / f64::from(n)).collect();
                let r: Vec<f64> = t.iter().map(|t| 1.0 + 0.35 * (5.0 * t).cos()).collect();
                let x: Vec<f64> =
                    t.iter().zip(&r).map(|(t, r)| mx + 0.2 * w * r * t.cos()).collect();
                let y: Vec<f64> =
                    t.iter().zip(&r).map(|(t, r)| my + 0.25 * h * r * t.sin()).collect();
                let _ = figure.add_path(&x, &y, "contour");
            }
            1 => {
                // Sixty bins across the middle of the view, rising from zero.
                let edges: Vec<f64> =
                    (0..=60).map(|k| x0 + w * (0.1 + 0.8 * f64::from(k) / 60.0)).collect();
                let counts: Vec<f64> = (0..60)
                    .map(|k| {
                        let z = (f64::from(k) - 30.0) / 10.0;
                        0.5 * h.abs() * (-z * z).exp() * (1.0 + 0.2 * f64::from(k).sin())
                    })
                    .collect();
                let _ = figure.add_bins(&edges, &counts, "histogram");
            }
            2 => {
                // A spread round a wave across the view, missing where it has
                // no samples, on an index axis of its own that spans the view.
                let n = 4000usize;
                let mut low = Vec::with_capacity(n);
                let mut high = Vec::with_capacity(n);
                for i in 0..n {
                    let u = i as f64 / (n - 1) as f64;
                    let centre = my + 0.2 * h * (3.0 * turn * u).sin();
                    let spread = h * (0.05 + 0.04 * (1.0 + (turn * 2.0 * u).sin()));
                    let missing = i >= n * 6 / 10 && i < n * 62 / 100;
                    low.push(if missing { f64::NAN } else { centre - spread });
                    high.push(centre + spread);
                }
                if let Ok(line) = figure.add_band(&low, &high, "band") {
                    let _ = figure.set_line_index_axis(line, x0, w / (n - 1) as f64);
                }
            }
            4 => {
                // Five runs of a damped wave, each on an index axis of its
                // own across the view, and their envelope: the least and the
                // greatest they have in each column, whatever x each is on,
                // and their mean through it.
                let n = 600usize;
                let mut members = Vec::new();
                for run in 0..5 {
                    let values: Vec<f64> = (0..n)
                        .map(|i| {
                            let u = i as f64 / (n - 1) as f64;
                            my + 0.3
                                * h
                                * (-2.0 * u).exp()
                                * (turn * (3.0 + 0.2 * f64::from(run)) * u).sin()
                        })
                        .collect();
                    if let Ok(line) = figure.add_line(&values, &format!("run {}", run + 1)) {
                        let step = w * (0.8 + 0.03 * f64::from(run)) / (n - 1) as f64;
                        let _ = figure.set_line_index_axis(line, x0 + 0.05 * w, step);
                        members.push(line);
                    }
                }
                let _ = figure.add_envelope(&members, "envelope", true);
                self.line_times.extend([0; 5]);
            }
            _ => {
                // A model's value over two inputs on 40 by 30 nodes, over most
                // of the view.
                self.map_box = [mx - 0.45 * w, mx + 0.45 * w, my - 0.45 * h, my + 0.45 * h];
                let map = demo_map(40, 30, self.map_box);
                self.map_line = figure.add_grid(&map.x, &map.y, &map.values, "map").ok();
            }
        }
        self.line_times.push(0);
    }

    /// The map's line, while there is one.
    fn map(&self) -> Option<i32> {
        let figure = &self.view.figure;
        self.map_line
            .filter(|&line| line < figure.line_count() && figure.line_kind(line) == LineKind::Grid)
    }

    /// The map veiled (1) or hatched (2) where it extrapolates, or neither.
    fn mask_map(&mut self, how: usize) {
        let Some(line) = self.map() else { return };
        let figure = &mut self.view.figure;
        if how == 0 {
            let _ = figure.set_grid_mask(line, None, Rgba::default(), false);
            return;
        }
        let (nx, ny) = if figure.line_length(line) == 40 * 30 { (40, 30) } else { (160, 120) };
        let map = demo_map(nx, ny, self.map_box);
        let colour =
            if how == 1 { Rgba::new(0.5, 0.5, 0.5, 0.6) } else { Rgba::new(0.1, 0.1, 0.1, 0.85) };
        let _ = figure.set_grid_mask(line, Some(&map.outside), colour, how == 2);
    }

    /// 160 by 120 nodes over the same box, in place: the same line, the same
    /// view.
    fn finer_map(&mut self) {
        let Some(line) = self.map() else { return };
        let map = demo_map(160, 120, self.map_box);
        let _ = self.view.figure.set_grid(line, &map.x, &map.y, &map.values);
    }

    fn remove_kinds(&mut self) {
        let figure = &mut self.view.figure;
        // Every kind but a line and a scatter, and the runs an envelope was
        // added with.
        let mut going: Vec<bool> = (0..figure.line_count())
            .map(|line| !matches!(figure.line_kind(line), LineKind::Line | LineKind::Points))
            .collect();
        for line in 0..figure.line_count() {
            for member in figure.envelope_of(line).unwrap_or_default() {
                going[member as usize] = true;
            }
        }
        for line in (0..figure.line_count()).rev() {
            if going[line as usize]
                && figure.remove_line(line).is_ok()
                && (line as usize) < self.line_times.len()
            {
                self.line_times.remove(line as usize);
            }
        }
        self.map_line = None;
    }

    fn colour_lines_by_value(&mut self, on: bool) {
        self.lines_by_value = on;
        let figure = &mut self.view.figure;
        for line in 0..figure.line_count() {
            if figure.line_kind(line) == LineKind::Line {
                let _ = figure.set_line_bool(line, "colourByValue", on);
                let _ = figure.set_line_number(line, "colourValue", f64::from(line));
            }
        }
    }

    fn kinds_panel(&mut self, ui: &mut Ui) {
        let mut on = self.lines_by_value;
        if ui
            .checkbox(&mut on, "Lines on the colour axis, each by its number")
            .on_hover_text("An ensemble coloured by a parameter, as a scatter's points are")
            .changed()
        {
            self.colour_lines_by_value(on);
        }
        ui.horizontal(|ui| {
            ui.label("Placed in the view");
            for (which, name) in
                ["A contour", "A histogram", "A band", "A map", "An envelope"].iter().enumerate()
            {
                if ui.button(*name).clicked() {
                    self.add_kind(which);
                }
            }
        });
        ui.horizontal(|ui| {
            ui.label("The map");
            for (how, name) in
                ["No veil", "Veil where it extrapolates", "Hatch it"].iter().enumerate()
            {
                if ui.button(*name).clicked() {
                    self.mask_map(how);
                }
            }
            if ui.button("A finer map in its place").clicked() {
                self.finer_map();
            }
        });
        if ui.button("Remove these kinds").clicked() {
            self.remove_kinds();
        }
    }

    fn marks_panel(&mut self, ui: &mut Ui) {
        ui.horizontal(|ui| {
            if ui.button("Rules, a slope, a box and a note").clicked() {
                self.add_references();
            }
            if ui.button("None").clicked() {
                let _ = self.view.figure.clear_references();
            }
        });
        ui.horizontal(|ui| {
            ui.label("x numbered");
            if ui.button("in words").clicked() {
                self.name_ticks(true);
            }
            if ui.button("in its numbers").clicked() {
                self.name_ticks(false);
            }
        });
    }

    fn lines_panel(&mut self, ui: &mut Ui) {
        let figure = &mut self.view.figure;
        ui.horizontal(|ui| {
            toggle(ui, figure, "markers", "markers");
            toggle(ui, figure, "cursor", "crosshair");
            let mut width = figure.style("lineWidth").unwrap_or(1.0);
            ui.label("width");
            if ui.add(DragValue::new(&mut width).speed(0.1).range(0.5..=8.0)).changed() {
                let _ = figure.set_style("lineWidth", width);
            }
        });
        ui.horizontal(|ui| {
            ui.label("drawing");
            let figure = &mut self.view.figure;
            let current = figure.get_text("drawing").unwrap_or_default();
            for name in ["stroke", "bars", "adaptive"] {
                let chosen = ui.selectable_label(current == name, name).on_hover_text(
                    "stroke: through the extremes of each bucket. bars: one a device column, \
                     smallest to largest. adaptive: bars where a line fills its columns, a \
                     stroke where it is a line.",
                );
                if chosen.clicked() {
                    let _ = figure.set_text("drawing", name);
                }
            }
        });
        ui.horizontal(|ui| {
            ui.label("strokes");
            ui.selectable_value(&mut self.view.strokes, Strokes::Triangles, "plotcore's triangles");
            ui.selectable_value(&mut self.view.strokes, Strokes::Feathered, "feathered");
        });
        let figure = &mut self.view.figure;
        let mut modes = plotcore::palette_names();
        modes.extend(plotcore::ramp_names());
        modes.extend(["same".to_owned(), "range".to_owned()]);
        choice(ui, figure, "colours.mode", "colours", &modes);
        ui.horizontal(|ui| {
            toggle(ui, figure, "colours.reversed", "reversed");
            ui.label("same");
            colour(ui, figure, "colours.single");
            ui.label("range");
            colour(ui, figure, "colours.rangeFrom");
            colour(ui, figure, "colours.rangeTo");
            // Choosing one pins all three; this gives them back to the ground.
            if ui.button("follow the ground").clicked() {
                let _ = figure.set_bool("colours.custom", false);
            }
        });
        ui.horizontal(|ui| {
            ui.label("map's slice");
            for name in ["colours.from", "colours.to"] {
                let mut at = figure.get_number(name).unwrap_or(0.0);
                if ui.add(egui::Slider::new(&mut at, 0.0..=1.0)).changed() {
                    let _ = figure.set_number(name, at);
                }
            }
        });
        ui.horizontal(|ui| {
            toggle(ui, figure, "legend", "legend");
            let corners: Vec<String> = CORNERS.iter().map(|c| (*c).to_owned()).collect();
            choice(ui, figure, "legendCorner", "corner", &corners);
        });
        ui.horizontal(|ui| {
            // Rows 0: as many as fit. Height 0: as tall as its rows.
            measure(ui, figure, "legendRows", "its rows", (0.0, 200.0));
            measure(ui, figure, "legendWidth", "width", (0.1, 1.0));
            measure(ui, figure, "legendHeight", "height", (0.0, 1.0));
        });
        ui.horizontal(|ui| {
            switch(ui, figure, "legendReach", "reach over the gutter");
            switch(ui, figure, "legendUnits", "keep [units] whole");
        });
        ui.horizontal(|ui| {
            let mut highlighted = figure.get_number("highlighted").unwrap_or(-1.0) as i32;
            ui.label("highlight");
            if ui
                .add(DragValue::new(&mut highlighted).range(-1..=figure.line_count() - 1))
                .changed()
            {
                let _ = figure.set_number("highlighted", f64::from(highlighted));
            }
            toggle(ui, figure, "bundle", "bundle");
            toggle(ui, figure, "stacked", "stacked");
        });
        ui.horizontal(|ui| {
            toggle(ui, figure, "dark", "dark");
            toggle(ui, figure, "paper", "publication");
        });
        // Sixteen columns are wider than the panel; they scroll, rather than
        // the panel growing over the plot.
        egui::ScrollArea::horizontal().id_salt("lines").show(ui, |ui| self.lines_table(ui));
    }

    fn points_panel(&mut self, ui: &mut Ui) {
        let figure = &mut self.view.figure;
        ui.horizontal(|ui| {
            ui.label("drawn as");
            let current = figure.get_text("pointDrawing").unwrap_or_default();
            for name in ["adaptive", "markers", "image"] {
                let chosen = ui.selectable_label(current == name, name).on_hover_text(
                    "markers: a dot a point drawn, painted here. image: plotcore paints the \
                     pane's pixels. adaptive: markers while a scatter is sparse.",
                );
                if chosen.clicked() {
                    let _ = figure.set_text("pointDrawing", name);
                }
            }
        });
        let ramps = plotcore::ramp_names();
        choice(ui, figure, "colourMap", "colour axis", &ramps);
        ui.horizontal(|ui| {
            toggle(ui, figure, "colourReversed", "reversed");
            toggle(ui, figure, "colourLog", "logarithmic");
            toggle(ui, figure, "colourBar", "bar");
        });
        text(ui, figure, "colourLabel", "its name");
        toggle(ui, figure, "pointGestures", "a click and a Shift-band select");
        let styles: Vec<String> = ["dim", "mark"].map(str::to_owned).into();
        choice(ui, figure, "selectionStyle", "a selection shown by", &styles);
        ui.horizontal(|ui| {
            // An element ringed over everything: a table's cursor, say.
            ui.label("focus: line");
            for (name, low) in [("focusLine", -1), ("focusElement", -1)] {
                let mut value = figure.get_number(name).unwrap_or(-1.0) as i64;
                if ui.add(DragValue::new(&mut value).range(low..=i64::MAX)).changed() {
                    let _ = figure.set_number(name, value as f64);
                }
                if name == "focusLine" {
                    ui.label("element");
                }
            }
        });
        ui.horizontal(|ui| {
            toggle(ui, &mut self.view.figure, "pointLabels", "labels");
            if ui.button("Label the points with their ids").clicked() {
                self.label_points(true);
            }
            if ui.button("No labels").clicked() {
                self.label_points(false);
            }
        });
        let figure = &mut self.view.figure;
        let said: Vec<String> = (0..figure.line_count())
            .filter(|&line| figure.line_kind(line) == LineKind::Points)
            .filter_map(|line| {
                let count = figure.selection(line).map(|s| s.len()).unwrap_or(0);
                (count > 0).then(|| {
                    format!("{}: {count} selected", figure.line_name(line).unwrap_or_default())
                })
            })
            .collect();
        ui.label(if said.is_empty() { "nothing selected".to_owned() } else { said.join("; ") });
        if ui.button("Clear the selection").clicked() {
            let _ = figure.clear_selection();
        }
    }

    fn lines_table(&mut self, ui: &mut Ui) {
        self.line_times.resize(self.view.figure.line_count().max(0) as usize, 0);
        egui::Grid::new("lines").striped(true).show(ui, |ui| {
            for heading in [
                "show",
                "name",
                "colour",
                "own y",
                "fixed",
                "y label",
                "scale",
                "shift",
                "pickable",
                "markers",
                "width",
                "in legend",
                "group",
                "emphasised",
                "marker",
                "filled",
                "size",
                "dash",
                "time",
                "",
            ] {
                ui.strong(heading);
            }
            ui.end_row();
            for line in 0..self.view.figure.line_count() {
                let figure = &mut self.view.figure;
                let mut shown = figure.line_bool(line, "visible").unwrap_or(true);
                if ui.checkbox(&mut shown, "").changed() {
                    let _ = figure.set_line_bool(line, "visible", shown);
                }
                let ready = if figure.line_ready(line) { "" } else { " (arriving)" };
                ui.label(format!("{}{ready}", figure.line_name(line).unwrap_or_default()));
                let own = figure.line_colour(line).unwrap_or(None);
                ui.horizontal(|ui| {
                    let mut chosen = own.map_or(Color32::WHITE, plotcore_egui::colour);
                    if ui.color_edit_button_srgba(&mut chosen).changed() {
                        let _ = figure.set_line_colour(line, Some(rgba(chosen)));
                    }
                    if own.is_some() && ui.small_button("cycle").clicked() {
                        let _ = figure.set_line_colour(line, None);
                    }
                });
                for name in ["ownAxis", "axisFixed"] {
                    let mut on = figure.line_bool(line, name).unwrap_or(false);
                    if ui.checkbox(&mut on, "").changed() {
                        let _ = figure.set_line_bool(line, name, on);
                    }
                }
                let mut label = figure.line_text(line, "axisLabel").unwrap_or_default();
                if ui.add(egui::TextEdit::singleline(&mut label).desired_width(70.0)).changed() {
                    let _ = figure.set_line_text(line, "axisLabel", &label);
                }
                for name in ["scale", "shift"] {
                    let mut value = figure.line_number(line, name).unwrap_or(0.0);
                    let speed = if name == "scale" { 0.01 } else { 0.1 };
                    if ui.add(DragValue::new(&mut value).speed(speed)).changed() {
                        let _ = figure.set_line_number(line, name, value);
                    }
                }
                let mut pickable = figure.line_bool(line, "pickable").unwrap_or(true);
                if ui.checkbox(&mut pickable, "").changed() {
                    let _ = figure.set_line_bool(line, "pickable", pickable);
                }
                // The figure's markers, or the line's own.
                let marks = figure.line_text(line, "markers").unwrap_or_default();
                let said = MARKS.iter().find(|(v, _)| *v == marks).map_or("", |(_, l)| l);
                ComboBox::from_id_salt(("markers", line)).selected_text(said).show_ui(ui, |ui| {
                    for (value, label) in MARKS {
                        if ui.selectable_label(marks == value, label).clicked() {
                            let _ = figure.set_line_text(line, "markers", value);
                        }
                    }
                });
                // 0: the style's.
                let mut width = figure.line_number(line, "width").unwrap_or(0.0);
                if ui.add(DragValue::new(&mut width).speed(0.1).range(0.0..=12.0)).changed() {
                    let _ = figure.set_line_number(line, "width", width);
                }
                let mut listed = figure.line_bool(line, "legend").unwrap_or(true);
                if ui.checkbox(&mut listed, "").changed() {
                    let _ = figure.set_line_bool(line, "legend", listed);
                }
                let mut group = figure.line_text(line, "legendGroup").unwrap_or_default();
                if ui.add(egui::TextEdit::singleline(&mut group).desired_width(50.0)).changed() {
                    let _ = figure.set_line_text(line, "legendGroup", &group);
                }
                let mut emphasised = figure.line_bool(line, "emphasised").unwrap_or(false);
                if ui.checkbox(&mut emphasised, "").changed() {
                    let _ = figure.set_line_bool(line, "emphasised", emphasised);
                }
                // What its points, or its marked samples, are drawn as.
                let shape = figure.line_text(line, "marker").unwrap_or_default();
                ComboBox::from_id_salt(("marker", line)).selected_text(&shape).show_ui(ui, |ui| {
                    for name in SHAPES {
                        if ui.selectable_label(shape == name, name).clicked() {
                            let _ = figure.set_line_text(line, "marker", name);
                        }
                    }
                });
                let mut filled = figure.line_bool(line, "markerFilled").unwrap_or(true);
                if ui.checkbox(&mut filled, "").changed() {
                    let _ = figure.set_line_bool(line, "markerFilled", filled);
                }
                // 0: the style's.
                let mut size = figure.line_number(line, "markerSize").unwrap_or(0.0);
                if ui.add(DragValue::new(&mut size).speed(0.1).range(0.0..=24.0)).changed() {
                    let _ = figure.set_line_number(line, "markerSize", size);
                }
                if figure.line_kind(line) == LineKind::Points {
                    // A scatter's x is its own, and it takes no time base.
                    ui.label("");
                    ui.label("its own x");
                    if ui.small_button("put back").clicked() {
                        let _ = figure.set_line_number(line, "scale", 1.0);
                        let _ = figure.set_line_number(line, "shift", 0.0);
                    }
                    ui.end_row();
                    continue;
                }
                let dash = figure.line_text(line, "dash").unwrap_or_default();
                let was = if figure.line_has_dashes(line) {
                    3
                } else {
                    DASHES.iter().position(|d| *d == dash).unwrap_or(0)
                };
                let mut chosen = was;
                ComboBox::from_id_salt(("dash", line)).selected_text(DASHES[was]).show_ui(
                    ui,
                    |ui| {
                        for (i, name) in DASHES.iter().enumerate() {
                            ui.selectable_value(&mut chosen, i, *name);
                        }
                    },
                );
                if chosen != was {
                    self.set_line_dash(line, chosen);
                }
                let mut mode = self.line_times[line as usize];
                ComboBox::from_id_salt(("time", line)).selected_text(TIMES[mode]).show_ui(
                    ui,
                    |ui| {
                        for (i, name) in TIMES.iter().enumerate() {
                            ui.selectable_value(&mut mode, i, *name);
                        }
                    },
                );
                if mode != self.line_times[line as usize] {
                    self.line_times[line as usize] = mode;
                    self.set_line_time(line, mode);
                }
                if ui.small_button("put back").clicked() {
                    let figure = &mut self.view.figure;
                    let _ = figure.set_line_number(line, "scale", 1.0);
                    let _ = figure.set_line_number(line, "shift", 0.0);
                }
                ui.end_row();
            }
        });
    }

    fn view_panel(&mut self, ui: &mut Ui) {
        let mut window = self.view.figure.view();
        ui.horizontal(|ui| {
            for (value, label) in window.iter_mut().zip(["x from", "x to", "y from", "y to"]) {
                ui.label(label);
                ui.add(DragValue::new(value).speed(0.1));
            }
        });
        ui.horizontal(|ui| {
            if ui.button("Show this window").clicked() {
                let [x0, x1, y0, y1] = window;
                let _ = self.figure().set_view(x0, x1, y0, y1);
            }
            if ui.button("This x, y fitted").clicked() {
                let _ = self.figure().set_x_view(window[0], window[1]);
            }
            if ui.button("The whole of it").clicked() {
                let _ = self.figure().reset_view();
            }
        });
        ui.horizontal(|ui| {
            // What a fit takes in beside the lines: a parameter's bounds, say.
            ui.label("a fit takes in");
            for (text, name) in self.fit.iter_mut().zip(FITS) {
                let edit = egui::TextEdit::singleline(text).desired_width(60.0).hint_text(name);
                if ui.add(edit).changed() {
                    let value = text.trim().parse().unwrap_or(f64::NAN);
                    let _ = self.view.figure.set_number(name, value);
                }
            }
        });
        ui.checkbox(&mut self.save_lines, "a view saved with the lines' settings");
        ui.horizontal(|ui| {
            ui.text_edit_singleline(&mut self.view_path);
            if ui.button("Save view").clicked() {
                let figure = &self.view.figure;
                let state =
                    if self.save_lines { figure.state() } else { figure.state_without_lines() };
                self.status = match state {
                    Ok(state) => match std::fs::write(&self.view_path, state) {
                        Ok(()) => format!("saved {}", self.view_path),
                        Err(error) => error.to_string(),
                    },
                    Err(error) => error.to_string(),
                };
            }
            if ui.button("Load view").clicked() {
                self.status = match std::fs::read_to_string(&self.view_path) {
                    Ok(state) => match self.figure().restore(&state) {
                        Ok(()) => {
                            self.read_fit();
                            format!("loaded {}", self.view_path)
                        }
                        Err(error) => error.to_string(),
                    },
                    Err(error) => error.to_string(),
                };
            }
        });
        ui.horizontal(|ui| {
            ui.text_edit_singleline(&mut self.picture_path);
            if ui.button("Export PNG").clicked() {
                // The plot as the screen drew it, cut out of the window's next
                // frame.
                let (path, rect, ctx) =
                    (self.picture_path.clone(), self.plot_rect, ui.ctx().clone());
                let ppp = ctx.pixels_per_point();
                ctx.request_screenshot(move |image| {
                    let plot = image.region(&rect, Some(ppp));
                    let _ = save_png(&path, &plot);
                });
                self.status = format!("writing {}", self.picture_path);
            }
        });
        ui.horizontal(|ui| {
            ui.text_edit_singleline(&mut self.svg_path);
            if ui.button("Export SVG").clicked() {
                // Laid out at the size the plot has on the screen, in points:
                // a file has no pixels of its own.
                let (width, height) = (self.plot_rect.width(), self.plot_rect.height());
                self.status = match self.svg_picture(f64::from(width), f64::from(height)) {
                    Ok(svg) => match std::fs::write(&self.svg_path, svg) {
                        Ok(()) => format!("wrote {}", self.svg_path),
                        Err(error) => error.to_string(),
                    },
                    Err(error) => error.to_string(),
                };
            }
        });
    }

    /// The plot laid out at `width` by `height` as an SVG document.
    fn svg_picture(&mut self, width: f64, height: f64) -> plotcore::Result<String> {
        let request = SceneRequest {
            picture: Some((width.max(64.0), height.max(64.0))),
            pixel_ratio: 1.0,
            ..SceneRequest::default()
        };
        self.view.figure.svg(&request, None)
    }

    fn status_line(&self) -> String {
        let figure = &self.view.figure;
        let [x0, x1, y0, y1] = figure.view();
        let [zx, zy] = figure.zoom();
        let mut line =
            format!("x {x0:.6} … {x1:.6}   y {y0:.6} … {y1:.6}   zoom ×{zx:.3}, ×{zy:.3}");
        if let Some(reading) = self.view.last_scene().and_then(|s| s.reading.as_ref()) {
            let name = figure.line_name(reading.line).unwrap_or_default();
            line += &format!("   —   {name}: x {}, y {}", reading.x_text, reading.y_text);
            if reading.element >= 0 {
                line += &format!(" (#{})", reading.element);
            }
            if !reading.value_text.is_empty() {
                line += &format!(", value {}", reading.value_text);
            }
        }
        let bases: Vec<String> = (0..figure.line_count())
            .map(|i| {
                if figure.line_kind(i) == LineKind::Points {
                    "points".to_owned()
                } else {
                    figure.line_base_bucket(i).to_string()
                }
            })
            .collect();
        line += &format!(
            "   held {:.1} of {:.0} MB, base buckets {}",
            figure.held_bytes() as f64 / 1048576.0,
            figure.budget_bytes() as f64 / 1048576.0,
            bases.join(" ")
        );
        if !self.status.is_empty() {
            line += &format!("   {}", self.status);
        }
        line
    }

    /// One frame of the whole window.
    pub fn draw(&mut self, ui: &mut Ui) {
        if self.stream.is_some() {
            self.stream_step();
            ui.ctx().request_repaint();
        }
        egui::Panel::bottom("status").show(ui, |ui| {
            ui.label(self.status_line());
        });
        egui::Panel::right("settings").resizable(true).default_size(460.0).show(ui, |ui| {
            egui::ScrollArea::vertical().show(ui, |ui| {
                egui::CollapsingHeader::new("Data")
                    .default_open(true)
                    .show(ui, |ui| self.data_panel(ui));
                egui::CollapsingHeader::new("Axes")
                    .default_open(true)
                    .show(ui, |ui| self.axes_panel(ui));
                egui::CollapsingHeader::new("Lines")
                    .default_open(true)
                    .show(ui, |ui| self.lines_panel(ui));
                egui::CollapsingHeader::new("Points")
                    .default_open(true)
                    .show(ui, |ui| self.points_panel(ui));
                egui::CollapsingHeader::new("Marks")
                    .default_open(true)
                    .show(ui, |ui| self.marks_panel(ui));
                egui::CollapsingHeader::new("Kinds")
                    .default_open(true)
                    .show(ui, |ui| self.kinds_panel(ui));
                egui::CollapsingHeader::new("Gestures")
                    .default_open(true)
                    .show(ui, |ui| self.gestures_panel(ui));
                egui::CollapsingHeader::new("View")
                    .default_open(true)
                    .show(ui, |ui| self.view_panel(ui));
            });
        });
        egui::CentralPanel::default().frame(egui::Frame::NONE).show(ui, |ui| {
            self.plot_rect = ui.max_rect();
            self.view.show(ui);
        });
    }
}

impl Default for DemoApp {
    fn default() -> Self {
        Self::new()
    }
}

impl eframe::App for DemoApp {
    fn ui(&mut self, ui: &mut Ui, _frame: &mut eframe::Frame) {
        self.draw(ui);
    }
}

fn save_png(path: &str, image: &egui::ColorImage) -> Result<(), String> {
    let file = std::fs::File::create(path).map_err(|e| e.to_string())?;
    let mut encoder = png::Encoder::new(
        std::io::BufWriter::new(file),
        image.resolution()[0] as u32,
        image.resolution()[1] as u32,
    );
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Eight);
    let mut writer = encoder.write_header().map_err(|e| e.to_string())?;
    writer.write_image_data(image.as_raw()).map_err(|e| e.to_string())
}

// --- the self-test ------------------------------------------------------------------

mod self_test {
    use super::*;
    use egui::{
        Event, Modifiers, MouseWheelSource, MouseWheelUnit, PointerButton, Pos2, RawInput,
        TouchPhase, Vec2,
    };
    use plotcore::{Layer, MarkKind, MarkerShape, Scene};

    /// How many marks of the data layer of `kind` a scene has, under the
    /// lines and over them.
    fn data_marks(scene: &Scene, kind: MarkKind) -> usize {
        scene
            .under
            .iter()
            .chain(&scene.over)
            .filter(|m| m.layer == Layer::Data && m.kind == kind)
            .count()
    }

    struct Walk {
        ctx: egui::Context,
        app: DemoApp,
        failed: usize,
    }

    impl Walk {
        fn frame(&mut self, events: Vec<Event>) -> plotcore::Scene {
            let input = RawInput {
                screen_rect: Some(egui::Rect::from_min_size(Pos2::ZERO, Vec2::new(1400.0, 820.0))),
                events,
                ..RawInput::default()
            };
            let app = &mut self.app;
            let output = self.ctx.run_ui(input, |ui| app.draw(ui));
            output.drop_without_applying_deltas();
            self.app.view.last_scene().cloned().unwrap_or_default()
        }

        fn check(&mut self, ok: bool, what: &str) {
            println!("{}{what}", if ok { "  ok    " } else { "  FAIL  " });
            self.failed += usize::from(!ok);
        }

        /// The names AccessKit is given for images, as a screen reader asks.
        fn images(&mut self) -> Vec<String> {
            self.ctx.enable_accesskit();
            let input = RawInput {
                screen_rect: Some(egui::Rect::from_min_size(Pos2::ZERO, Vec2::new(1400.0, 820.0))),
                ..RawInput::default()
            };
            let app = &mut self.app;
            let mut output = self.ctx.run_ui(input, |ui| app.draw(ui));
            output.textures_delta.clear();
            let update = output.platform_output.accesskit_update.take();
            output.drop_without_applying_deltas();
            update
                .map(|update| {
                    update
                        .nodes
                        .iter()
                        .filter(|(_, node)| node.role() == egui::Role::Image)
                        .filter_map(|(_, node)| node.label().map(str::to_owned))
                        .collect()
                })
                .unwrap_or_default()
        }

        fn click(&mut self, at: Pos2, button: PointerButton, modifiers: Modifiers) {
            let press = |pressed| Event::PointerButton { pos: at, button, pressed, modifiers };
            self.frame(vec![Event::PointerMoved(at), press(true)]);
            self.frame(vec![press(false)]);
        }

        fn wheel(&mut self, at: Pos2, notches: f32, modifiers: Modifiers) -> plotcore::Scene {
            self.frame(vec![Event::PointerMoved(at)]);
            self.frame(vec![Event::MouseWheel {
                unit: MouseWheelUnit::Line,
                delta: Vec2::new(0.0, notches),
                phase: TouchPhase::Move,
                source: MouseWheelSource::Unknown,
                modifiers,
            }])
        }

        fn drag(
            &mut self,
            from: Pos2,
            to: Pos2,
            button: PointerButton,
            modifiers: Modifiers,
        ) -> plotcore::Scene {
            let press = |pressed, pos| Event::PointerButton { pos, button, pressed, modifiers };
            self.frame(vec![Event::PointerMoved(from), press(true, from)]);
            self.frame(vec![Event::PointerMoved(to)]);
            self.frame(vec![press(false, to)])
        }
    }

    pub fn run() -> usize {
        println!("plotcore egui example, self-test");
        let mut walk = Walk { ctx: egui::Context::default(), app: DemoApp::new(), failed: 0 };
        walk.app.add_every_signal();
        let whole = walk.frame(vec![]);
        walk.check(whole.lines.len() == 8, "every signal is drawn");
        let area = whole.area;
        let origin = walk.app.plot_rect.min;
        let middle = origin
            + Vec2::new((area.x + area.width / 2.0) as f32, (area.y + area.height / 2.0) as f32);

        let zoomed = walk.wheel(middle, 3.0, Modifiers::NONE);
        walk.check(
            zoomed.view[1] - zoomed.view[0] < whole.view[1] - whole.view[0],
            "the wheel zooms in",
        );
        let across = walk.wheel(middle, 2.0, Modifiers::SHIFT);
        walk.check(across.view[2..] == zoomed.view[2..], "Shift zooms across alone");
        let panned = walk.drag(
            middle,
            middle + Vec2::new(80.0, 0.0),
            PointerButton::Primary,
            Modifiers::NONE,
        );
        walk.check(panned.view[0] < across.view[0], "a drag pans");
        let from = middle - Vec2::new(100.0, 60.0);
        walk.frame(vec![
            Event::PointerMoved(from),
            Event::PointerButton {
                pos: from,
                button: PointerButton::Secondary,
                pressed: true,
                modifiers: Modifiers::NONE,
            },
        ]);
        let banding = walk.frame(vec![Event::PointerMoved(middle + Vec2::new(100.0, 60.0))]);
        walk.check(banding.band.is_some(), "a right drag draws its band");
        let banded = walk.frame(vec![Event::PointerButton {
            pos: middle + Vec2::new(100.0, 60.0),
            button: PointerButton::Secondary,
            pressed: false,
            modifiers: Modifiers::NONE,
        }]);
        walk.check(
            banded.band.is_none()
                && banded.view[1] - banded.view[0] < panned.view[1] - panned.view[0],
            "...and zooms to it",
        );
        walk.app.view.figure.reset_view().unwrap();
        let back = walk.frame(vec![Event::PointerMoved(middle)]);
        walk.check(back.view == whole.view, "the whole of it again");
        walk.check(back.reading.is_some(), "the crosshair reads a sample");

        // A line moved with Alt, scaled with Alt and Control, put back.
        let run = &back.lines[1].runs[0];
        let [x, y] = run[run.len() / 2];
        let at = origin + Vec2::new(x as f32, y as f32);
        let under = walk.app.view.figure.line_at(x, y, 12.0);
        walk.check(under.is_some(), "a line is under the pointer");
        let under = under.unwrap_or(0);
        walk.drag(at, at + Vec2::new(0.0, 30.0), PointerButton::Primary, Modifiers::ALT);
        walk.check(
            walk.app.view.figure.line_number(under, "shift").unwrap() != 0.0,
            "Alt and a drag move it",
        );
        let ctrl_alt = Modifiers { alt: true, ctrl: true, ..Modifiers::NONE };
        walk.wheel(at + Vec2::new(0.0, 30.0), 2.0, ctrl_alt);
        walk.check(
            walk.app.view.figure.line_number(under, "scale").unwrap() != 1.0,
            "Alt, Control and the wheel scale it",
        );
        let held = at + Vec2::new(0.0, 30.0);
        walk.drag(held, held, PointerButton::Primary, Modifiers::CTRL);
        let figure = &walk.app.view.figure;
        let put_back = figure.line_number(under, "scale").unwrap() == 1.0
            && figure.line_number(under, "shift").unwrap() == 0.0;
        walk.check(put_back, "Control and a click put it back");

        // Every setting, once, drawn.
        let figure = &mut walk.app.view.figure;
        figure.set_index_axis(1.0, 1.0).unwrap();
        figure.set_bool("xLog", true).unwrap();
        figure.set_bool("yLog", true).unwrap();
        figure.set_number("xLogBase", 3.0).unwrap();
        figure.set_number("yLogBase", E).unwrap();
        figure.set_bool("minorNumbers", true).unwrap();
        let logs = walk.frame(vec![]);
        walk.check(
            logs.lines.len() == 8 && logs.message.is_empty(),
            "both axes logarithmic, bases 3 and e",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_bool("xLog", false).unwrap();
        figure.set_bool("yLog", false).unwrap();
        for grid in GRIDS {
            walk.app.view.figure.set_text("grid", grid).unwrap();
            walk.app.view.figure.set_number("gridStepX", 100_000.0).unwrap();
            let ruled = walk.frame(vec![]);
            walk.check(
                (grid == "none") == ruled.rules().next().is_none(),
                &format!("the {grid} grid"),
            );
        }
        let figure = &mut walk.app.view.figure;
        figure.set_text("grid", "loose").unwrap();
        figure.set_text("title", "Every signal").unwrap();
        figure.set_bool("flipped", true).unwrap();
        let scene = walk.frame(vec![]);
        walk.check(scene.lines.len() == 8, "flipped");
        walk.app.view.figure.set_bool("flipped", false).unwrap();

        let barred =
            |scene: &plotcore::Scene| scene.lines.iter().filter(|l| !l.bars.is_empty()).count();
        let scene = walk.frame(vec![]);
        walk.check(barred(&scene) == 0, "a line is a stroke until it is asked to be anything else");
        walk.app.view.figure.set_text("drawing", "bars").unwrap();
        let scene = walk.frame(vec![]);
        walk.check(
            scene.lines.len() == 8 && barred(&scene) > 0,
            "bars, for the lines dense enough",
        );
        walk.app.view.figure.set_bool("flipped", true).unwrap();
        let scene = walk.frame(vec![]);
        walk.check(barred(&scene) > 0, "...and across the pane when flipped");
        walk.app.view.figure.set_bool("flipped", false).unwrap();
        walk.app.view.figure.set_text("drawing", "adaptive").unwrap();
        // The twelve decades stretch the y axis until every other line lies flat,
        // and a flat line is a stroke. Close enough to see the ten million as a
        // band, it is bars.
        let scene = walk.frame(vec![]);
        walk.check(barred(&scene) == 0, "adaptive: a line squeezed flat is a stroke");
        walk.app.view.figure.set_view(0.0, 1e7, -1.5, 1.5).unwrap();
        let scene = walk.frame(vec![]);
        walk.check(barred(&scene) > 0, "...and a band seen close enough is bars");
        walk.app.view.figure.reset_view().unwrap();
        walk.app.view.figure.set_text("drawing", "stroke").unwrap();
        let scene = walk.frame(vec![]);
        walk.check(barred(&scene) == 0, "...and a stroke again when it is put back");

        walk.app.view.figure.set_bool("markers", true).unwrap();
        let mut modes = plotcore::palette_names();
        modes.extend(plotcore::ramp_names());
        modes.extend(["same".to_owned(), "range".to_owned()]);
        for mode in &modes {
            walk.app.view.figure.set_text("colours.mode", mode).unwrap();
            walk.frame(vec![]);
        }
        walk.check(true, "every palette, every map, same and range");
        for corner in CORNERS {
            walk.app.view.figure.set_text("legendCorner", corner).unwrap();
        }
        let scene = walk.frame(vec![]);
        walk.check(!scene.legend.is_empty(), "the legend, in every corner");
        let figure = &mut walk.app.view.figure;
        figure.set_line_bool(2, "ownAxis", true).unwrap();
        figure.set_line_text(2, "axisLabel", "gaps").unwrap();
        figure.set_line_bool(3, "ownAxis", true).unwrap();
        figure.set_line_bool(3, "axisFixed", true).unwrap();
        let scene = walk.frame(vec![]);
        walk.check(scene.area.x > back.area.x, "axes of their own, beside the pane");
        walk.app.view.figure.set_bool("stacked", true).unwrap();
        let scene = walk.frame(vec![]);
        walk.check(scene.lines.len() == 8, "stacked");
        walk.app.view.figure.set_bool("stacked", false).unwrap();
        walk.app.set_line_time(1, 2);
        walk.check(walk.app.view.figure.line_has_time(1), "a time of its own");
        walk.frame(vec![]);
        let wandering = walk.app.view.figure.view();
        walk.app.set_line_time(1, 4);
        let scene = walk.frame(vec![]);
        walk.check(
            walk.app.view.figure.line_has_time(1)
                && scene.lines.len() == 8
                && walk.app.view.figure.view() == wandering,
            "a time of its own, read through a reader",
        );
        walk.app.x_axis = 3;
        walk.app.apply_x_axis();
        let scene = walk.frame(vec![]);
        walk.check(scene.lines.len() == 8, "a shared time that wanders");
        walk.app.view.strokes = Strokes::Feathered;
        walk.frame(vec![]);
        walk.app.view.strokes = Strokes::Triangles;
        walk.app.x_axis = 0;
        walk.app.apply_x_axis();
        walk.app.set_line_time(1, 3);
        walk.check(
            !walk.app.view.figure.line_has_time(1),
            "an index axis of its own, which holds nothing",
        );
        walk.app.set_line_time(1, 0);
        let figure = &mut walk.app.view.figure;
        figure.set_line_bool(2, "ownAxis", false).unwrap();
        figure.set_line_bool(3, "ownAxis", false).unwrap();
        figure.set_bool("markers", false).unwrap();
        figure.set_text("legendCorner", "top-right").unwrap();

        // What an application around the plot asks of it.
        let images = walk.images();
        walk.check(images.iter().any(|label| label == "plot"), "the plot is found by its name");
        walk.app.view.figure.reset_view().unwrap();
        let opened = walk.frame(vec![]);
        walk.app.view.figure.set_x_view(2e6, 3e6).unwrap();
        walk.frame(vec![]);
        walk.check(
            walk.app.view.figure.zoom()[0] > 9.0,
            "a window of x, y fitted to it, and how far it is zoomed",
        );
        let bare_state = walk.app.view.figure.state_without_lines().unwrap();
        walk.check(!bare_state.contains("\"lines\""), "a view saved without the lines' settings");
        walk.app.view.figure.reset_view().unwrap();
        let unzoomed = |walk: &Walk| walk.app.view.figure.zoom() == [1.0, 1.0];
        walk.app.view.figure.set_text("wheelZoom", "never").unwrap();
        walk.wheel(middle, 3.0, Modifiers::NONE);
        walk.check(
            unzoomed(&walk) && !walk.app.view.figure.takes_wheel(plotcore::Modifiers::NONE),
            "a wheel the figure does not take goes on to the page",
        );
        walk.app.view.figure.set_text("wheelZoom", "control").unwrap();
        walk.wheel(middle, 3.0, Modifiers::NONE);
        let plain_left = unzoomed(&walk);
        walk.wheel(middle, 3.0, Modifiers::CTRL);
        walk.check(
            plain_left && !unzoomed(&walk),
            "...and under Control, Control's wheel alone is the figure's",
        );
        let figure = &mut walk.app.view.figure;
        figure.reset_view().unwrap();
        figure.set_text("wheelZoom", "always").unwrap();
        figure.set_text("zoomModifiers", "keycaps").unwrap();
        let keyed = walk.wheel(middle, 2.0, Modifiers::SHIFT);
        walk.check(
            keyed.view[..2] == opened.view[..2]
                && keyed.view[3] - keyed.view[2] < opened.view[3] - opened.view[2],
            "keycaps: Shift zooms y alone",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_text("zoomModifiers", "viewer").unwrap();
        figure.reset_view().unwrap();
        figure.set_bool("viewGestures", false).unwrap();
        walk.wheel(middle, 3.0, Modifiers::NONE);
        walk.drag(middle, middle + Vec2::new(80.0, 0.0), PointerButton::Primary, Modifiers::NONE);
        let still = walk.frame(vec![Event::PointerMoved(middle)]);
        walk.check(
            unzoomed(&walk) && still.view == opened.view && still.reading.is_some(),
            "without view gestures the view stays the host's, and the pointer reads",
        );
        walk.app.view.figure.set_bool("viewGestures", true).unwrap();
        walk.app.view.figure.set_text("frame", "bare").unwrap();
        let bare = walk.frame(vec![]);
        walk.check(
            bare.area.x < opened.area.x && bare.area.height > opened.area.height,
            "a bare frame is the pane and its border",
        );
        walk.app.view.figure.set_text("frame", "full").unwrap();
        walk.app.view.figure.set_bool("xAxis", false).unwrap();
        let unnumbered = walk.frame(vec![]);
        walk.check(
            unnumbered.area.height > opened.area.height,
            "an axis left out gives its room to the pane",
        );
        walk.app.view.figure.set_bool("xAxis", true).unwrap();
        walk.app.fit[3] = "1e15".into();
        walk.app.view.figure.set_number("fitYHigh", 1e15).unwrap();
        let taken = walk.frame(vec![]).view[3];
        walk.check(taken >= 1e15, "a fit takes in what it is asked");
        walk.app.fit[3].clear();
        walk.app.view.figure.set_number("fitYHigh", f64::NAN).unwrap();
        let let_go = walk.frame(vec![]).view[3];
        walk.check(let_go < 1e15, "...and lets it go");

        // A line's own settings.
        let drawn = |scene: &plotcore::Scene, line: i32| {
            scene.lines.iter().find(|drawn| drawn.line == line).cloned().unwrap_or_default()
        };
        walk.app.view.figure.set_line_bool(0, "pickable", false).unwrap();
        let last = walk.frame(vec![]).lines.last().map_or(-1, |drawn| drawn.line);
        walk.check(last == 0, "a line the pointer does not find is drawn last");
        walk.app.view.figure.set_line_bool(0, "pickable", true).unwrap();
        // Markers mark samples drawn one by one, so a window close enough for
        // that; and the longest line, which crosses the pane, for its dashes.
        walk.app.view.figure.set_x_view(0.0, 60.0).unwrap();
        walk.app.view.figure.set_bool("markers", true).unwrap();
        let marked = walk.frame(vec![]);
        walk.app.view.figure.set_line_text(0, "markers", "off").unwrap();
        let unmarked = walk.frame(vec![]);
        walk.check(
            !drawn(&marked, 0).markers.is_empty()
                && drawn(&unmarked, 0).markers.is_empty()
                && !drawn(&unmarked, 1).markers.is_empty(),
            "a line's own markers say more than the figure's",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_line_text(0, "markers", "").unwrap();
        figure.set_bool("markers", false).unwrap();
        figure.reset_view().unwrap();
        let longest =
            (0..figure.line_count()).max_by_key(|&line| figure.line_length(line)).unwrap_or(0);
        let solid = drawn(&walk.frame(vec![]), longest).runs.len();
        walk.app.view.figure.set_line_number(longest, "width", 3.0).unwrap();
        walk.app.set_line_dash(longest, 1);
        let dashed = drawn(&walk.frame(vec![]), longest);
        walk.check(dashed.width == 3.0 && dashed.runs.len() > solid + 20, "a line wide and dashed");
        walk.app.set_line_dash(longest, 3);
        let third = drawn(&walk.frame(vec![]), longest).runs.len();
        walk.check(
            walk.app.view.figure.line_has_dashes(longest)
                && solid + 5 < third
                && third < dashed.runs.len(),
            "...or dashed in its last third",
        );
        walk.app.set_line_dash(longest, 0);
        walk.app.view.figure.set_line_number(longest, "width", 0.0).unwrap();
        let rows = walk.frame(vec![]).legend.len();
        let figure = &mut walk.app.view.figure;
        figure.set_line_bool(4, "legend", false).unwrap();
        figure.set_line_text(5, "legendGroup", "pair").unwrap();
        figure.set_line_text(6, "legendGroup", "pair").unwrap();
        let grouped = walk.frame(vec![]).legend.len();
        walk.check(grouped + 2 == rows, "a line out of the legend, and two in one row");
        let figure = &mut walk.app.view.figure;
        figure.set_line_bool(4, "legend", true).unwrap();
        figure.set_line_text(5, "legendGroup", "").unwrap();
        figure.set_line_text(6, "legendGroup", "").unwrap();
        figure.set_style("legendRows", 0.0).unwrap();
        figure.set_style("legendHeight", 0.1).unwrap();
        let cut = walk.frame(vec![]).legend.len();
        walk.check(cut < rows, "a legend cut to a tenth of the pane");
        let figure = &mut walk.app.view.figure;
        figure.set_style("legendWidth", 0.75).unwrap();
        figure.set_style("legendReach", 1.0).unwrap();
        figure.set_style("legendUnits", 1.0).unwrap();
        let wide = walk.frame(vec![]).legend.len();
        walk.check(wide > 0, "...wider, reaching, and keeping its units");
        let figure = &mut walk.app.view.figure;
        figure.set_style("legendRows", 12.0).unwrap();
        figure.set_style("legendHeight", 0.0).unwrap();
        figure.set_style("legendWidth", 0.5).unwrap();
        figure.set_style("legendReach", 0.0).unwrap();
        figure.set_style("legendUnits", 0.0).unwrap();

        // A colour nobody chose is the ground's and follows it; one chosen
        // stays where it was put until the ground is given it back.
        let same = |a: plotcore::Rgba, b: plotcore::Rgba| {
            (a.red - b.red).abs() + (a.green - b.green).abs() + (a.blue - b.blue).abs() < 1e-9
        };
        walk.app.view.figure.set_text("colours.mode", "same").unwrap();
        let on_dark = walk.frame(vec![]).lines[0].colour;
        walk.app.view.figure.set_bool("dark", false).unwrap();
        let on_light = walk.frame(vec![]).lines[0].colour;
        walk.check(!same(on_light, on_dark), "a colour nobody chose follows the ground");
        let orange = plotcore::Rgba::new(0.9, 0.3, 0.1, 1.0);
        walk.app.view.figure.set_colour("colours.single", orange).unwrap();
        walk.app.view.figure.set_bool("dark", true).unwrap();
        let kept = walk.frame(vec![]).lines[0].colour;
        walk.check(same(kept, orange), "a colour chosen stays where it was put");
        walk.app.view.figure.set_bool("colours.custom", false).unwrap();
        let back = walk.frame(vec![]).lines[0].colour;
        walk.check(same(back, on_dark), "...until the ground is given it back");
        walk.app.view.figure.set_text("colours.mode", &plotcore::palette_names()[0]).unwrap();

        let figure = &mut walk.app.view.figure;
        figure.set_bool("dark", false).unwrap();
        figure.set_bool("paper", true).unwrap();
        walk.frame(vec![]);
        for appetite in [Appetite::Low, Appetite::Medium, Appetite::Greedy] {
            walk.app.view.figure.set_appetite(appetite).unwrap();
            walk.frame(vec![]);
        }
        let figure = &walk.app.view.figure;
        walk.check(
            figure.held_bytes() <= figure.budget_bytes(),
            "what is held is inside the budget",
        );

        walk.wheel(middle, 4.0, Modifiers::NONE);
        let before = walk.app.view.figure.view();
        let state = walk.app.view.figure.state().unwrap();
        walk.app.view.figure.reset_view().unwrap();
        walk.app.view.figure.restore(&state).unwrap();
        walk.check(walk.app.view.figure.view() == before, "a view reads back as the same window");

        walk.app.start_stream();
        let whole = walk.app.stream.as_ref().map_or(-1, |stream| stream.line);
        while walk.app.stream.is_some() {
            walk.frame(vec![]);
        }
        let scene = walk.frame(vec![]);
        walk.check(scene.lines.len() == 9, "a line streamed in pieces is drawn once it is whole");
        // The same again, drawn as it arrives: a tenth of it in, on the axis of
        // the whole of it -- so a tenth of the way to where the first one ends.
        walk.app.view.figure.set_bool("drawArriving", true).unwrap();
        walk.app.view.figure.reset_view().unwrap();
        walk.app.start_stream();
        let streamed = walk.app.stream.as_ref().map_or(-1, |stream| stream.line);
        let mut arriving = walk.frame(vec![]);
        while walk.app.stream.as_ref().is_some_and(|stream| stream.at < 500_000) {
            arriving = walk.frame(vec![]);
        }
        let right = |line: i32| {
            arriving
                .lines
                .iter()
                .filter(|drawn| drawn.line == line)
                .flat_map(|drawn| drawn.runs.iter().flatten())
                .fold(f64::NAN, |far, point| far.max(point[0]))
        };
        let share = (right(streamed) - arriving.area.x) / (right(whole) - arriving.area.x);
        walk.check(
            share > 0.05 && share < 0.2,
            "a line drawn as it arrives, on the axis of its whole length",
        );
        while walk.app.stream.is_some() {
            walk.frame(vec![]);
        }
        walk.app.view.figure.set_bool("drawArriving", false).unwrap();

        // Scatters: a million points drawn as an image of the pane; a spiral of
        // colours of its own as markers; a click that selects; a band that
        // selects; and the colour axis drawn as a bar.
        walk.app.view.figure.clear().unwrap();
        walk.app.line_times.clear();
        walk.app.add_points(0);
        walk.app.add_points(3);
        walk.app.view.figure.set_text("colourLabel", "radius").unwrap();
        let points = walk.frame(vec![]);
        walk.check(
            points.lines.len() == 2 && points.lines[0].kind == LineKind::Points,
            "a scatter of a million points is drawn",
        );
        walk.check(points.lines[0].image.is_some(), "...as an image of the pane");
        walk.check(points.colour_axis.is_some(), "...coloured through the colour axis, as a bar");
        walk.app.view.figure.set_text("pointDrawing", "markers").unwrap();
        walk.app.view.figure.set_view(-0.2, 0.2, -0.2, 0.2).unwrap();
        let dotted = walk.frame(vec![]);
        let spiral = &dotted.lines[1];
        walk.check(
            !spiral.markers.is_empty() && spiral.marker_colours.len() == spiral.markers.len(),
            "a spiral of colours of its own, as markers",
        );
        let [dx, dy] = spiral.markers[spiral.markers.len() / 2];
        let dot = walk.app.plot_rect.min + Vec2::new(dx as f32, dy as f32);
        walk.drag(dot, dot, PointerButton::Primary, Modifiers::NONE);
        let chosen = (0..2)
            .map(|line| walk.app.view.figure.selection(line).map(|s| s.len()).unwrap_or(0))
            .sum::<usize>();
        walk.check(chosen == 1, "a click selects the point under it");
        let said = walk.app.view.selection_changed();
        walk.check(said, "...and says so");
        walk.app.view.figure.reset_view().unwrap();
        let whole = walk.frame(vec![]);
        let at = |fx: f64, fy: f64| {
            walk.app.plot_rect.min
                + Vec2::new(
                    (whole.area.x + whole.area.width * fx) as f32,
                    (whole.area.y + whole.area.height * fy) as f32,
                )
        };
        let (from, to) = (at(0.4, 0.4), at(0.6, 0.6));
        walk.drag(from, to, PointerButton::Secondary, Modifiers::SHIFT);
        let after = walk.frame(vec![]);
        walk.check(
            walk.app.view.figure.selection(0).map(|s| s.len()).unwrap_or(0) > 1000
                && after.view == whole.view,
            "Shift and a right drag select what the band holds, and zoom nothing",
        );
        walk.app.in_view = walk.app.count_points_in_view();
        let counted = walk.app.in_view.split(' ').next().and_then(|n| n.parse::<usize>().ok());
        walk.check(counted.unwrap_or(0) > 1000, "the points a box holds, counted");
        let selected = |walk: &Walk| walk.app.view.figure.selection(0).map_or(0, |s| s.len());
        walk.app.view.figure.clear_selection().unwrap();
        walk.app.view.figure.set_text("bandButton", "left").unwrap();
        walk.drag(from, to, PointerButton::Primary, Modifiers::SHIFT);
        walk.check(selected(&walk) > 1000, "Shift and a left drag select, when asked");
        let figure = &mut walk.app.view.figure;
        figure.set_text("bandButton", "right").unwrap();
        figure.clear_selection().unwrap();
        figure.set_bool("pointClicks", false).unwrap();
        walk.click(from, PointerButton::Primary, Modifiers::NONE);
        walk.check(selected(&walk) == 0, "a click left to the host selects nothing");
        walk.app.view.figure.set_bool("pointClicks", true).unwrap();
        walk.app.view.figure.set_text("doubleClick", "empty").unwrap();
        let closer = walk.wheel(from, 2.0, Modifiers::NONE);
        let on_point = closer.lines[0]
            .markers
            .first()
            .map_or(from, |&[x, y]| walk.app.plot_rect.min + Vec2::new(x as f32, y as f32));
        walk.click(on_point, PointerButton::Primary, Modifiers::NONE);
        walk.click(on_point, PointerButton::Primary, Modifiers::NONE);
        walk.check(!unzoomed(&walk), "a double click on a point is the host's");
        walk.app.view.figure.set_text("doubleClick", "fit").unwrap();
        walk.app.view.figure.clear_selection().unwrap();
        walk.app.view.figure.set_bool("flipped", true).unwrap();
        let flipped = walk.frame(vec![]).lines.len();
        walk.check(flipped == 2, "scatters flipped");
        walk.app.view.figure.set_bool("flipped", false).unwrap();
        walk.app.view.figure.set_text("pointDrawing", "adaptive").unwrap();
        walk.app.add_every_signal();
        let both = walk.frame(vec![]).lines.len();
        walk.check(both == 8, "scatters and lines on one pane");

        // What a host draws in the data's units, and the words it numbers an
        // axis in: line 0 is the cloud of a million, 1 the spiral, the rest
        // signals.
        walk.app.view.figure.reset_view().unwrap();
        walk.app.add_references();
        let marked = walk.frame(vec![]);
        walk.check(
            data_marks(&marked, MarkKind::Segment) >= 3
                && data_marks(&marked, MarkKind::Box) >= 1
                && data_marks(&marked, MarkKind::Text) >= 4
                && marked.lines.len() == 8,
            "rules, a slope, a box and a note in the data's units, and no line",
        );
        walk.app.view.figure.clear_references().unwrap();
        walk.app.name_ticks(true);
        let named = walk.frame(vec![]);
        walk.check(
            NAMED.iter().all(|word| named.over.iter().any(|m| m.text == *word)),
            "an axis numbered in the host's words",
        );
        walk.app.name_ticks(false);
        let figure = &mut walk.app.view.figure;
        figure.set_bool("legend", true).unwrap();
        figure.set_text("pointDrawing", "markers").unwrap();
        figure.set_view(-0.2, 0.2, -0.2, 0.2).unwrap();
        let close = walk.frame(vec![]);
        let chosen: Vec<i64> = close.lines[1].marker_elements.iter().take(3).copied().collect();
        let figure = &mut walk.app.view.figure;
        figure.set_selection(1, &chosen).unwrap();
        figure.set_text("selectionStyle", "mark").unwrap();
        let squared = walk.frame(vec![]);
        walk.check(
            (1..=chosen.len()).contains(&data_marks(&squared, MarkKind::Box)),
            "a selection shown as squares round its points",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_text("selectionStyle", "dim").unwrap();
        figure.clear_selection().unwrap();
        figure.set_number("focusLine", 1.0).unwrap();
        figure.set_number("focusElement", chosen[0] as f64).unwrap();
        let ringed = walk.frame(vec![]);
        walk.check(data_marks(&ringed, MarkKind::Circle) == 1, "a focus ringed over everything");
        let figure = &mut walk.app.view.figure;
        figure.set_number("focusLine", -1.0).unwrap();
        figure.set_line_bool(4, "emphasised", true).unwrap();
        let emphasised = walk.frame(vec![]);
        walk.check(
            emphasised.lines.last().is_some_and(|line| line.line == 4),
            "an emphasised line drawn over the rest",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_line_bool(4, "emphasised", false).unwrap();
        figure.set_line_text(1, "marker", "cross").unwrap();
        figure.set_line_bool(0, "markerFilled", false).unwrap();
        let shaped = walk.frame(vec![]);
        walk.check(
            shaped.lines[1].marker_shape == MarkerShape::Cross
                && !shaped.lines[0].marker_filled
                && shaped.over.iter().filter(|m| m.kind == MarkKind::Marker).count() == 2,
            "crosses and hollow circles, each swatch its marker",
        );
        let figure = &mut walk.app.view.figure;
        figure.set_line_text(1, "marker", "circle").unwrap();
        figure.set_line_bool(0, "markerFilled", true).unwrap();
        walk.app.label_points(true);
        let labelled = walk.frame(vec![]);
        walk.check(data_marks(&labelled, MarkKind::Text) > 10, "points labelled with their ids");
        walk.app.label_points(false);
        walk.app.view.figure.set_text("pointDrawing", "adaptive").unwrap();

        // The kinds of line beside a line: lines on the colour axis, then a
        // contour, a histogram, a band and a map, each in the view.
        walk.app.colour_lines_by_value(true);
        let coloured = walk.frame(vec![]);
        walk.check(coloured.colour_axis.is_some(), "lines on the colour axis, its bar beside them");
        walk.app.colour_lines_by_value(false);
        let before_kinds = walk.frame(vec![]);
        for which in 0..4 {
            walk.app.add_kind(which);
        }
        let placed = walk.frame(vec![]);
        let kind_of = |kind: LineKind| placed.lines.iter().find(|line| line.kind == kind);
        walk.check(
            kind_of(LineKind::Path).is_some_and(|l| !l.runs.is_empty()),
            "a contour drawn in the order given",
        );
        walk.check(
            kind_of(LineKind::Bins)
                .is_some_and(|l| !l.area.is_empty() && !l.rings.is_empty() && !l.runs.is_empty()),
            "a histogram filled under its outline",
        );
        walk.check(
            kind_of(LineKind::Band).is_some_and(|l| !l.area.is_empty() && l.runs.is_empty()),
            "a band filled between its curves",
        );
        walk.app.add_kind(4);
        let enveloped = walk.frame(vec![]);
        walk.check(
            enveloped.lines.len() == placed.lines.len() + 6
                && enveloped.lines.last().is_some_and(|l| {
                    l.kind == LineKind::Band && !l.area.is_empty() && !l.runs.is_empty()
                }),
            "an envelope of the lines, their mean through it",
        );
        walk.check(
            kind_of(LineKind::Grid).is_some_and(|l| l.image.is_some())
                && placed.colour_axis.is_some(),
            "a map as an image of tiles, on the colour axis",
        );
        let map_pixels = |walk: &mut Walk| -> Vec<u8> {
            let scene = walk.frame(vec![]);
            scene
                .lines
                .iter()
                .find(|line| line.kind == LineKind::Grid)
                .and_then(|line| line.image.as_ref())
                .map(|image| image.rgba.clone())
                .unwrap_or_default()
        };
        let plain = map_pixels(&mut walk);
        walk.app.mask_map(1);
        let veiled = map_pixels(&mut walk);
        walk.app.mask_map(2);
        let hatched = map_pixels(&mut walk);
        walk.check(
            !plain.is_empty() && veiled != plain && hatched != plain && hatched != veiled,
            "the map veiled where it extrapolates, or hatched",
        );
        walk.app.mask_map(0);
        let along = walk.frame(vec![]).view;
        walk.app.finer_map();
        let finer = walk.frame(vec![]);
        let map = walk.app.map().unwrap_or(-1);
        walk.check(
            walk.app.view.figure.line_length(map) == 160 * 120 && finer.view[..2] == along[..2],
            "a finer map in its place, in the same view",
        );
        walk.app.remove_kinds();
        let removed = walk.frame(vec![]);
        walk.check(removed.lines.len() == before_kinds.lines.len(), "...and the kinds gone again");
        walk.app.view.figure.reset_view().unwrap();

        // The picture as a file: a document of the size it was laid out at,
        // a stroke a run, an image a dense scatter, and the frame's text.
        let svg = walk.app.svg_picture(800.0, 500.0).unwrap_or_default();
        let picture = SceneRequest {
            picture: Some((800.0, 500.0)),
            pixel_ratio: 1.0,
            ..SceneRequest::default()
        };
        let drawn = walk.app.view.figure.scene_for(&picture).unwrap_or_default();
        let runs = drawn.lines.iter().flat_map(|l| &l.runs).filter(|r| r.len() >= 2).count();
        let images = drawn.lines.iter().filter(|l| l.image.is_some()).count();
        walk.check(
            svg.starts_with("<?xml")
                && svg.ends_with("</svg>\n")
                && svg.contains(" width=\"800\" height=\"500\""),
            "the picture as SVG, a document of its size",
        );
        walk.check(
            svg.matches("<polyline").count() == runs
                && svg.matches("<image").count() == images
                && runs + images > 0
                && svg.matches("<text").count() > 5,
            "...a stroke a run, an image a dense scatter, and the frame's text",
        );

        println!("{}", if walk.failed == 0 { "all checks passed" } else { "checks failed" });
        walk.failed
    }
}

fn main() -> eframe::Result {
    if std::env::args().any(|a| a == "--self-test") {
        std::process::exit(i32::from(self_test::run() != 0));
    }
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1400.0, 820.0])
            .with_title("plotcore — egui"),
        ..Default::default()
    };
    eframe::run_native("plotcore — egui", options, Box::new(|_| Ok(Box::new(DemoApp::new()))))
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_example_walks_every_feature() {
        assert_eq!(super::self_test::run(), 0);
    }
}
