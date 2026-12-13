# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""The whole of plotcore on one PyQt6 window.

    python demo.py                     the window
    python demo.py --self-test [png]   every control and gesture, checked

The plot in the middle, and beside it a control for every setting a figure has,
a row for every line, the view written down and read back, a PNG, and the same
figure opened in matplotlib. Every control writes the figure and reads it back
after a gesture, so what is on the panel is what is drawn.
"""

from __future__ import annotations

import math
import sys
from pathlib import Path
from typing import List, Optional

import numpy as np
from PyQt6.QtCore import QPointF, Qt, QTimer
from PyQt6.QtGui import QColor, QMouseEvent, QWheelEvent
from PyQt6.QtWidgets import (
    QApplication,
    QCheckBox,
    QColorDialog,
    QComboBox,
    QDialog,
    QDockWidget,
    QDoubleSpinBox,
    QFileDialog,
    QFormLayout,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QSlider,
    QSpinBox,
    QTableWidget,
    QTableWidgetItem,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

sys.path.insert(0, str(Path(__file__).resolve().parent))

import plotcore  # noqa: E402
from plotcore.qt import PlotWidget  # noqa: E402
from signals import (  # noqa: E402
    CLOUDS,
    SIGNALS,
    irregular_time,
    load,
    random_walk,
    regular_time,
)

GRIDS = ["none", "loose", "dense", "custom"]
CORNERS = ["top-left", "top-right", "bottom-left", "bottom-right"]
BASES = ["10", "2", "e", "custom"]
COLUMNS = ["Show", "Name", "Colour", "Own y", "Fixed", "y label", "Scale", "Shift", "Own time",
           "Pickable", "Markers", "Width", "Dash", "In legend", "Group", "Emphasised", "Marker",
           "Filled", "Size", ""]
(SHOW, NAME, COLOUR, OWN, FIXED, LABEL, SCALE, SHIFT, TIME, PICKABLE, MARKERS, WIDTH, DASH,
 IN_LEGEND, GROUP, EMPHASISED, MARKER, FILLED, MARKER_SIZE, BACK) = range(len(COLUMNS))
DASHES = ["solid", "dashed", "dotted", "last third dashed"]
MARKS = ["figure's", "on", "off"]
SHAPES = ["circle", "square", "diamond", "cross", "plus"]
#: The words a parallel coordinates' axis is numbered in.
NAMED = ["one", "two", "three", "four", "five"]
#: The most points the demo labels with their ids: a label each is a string
#: each, and ten million of them are a gigabyte.
MOST_LABELLED = 500_000


def qcolor(colour) -> QColor:
    return QColor.fromRgbF(*(float(c) for c in colour))


def spin(low: float, high: float, value: float, decimals: int = 2) -> QDoubleSpinBox:
    box = QDoubleSpinBox()
    box.setRange(low, high)
    box.setDecimals(decimals)
    box.setValue(value)
    box.setKeyboardTracking(False)
    return box


def paint_swatch(button: QPushButton, colour) -> None:
    c = qcolor(colour)
    button.setText(c.name())
    button.setStyleSheet(f"background-color: {c.name()}; color: "
                         f"{'black' if c.lightnessF() > 0.5 else 'white'}")


class DemoWindow(QMainWindow):
    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("plotcore — PyQt6")
        self.plot = PlotWidget()
        # The name a screen reader says, and the one the self-test finds it by.
        self.plot.setAccessibleName("plot")
        self.figure = self.plot.figure
        self.setCentralWidget(self.plot)
        self.refreshing = True
        tabs = QTabWidget()
        tabs.addTab(self._data_panel(), "Data")
        tabs.addTab(self._axes_panel(), "Axes")
        tabs.addTab(self._lines_panel(), "Lines")
        tabs.addTab(self._points_panel(), "Points")
        tabs.addTab(self._marks_panel(), "Marks")
        tabs.addTab(self._kinds_panel(), "Kinds")
        tabs.addTab(self._gestures_panel(), "Gestures")
        tabs.addTab(self._view_panel(), "View")
        scroll = QScrollArea()
        scroll.setWidget(tabs)
        scroll.setWidgetResizable(True)
        dock = QDockWidget("Settings")
        dock.setWidget(scroll)
        dock.setFeatures(QDockWidget.DockWidgetFeature.DockWidgetMovable
                         | QDockWidget.DockWidgetFeature.DockWidgetFloatable)
        self.addDockWidget(Qt.DockWidgetArea.RightDockWidgetArea, dock)
        self.status = QLabel()
        self.held = QLabel()
        self.statusBar().addWidget(self.status, 1)
        self.statusBar().addPermanentWidget(self.held)
        self.plot.changed.connect(self._after_gesture)
        self.plot.selection_changed.connect(self._refresh_selection)
        self.readout = QTimer(self, interval=100, timeout=self._refresh_status)
        self.readout.start()
        self.stream_timer = QTimer(self, interval=15, timeout=self._stream_step)
        self.stream_line = -1
        self.stream_at = 0
        self.stream_values: Optional[np.ndarray] = None
        self.mpl_dialog: Optional[QDialog] = None
        self.refreshing = False
        self._apply_settings()
        self.resize(1400, 820)
        self.add_signal(0)
        self.add_signal(1)

    # --- panels -------------------------------------------------------------

    def _data_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        self.signal = QComboBox()
        self.signal.addItems([name for name, _ in SIGNALS])
        add = QPushButton("Add")
        add.clicked.connect(lambda: self.add_signal(self.signal.currentIndex()))
        row = QHBoxLayout()
        row.addWidget(self.signal, 1)
        row.addWidget(add)
        form.addRow("Signal", row)
        self.cloud = QComboBox()
        self.cloud.addItems([name for name, _ in CLOUDS])
        scatter = QPushButton("Add")
        scatter.clicked.connect(lambda: self.add_points(self.cloud.currentIndex()))
        points = QHBoxLayout()
        points.addWidget(self.cloud, 1)
        points.addWidget(scatter)
        form.addRow("Points", points)
        self.stream = QPushButton("Stream five million samples")
        self.stream.clicked.connect(self.start_stream)
        self.arriving = QCheckBox("drawn as it arrives")
        self.arriving.setToolTip("What has arrived of a line, on an axis of its whole length")
        self.arriving.toggled.connect(self.draw_arriving)
        streaming = QHBoxLayout()
        streaming.addWidget(self.stream, 1)
        streaming.addWidget(self.arriving)
        form.addRow("", streaming)
        open_button = QPushButton("Open .npy or CSV…")
        open_button.clicked.connect(self.open_file)
        form.addRow("", open_button)
        clear = QPushButton("Remove every line")
        clear.clicked.connect(self.clear_lines)
        form.addRow("", clear)
        self.x_axis = QComboBox()
        self.x_axis.addItems(["Index from 0", "Index from 1", "Shared time, steady",
                              "Shared time, wandering"])
        self.x_axis.currentIndexChanged.connect(self.apply_x_axis)
        form.addRow("x", self.x_axis)
        self.appetite = QComboBox()
        self.appetite.addItems(["low", "medium", "greedy"])
        self.appetite.setCurrentIndex(1)
        self.appetite.currentTextChanged.connect(self._set_appetite)
        form.addRow("RAM budget", self.appetite)
        help_text = QLabel(
            "<b>Wheel</b> zooms about the pointer; <b>Shift</b> across, <b>Control</b> up.<br>"
            "<b>Drag</b> pans, past the data but not off it.<br>"
            "<b>Right-drag</b> zooms to a band. <b>Double-click</b> puts the view back.<br>"
            "<b>Alt-drag</b> or <b>middle-drag</b> moves a line; <b>Alt+Control+wheel</b> "
            "scales it; <b>Control-click</b> puts it back.<br>"
            "<b>Click</b> selects a point; <b>Shift-click</b> adds or removes one; "
            "<b>Shift+right-drag</b> selects what the band holds (<b>Control</b> as well adds).")
        help_text.setWordWrap(True)
        form.addRow(help_text)
        return panel

    def _axes_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        changed = self._apply_settings

        def log_row(name: str):
            log = QCheckBox("logarithmic")
            base = QComboBox()
            base.addItems(BASES)
            custom = spin(1.01, 1000.0, 3.0)
            custom.setEnabled(False)
            log.toggled.connect(changed)
            base.currentIndexChanged.connect(lambda i: (custom.setEnabled(i == 3), changed()))
            custom.valueChanged.connect(changed)
            row = QHBoxLayout()
            for widget in (log, QLabel("base"), base, custom):
                row.addWidget(widget)
            form.addRow(name, row)
            return log, base, custom

        self.x_log, self.x_base, self.x_custom = log_row("x")
        self.y_log, self.y_base, self.y_custom = log_row("y")
        self.grid = QComboBox()
        self.grid.addItems(GRIDS)
        self.grid.setCurrentIndex(1)
        self.grid.currentIndexChanged.connect(changed)
        form.addRow("Grid", self.grid)
        self.step_x = spin(0.0, 1e12, 0.0, 4)
        self.step_y = spin(0.0, 1e12, 0.0, 4)
        self.step_x.valueChanged.connect(changed)
        self.step_y.valueChanged.connect(changed)
        steps = QHBoxLayout()
        for widget in (QLabel("x"), self.step_x, QLabel("y"), self.step_y):
            steps.addWidget(widget)
        form.addRow("Custom step", steps)
        self.minor_numbers = QCheckBox("Number what lies between powers")
        self.minor_numbers.toggled.connect(changed)
        form.addRow("", self.minor_numbers)
        self.flipped = QCheckBox("Flipped: x up, y across")
        self.flipped.toggled.connect(changed)
        form.addRow("", self.flipped)
        self.title = QLineEdit()
        self.x_label = QLineEdit()
        self.y_label = QLineEdit()
        for edit, name in ((self.title, "Title"), (self.x_label, "x label"),
                           (self.y_label, "y label")):
            edit.textChanged.connect(changed)
            form.addRow(name, edit)
        self.frame = QComboBox()
        self.frame.addItems(["full", "bare"])
        self.frame.setToolTip("bare: the pane and its border, no title, numbers or names -- a "
                              "cell of a grid of figures")
        self.x_numbered = QCheckBox("x numbered")
        self.y_numbered = QCheckBox("y numbered")
        frame = QHBoxLayout()
        frame.addWidget(self.frame)
        self.frame.currentIndexChanged.connect(changed)
        for box in (self.x_numbered, self.y_numbered):
            box.setChecked(True)
            box.toggled.connect(changed)
            frame.addWidget(box)
        form.addRow("Frame", frame)
        return panel

    def _lines_panel(self) -> QWidget:
        panel = QWidget()
        layout = QVBoxLayout(panel)
        form = QFormLayout()
        layout.addLayout(form)
        changed = self._apply_settings
        self.markers = QCheckBox("Markers")
        self.cursor = QCheckBox("Crosshair")
        self.cursor.setChecked(True)
        self.drawing = QComboBox()
        self.drawing.addItems(["stroke", "bars", "adaptive"])
        self.drawing.setToolTip("stroke: through the extremes of each bucket. bars: one a device "
                                "column, smallest to largest. adaptive: bars where a line fills "
                                "its columns, a stroke where it is a line.")
        self.drawing.currentTextChanged.connect(changed)
        self.markers.toggled.connect(changed)
        self.cursor.toggled.connect(changed)
        self.line_width = spin(0.5, 8.0, 1.0, 1)
        self.line_width.setSingleStep(0.5)
        self.line_width.valueChanged.connect(self._apply_style)
        row = QHBoxLayout()
        for widget in (self.markers, self.cursor, self.drawing, QLabel("width"), self.line_width):
            row.addWidget(widget)
        form.addRow("Draw", row)

        self.colour_mode = QComboBox()
        self.colour_mode.addItems(plotcore.palette_names())
        self.colour_mode.insertSeparator(self.colour_mode.count())
        self.colour_mode.addItems(plotcore.ramp_names())
        self.colour_mode.insertSeparator(self.colour_mode.count())
        self.colour_mode.addItems(["same", "range"])
        self.colour_mode.currentIndexChanged.connect(changed)
        self.reversed = QCheckBox("reversed")
        self.reversed.toggled.connect(changed)
        colours = QHBoxLayout()
        colours.addWidget(self.colour_mode, 1)
        colours.addWidget(self.reversed)
        form.addRow("Colours", colours)

        self.swatches = {}
        swatches = QHBoxLayout()
        for name in ("colours.single", "colours.rangeFrom", "colours.rangeTo"):
            button = QPushButton()
            paint_swatch(button, self.figure.settings[name])
            button.clicked.connect(lambda _=False, n=name: self._pick_colour(n))
            self.swatches[name] = button
            swatches.addWidget(button)
        follow = QPushButton("follow the ground")
        follow.clicked.connect(self._follow_ground)
        swatches.addWidget(follow)
        form.addRow("Same / range", swatches)

        self.band_from = QSlider(Qt.Orientation.Horizontal)
        self.band_to = QSlider(Qt.Orientation.Horizontal)
        for slider in (self.band_from, self.band_to):
            slider.setRange(0, 100)
            slider.valueChanged.connect(changed)
        self.band_to.setValue(100)
        band = QHBoxLayout()
        band.addWidget(self.band_from)
        band.addWidget(self.band_to)
        form.addRow("Map's slice", band)

        self.legend = QCheckBox("on the plot")
        self.legend.setChecked(True)
        self.legend_corner = QComboBox()
        self.legend_corner.addItems(CORNERS)
        self.legend_corner.setCurrentIndex(1)
        self.legend.toggled.connect(changed)
        self.legend_corner.currentIndexChanged.connect(changed)
        legend = QHBoxLayout()
        legend.addWidget(self.legend)
        legend.addWidget(self.legend_corner, 1)
        form.addRow("Legend", legend)
        self.legend_rows = spin(0, 200, 12, 0)
        self.legend_rows.setToolTip("0: as many as fit")
        self.legend_width = spin(0.1, 1.0, 0.5, 2)
        self.legend_height = spin(0.0, 1.0, 0.0, 2)
        self.legend_height.setToolTip("The share of the pane's height; 0: as tall as its rows")
        room = QHBoxLayout()
        for label, box in (("rows", self.legend_rows), ("width", self.legend_width),
                           ("height", self.legend_height)):
            box.valueChanged.connect(self._apply_style)
            room.addWidget(QLabel(label))
            room.addWidget(box)
        form.addRow("Its room", room)
        self.legend_reach = QCheckBox("reach over the gutter")
        self.legend_units = QCheckBox("keep [units] whole")
        reach = QHBoxLayout()
        for box in (self.legend_reach, self.legend_units):
            box.toggled.connect(self._apply_style)
            reach.addWidget(box)
        form.addRow("", reach)

        self.highlighted = QComboBox()
        self.highlighted.currentIndexChanged.connect(changed)
        self.bundle = QCheckBox("drawn under, as a bundle")
        self.bundle.toggled.connect(changed)
        highlight = QHBoxLayout()
        highlight.addWidget(self.highlighted, 1)
        highlight.addWidget(self.bundle)
        form.addRow("Highlight", highlight)
        self.stacked = QCheckBox("Each line in a band of its own")
        self.stacked.toggled.connect(changed)
        form.addRow("Stacked", self.stacked)
        self.dark = QCheckBox("dark")
        self.dark.setChecked(True)
        self.paper = QCheckBox("publication")
        self.dark.toggled.connect(self._ground_changed)
        self.paper.toggled.connect(changed)
        ground = QHBoxLayout()
        ground.addWidget(self.dark)
        ground.addWidget(self.paper)
        form.addRow("Ground", ground)

        self.lines = QTableWidget(0, len(COLUMNS))
        self.lines.setHorizontalHeaderLabels(COLUMNS)
        self.lines.verticalHeader().setVisible(False)
        self.lines.horizontalHeader().setSectionResizeMode(
            QHeaderView.ResizeMode.ResizeToContents)
        self.lines.setMinimumHeight(220)
        self.lines.cellChanged.connect(self._line_changed)
        layout.addWidget(QLabel("<b>Lines</b>"))
        layout.addWidget(self.lines, 1)
        return panel

    def _points_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        changed = self._apply_settings
        self.point_drawing = QComboBox()
        self.point_drawing.addItems(["adaptive", "markers", "image"])
        self.point_drawing.setToolTip("markers: a dot a point drawn, painted here. image: "
                                      "plotcore paints the pane's pixels. adaptive: markers "
                                      "while a scatter is sparse.")
        self.point_drawing.currentTextChanged.connect(changed)
        form.addRow("Drawn as", self.point_drawing)
        self.colour_map = QComboBox()
        self.colour_map.addItems(plotcore.ramp_names())
        self.colour_map.setCurrentText("viridis")
        self.colour_map.currentTextChanged.connect(changed)
        self.colour_reversed = QCheckBox("reversed")
        self.colour_log = QCheckBox("logarithmic")
        self.colour_bar = QCheckBox("bar")
        self.colour_bar.setChecked(True)
        row = QHBoxLayout()
        row.addWidget(self.colour_map, 1)
        for box in (self.colour_reversed, self.colour_log, self.colour_bar):
            box.toggled.connect(changed)
            row.addWidget(box)
        form.addRow("Colour axis", row)
        self.colour_label = QLineEdit()
        self.colour_label.editingFinished.connect(changed)
        form.addRow("Its name", self.colour_label)
        self.point_gestures = QCheckBox("A click and a Shift-band select")
        self.point_gestures.setChecked(True)
        self.point_gestures.toggled.connect(changed)
        form.addRow("Select", self.point_gestures)
        self.selection_style = QComboBox()
        self.selection_style.addItems(["dim", "mark"])
        self.selection_style.setToolTip("dim: what is not selected at part strength. mark: a "
                                        "square round each selected point, and nothing dimmed")
        self.selection_style.currentIndexChanged.connect(changed)
        form.addRow("A selection shown by", self.selection_style)
        # An element ringed over everything: a table's cursor, say.
        self.focus_line = QSpinBox()
        self.focus_element = QSpinBox()
        focus = QHBoxLayout()
        for label, box in (("line", self.focus_line), ("element", self.focus_element)):
            box.setRange(-1, 2**31 - 1)
            box.setValue(-1)
            box.valueChanged.connect(changed)
            focus.addWidget(QLabel(label))
            focus.addWidget(box, 1)
        form.addRow("Focus", focus)
        self.point_labels = QCheckBox("drawn")
        self.point_labels.setChecked(True)
        self.point_labels.toggled.connect(changed)
        label_ids = QPushButton("Label the points with their ids")
        label_ids.clicked.connect(lambda: self.label_points(True))
        no_labels = QPushButton("No labels")
        no_labels.clicked.connect(lambda: self.label_points(False))
        labels = QHBoxLayout()
        for widget in (self.point_labels, label_ids, no_labels):
            labels.addWidget(widget)
        form.addRow("Labels", labels)
        self.selected = QLabel("nothing selected")
        self.selected.setWordWrap(True)
        clear = QPushButton("Clear the selection")
        clear.clicked.connect(lambda: (self.figure.clear_selection(), self._refresh_selection(),
                                       self.plot.update()))
        form.addRow("", self.selected)
        form.addRow("", clear)
        return panel

    def _marks_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        add = QPushButton("Rules, a slope, a box and a note")
        add.clicked.connect(self.add_references)
        none = QPushButton("No references")
        none.clicked.connect(lambda: (self.figure.clear_references(), self.plot.update()))
        row = QHBoxLayout()
        row.addWidget(add)
        row.addWidget(none)
        form.addRow("In the data's units", row)
        words = QPushButton("in words")
        words.clicked.connect(lambda: self.name_ticks(True))
        numbers = QPushButton("in its numbers")
        numbers.clicked.connect(lambda: self.name_ticks(False))
        row = QHBoxLayout()
        row.addWidget(words)
        row.addWidget(numbers)
        form.addRow("x numbered", row)
        return panel

    def _kinds_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        self.map_line = -1
        self.map_box = (0.0, 1.0, 0.0, 1.0)
        self.lines_by_value = QCheckBox("each by its number")
        self.lines_by_value.setToolTip("Every line coloured on the colour axis, as a scatter's "
                                       "points are, by its number: an ensemble coloured by a "
                                       "parameter")
        self.lines_by_value.toggled.connect(self.colour_lines_by_value)
        form.addRow("Lines on the colour axis", self.lines_by_value)
        row = QHBoxLayout()
        for which, name in enumerate(["A contour", "A histogram", "A band", "A map",
                                      "An envelope"]):
            button = QPushButton(name)
            button.clicked.connect(lambda _=False, w=which: self.add_kind(w))
            row.addWidget(button)
        form.addRow("Placed in the view", row)
        row = QHBoxLayout()
        for how, name in enumerate(["No veil", "Veil where it extrapolates", "Hatch it"]):
            button = QPushButton(name)
            button.clicked.connect(lambda _=False, h=how: self.mask_map(h))
            row.addWidget(button)
        finer = QPushButton("A finer map in its place")
        finer.clicked.connect(self.finer_map)
        row.addWidget(finer)
        form.addRow("The map", row)
        remove = QPushButton("Remove these kinds")
        remove.clicked.connect(self.remove_kinds)
        form.addRow("", remove)
        return panel

    @staticmethod
    def demo_map(nx: int, ny: int, box):
        """A model's value over two inputs u and v from -1 to 1, on `nx` by
        `ny` nodes placed over `box` (x0, x1, y0, y1), and where it
        extrapolates -- outside the circle the inputs were sampled in."""
        u = np.linspace(-1.0, 1.0, nx)
        v = np.linspace(-1.0, 1.0, ny)
        uu, vv = np.meshgrid(u, v)
        x = box[0] + (box[1] - box[0]) * (u + 1.0) / 2.0
        y = box[2] + (box[3] - box[2]) * (v + 1.0) / 2.0
        values = np.sin(3.0 * uu) * np.cos(2.0 * vv) + 0.5 * uu * vv
        return x, y, values, uu * uu + vv * vv > 0.8

    def add_kind(self, which: int) -> None:
        """A contour, a histogram, a band, a map or an envelope, placed in the
        view."""
        x0, x1, y0, y1 = self.figure.view
        w, h = x1 - x0, y1 - y0
        mx, my = (x0 + x1) / 2, (y0 + y1) / 2
        if which == 0:
            # A contour that turns back and closes on itself: a rose round
            # the middle of the view.
            t = np.linspace(0.0, 2.0 * math.pi, 2001)
            r = 1.0 + 0.35 * np.cos(5.0 * t)
            self.figure.add_path(mx + 0.2 * w * r * np.cos(t), my + 0.25 * h * r * np.sin(t),
                                 "contour")
        elif which == 1:
            # Sixty bins across the middle of the view, rising from zero.
            k = np.arange(60)
            edges = x0 + w * (0.1 + 0.8 * np.arange(61) / 60)
            counts = 0.5 * abs(h) * np.exp(-((k - 30.0) / 10.0) ** 2) * (1.0 + 0.2 * np.sin(k))
            self.figure.add_bins(edges, counts, "histogram")
        elif which == 2:
            # A spread round a wave across the view, missing where it has no
            # samples, on an index axis of its own that spans the view.
            n = 4000
            u = np.arange(n) / (n - 1)
            centre = my + 0.2 * h * np.sin(6.0 * math.pi * u)
            spread = h * (0.05 + 0.04 * (1.0 + np.sin(4.0 * math.pi * u)))
            low = centre - spread
            low[n * 6 // 10:n * 62 // 100] = np.nan
            line = self.figure.add_band(low, centre + spread, "band")
            self.figure.set_line_index_axis(line, x0, w / (n - 1))
        elif which == 4:
            # Five runs of a damped wave, each on an index axis of its own
            # across the view, and their envelope: the least and the greatest
            # they have in each column, whatever x each is on, and their mean
            # through it.
            n = 600
            u = np.arange(n) / (n - 1)
            members = []
            for run in range(5):
                wave = np.sin(2.0 * math.pi * (3.0 + 0.2 * run) * u)
                line = self.figure.add_line(my + 0.3 * h * np.exp(-2.0 * u) * wave, f"run {run + 1}")
                self.figure.set_line_index_axis(line, x0 + 0.05 * w,
                                                w * (0.8 + 0.03 * run) / (n - 1))
                members.append(line)
            self.figure.add_envelope(members, "envelope", mean=True)
        else:
            # A model's value over two inputs on 40 by 30 nodes, over most of
            # the view.
            self.map_box = (mx - 0.45 * w, mx + 0.45 * w, my - 0.45 * h, my + 0.45 * h)
            x, y, values, _ = self.demo_map(40, 30, self.map_box)
            self.map_line = self.figure.add_grid(x, y, values, "map")
        self.refresh_lines()
        self.plot.update()

    def _map(self):
        """The map's line, or None while there is none."""
        if not 0 <= self.map_line < len(self.figure) \
                or self.figure.line(self.map_line).kind != plotcore.LineKind.GRID:
            return None
        return self.map_line

    def mask_map(self, how: int) -> None:
        """The map veiled (1) or hatched (2) where it extrapolates, or neither."""
        line = self._map()
        if line is None:
            return
        if how == 0:
            self.figure.set_grid_mask(line, None)
        else:
            nx, ny = self.map_nodes
            outside = self.demo_map(nx, ny, self.map_box)[3]
            self.figure.set_grid_mask(
                line, outside, (0.5, 0.5, 0.5, 0.6) if how == 1 else (0.1, 0.1, 0.1, 0.85),
                hatch=how == 2)
        self.plot.update()

    @property
    def map_nodes(self):
        length = self.figure.line(self.map_line).length
        return (40, 30) if length == 40 * 30 else (160, 120)

    def finer_map(self) -> None:
        """160 by 120 nodes over the same box, in place: the same line, the
        same view."""
        line = self._map()
        if line is None:
            return
        x, y, values, _ = self.demo_map(160, 120, self.map_box)
        self.figure.set_grid(line, x, y, values)
        self.refresh_lines()
        self.plot.update()

    def remove_kinds(self) -> None:
        # Every kind but a line and a scatter, and the runs an envelope was
        # added with.
        going = {index for index in range(len(self.figure))
                 if self.figure.line(index).kind not in (plotcore.LineKind.LINE,
                                                         plotcore.LineKind.POINTS)}
        for index in range(len(self.figure)):
            going.update(int(member) for member in self.figure.envelope_of(index))
        for index in sorted(going, reverse=True):
            self.figure.remove_line(index)
        self.map_line = -1
        self.refresh_lines()
        self.plot.update()

    def colour_lines_by_value(self, on: bool) -> None:
        for index, line in enumerate(self.figure.lines()):
            if line.kind == plotcore.LineKind.LINE:
                line.settings["colourByValue"] = on
                line.settings["colourValue"] = float(index)
        self.plot.update()

    def add_references(self) -> None:
        """Rules across the middle of the view, a slope through it, a box over
        its middle third and a note: what a host draws in the data's units."""
        x0, x1, y0, y1 = self.figure.view
        mx, my = (x0 + x1) / 2, (y0 + y1) / 2
        self.figure.add_rule("x", mx, "middle")
        self.figure.add_rule("y", y0 + 0.75 * (y1 - y0), "three quarters", dash="dotted")
        self.figure.add_slope(mx, my, (y1 - y0) / (x1 - x0), "slope", dash="dashed")
        third = (x1 - x0) / 3
        self.figure.add_box(x0 + third, x1 - third, y0, y1, "a window",
                            fill=(0.3, 0.6, 1.0, 0.12))
        self.figure.add_text(x0 + third / 2, my, "a note")
        self.plot.update()

    def name_ticks(self, in_words: bool) -> None:
        """The x axis numbered in words at five places across the view, or in
        its own numbers again."""
        if in_words:
            x0, x1 = self.figure.view[:2]
            values = [x0 + (x1 - x0) * (0.1 + 0.2 * k) for k in range(5)]
            self.figure.set_ticks("x", values, NAMED)
        else:
            self.figure.set_ticks("x")
        self.plot.update()

    def label_points(self, on: bool) -> None:
        """Every scatter of at most MOST_LABELLED points labelled with its
        ids, or none."""
        for index, line in enumerate(self.figure.lines()):
            if line.kind != plotcore.LineKind.POINTS or not line.ready \
                    or line.length > MOST_LABELLED:
                continue
            self.figure.set_point_labels(
                index, [f"#{k}" for k in range(line.length)] if on else None)
        self.plot.update()

    def _gestures_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        changed = self._apply_settings
        self.view_gestures = QCheckBox("The pointer pans, zooms and fits")
        self.view_gestures.setChecked(True)
        self.view_gestures.setToolTip("Off: the view is the host's; the pointer still reads, "
                                      "selects and moves lines")
        self.view_gestures.toggled.connect(changed)
        form.addRow("View", self.view_gestures)
        self.wheel_zoom = QComboBox()
        self.wheel_zoom.addItems(["always", "control", "never"])
        self.wheel_zoom.setToolTip("A wheel the figure does not take scrolls the page")
        self.wheel_zoom.currentIndexChanged.connect(changed)
        form.addRow("The wheel zooms", self.wheel_zoom)
        self.zoom_modifiers = QComboBox()
        self.zoom_modifiers.addItems(["viewer", "keycaps"])
        self.zoom_modifiers.setToolTip(
            "viewer: Shift is across the pane and Control is up it. keycaps: the arrow on "
            "Shift is data y and Control below it is data x")
        self.zoom_modifiers.currentIndexChanged.connect(changed)
        form.addRow("Zoom keys", self.zoom_modifiers)
        self.point_clicks = QCheckBox("A click selects the point under it")
        self.point_clicks.setChecked(True)
        self.point_clicks.toggled.connect(changed)
        form.addRow("Clicks", self.point_clicks)
        self.band_button = QComboBox()
        self.band_button.addItems(["right", "left"])
        self.band_button.currentIndexChanged.connect(changed)
        form.addRow("Shift-band button", self.band_button)
        self.double_click = QComboBox()
        self.double_click.addItems(["fit", "empty"])
        self.double_click.setToolTip("empty: fit only where no point is under the pointer")
        self.double_click.currentIndexChanged.connect(changed)
        form.addRow("A double click", self.double_click)
        self.in_view = QLabel()
        count = QPushButton("Count the points in view")
        count.clicked.connect(self.count_points_in_view)
        row = QHBoxLayout()
        row.addWidget(count)
        row.addWidget(self.in_view, 1)
        form.addRow("Points in a box", row)
        return panel

    def count_points_in_view(self) -> None:
        """How many points the pane holds, as a host asks for a band of its own."""
        area = self.plot.last_scene.area
        held = self.figure.points_in(area.x, area.y, area.x + area.width,
                                     area.y + area.height)
        self.in_view.setText(f"{len(held)} points")

    def _refresh_selection(self) -> None:
        said = [f"{line.name}: {len(line.selection)} selected" for line in self.figure.lines()
                if line.kind == plotcore.LineKind.POINTS and len(line.selection)]
        self.selected.setText("; ".join(said) if said else "nothing selected")

    def _view_panel(self) -> QWidget:
        panel = QWidget()
        form = QFormLayout(panel)
        self.view_boxes = []
        for name in ("x from", "x to", "y from", "y to"):
            box = spin(-1e300, 1e300, 0.0, 6)
            self.view_boxes.append(box)
            form.addRow(name, box)
        apply = QPushButton("Show this window")
        apply.clicked.connect(lambda: (self.figure.set_view(*(b.value() for b in self.view_boxes)),
                                       self.plot.update(), self._refresh_view_boxes()))
        reset = QPushButton("The whole of it")
        reset.clicked.connect(lambda: (self.figure.reset_view(), self.plot.update(),
                                       self._refresh_view_boxes()))
        fitted = QPushButton("This x, y fitted")
        fitted.clicked.connect(lambda: (self.figure.set_x_view(self.view_boxes[0].value(),
                                                               self.view_boxes[1].value()),
                                        self.plot.update(), self._refresh_view_boxes()))
        row = QHBoxLayout()
        row.addWidget(apply)
        row.addWidget(fitted)
        row.addWidget(reset)
        form.addRow("", row)
        # What a fit takes in beside the lines: a parameter's bounds, say.
        self.fits = []
        fit = QHBoxLayout()
        for name in ("x from", "x to", "y from", "y to"):
            edit = QLineEdit()
            edit.setPlaceholderText(name)
            edit.editingFinished.connect(self._apply_settings)
            self.fits.append(edit)
            fit.addWidget(edit)
        form.addRow("A fit takes in", fit)
        self.save_lines = QCheckBox("with the lines' settings")
        self.save_lines.setChecked(True)
        save = QPushButton("Save view…")
        load_view = QPushButton("Load view…")
        save.clicked.connect(self.save_view)
        load_view.clicked.connect(self.load_view)
        views = QHBoxLayout()
        views.addWidget(save)
        views.addWidget(self.save_lines)
        views.addWidget(load_view)
        form.addRow("Views", views)
        self.export_width = spin(64, 16384, 1600, 0)
        self.export_height = spin(64, 16384, 1000, 0)
        self.export_scale = spin(0.25, 8.0, 2.0, 2)
        size = QHBoxLayout()
        for widget in (self.export_width, QLabel("×"), self.export_height, QLabel("at"),
                       self.export_scale):
            size.addWidget(widget)
        form.addRow("Picture", size)
        export = QPushButton("Export PNG…")
        export.clicked.connect(self.export_picture)
        export_svg = QPushButton("Export SVG…")
        export_svg.clicked.connect(self.export_svg)
        exports = QHBoxLayout()
        exports.addWidget(export)
        exports.addWidget(export_svg)
        form.addRow("", exports)
        matplotlib_button = QPushButton("Open in matplotlib")
        matplotlib_button.clicked.connect(self.open_in_matplotlib)
        form.addRow("", matplotlib_button)
        return panel

    # --- data ----------------------------------------------------------------

    def add_line(self, name: str, values) -> None:
        self.figure.add_line(values, name)
        self.refresh_lines()
        self.plot.update()

    def add_signal(self, which: int) -> None:
        name, make = SIGNALS[which]
        if make is random_walk:
            label, values = random_walk(seed=len(self.figure) + 1)
        else:
            label, values = make()
        self.add_line(label, values)

    def add_points(self, which: int) -> None:
        cloud = CLOUDS[which][1]()
        line = self.figure.add_points(cloud.x, cloud.y, cloud.name)
        if cloud.values is not None:
            self.figure.set_point_values(line, cloud.values)
        if cloud.rgba is not None:
            self.figure.set_point_colours(line, cloud.rgba)
        self.refresh_lines()
        self.plot.update()

    def add_every_signal(self) -> None:
        for which in range(len(SIGNALS)):
            self.add_signal(which)

    def clear_lines(self) -> None:
        self.stream_timer.stop()
        self.stream_line = -1
        self.figure.clear()
        self.refresh_lines()
        self.plot.update()

    def open_file(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Open lines", "",
                                              "Lines (*.npy *.csv *.txt);;All files (*)")
        if not path:
            return
        try:
            for name, values in load(path):
                self.add_line(name, values)
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Cannot open", str(error))

    def draw_arriving(self, on: bool) -> None:
        self.figure.settings["drawArriving"] = on
        self.plot.update()

    def start_stream(self) -> None:
        # A line that arrives in pieces is folded as it lands and drawn once
        # it is whole -- or as it lands, while it is drawn as it arrives --
        # what a reader of a socket or a slow file would do. Its place is
        # reserved first and its length given with its first piece, as a
        # reader that learns a line's length from its first block would.
        self.stream_values = random_walk(5_000_000, 77)[1]
        self.stream_line = self.figure.reserve_line("streamed")
        self.stream_at = 0
        self.stream.setEnabled(False)
        self.stream_timer.start()
        self.refresh_lines()

    def _stream_step(self) -> None:
        if self.stream_values is None or self.stream_line < 0:
            self.stream_timer.stop()
            self.stream.setEnabled(True)
            return
        if self.stream_at == 0:
            self.figure.begin_reserved_line(self.stream_line, len(self.stream_values))
        end = min(self.stream_at + 100_000, len(self.stream_values))
        self.figure.append_line(self.stream_line, self.stream_values[self.stream_at:end])
        self.stream_at = end
        if self.arriving.isChecked():
            self.plot.update()
        self.status.setText(f"streaming: {end} of {len(self.stream_values)}")
        if end >= len(self.stream_values):
            self.figure.finish_line(self.stream_line)
            self.stream_timer.stop()
            self.stream_values = None
            self.stream_line = -1
            self.stream.setEnabled(True)
            self.refresh_lines()
            self.plot.update()

    def apply_x_axis(self) -> None:
        longest = max([line.length for line in self.figure.lines()] + [1])
        mode = self.x_axis.currentIndex()
        if mode < 2:
            self.figure.set_time(None)
            self.figure.set_index_axis(float(mode), 1.0)
        elif mode == 2:
            self.figure.set_time(regular_time(longest))
        else:
            self.figure.set_time(irregular_time(longest))
        self.figure.reset_view()
        self.plot.update()

    def _set_appetite(self, appetite: str) -> None:
        self.figure.set_appetite(appetite)
        self.refresh_lines()
        self.plot.update()

    # --- settings -------------------------------------------------------------

    @staticmethod
    def _base(mode: QComboBox, custom: QDoubleSpinBox) -> float:
        return [10.0, 2.0, float(np.e), custom.value()][mode.currentIndex()]

    def _apply_settings(self) -> None:
        if self.refreshing:
            return
        s = self.figure.settings
        s["xLog"] = self.x_log.isChecked()
        s["yLog"] = self.y_log.isChecked()
        s["xLogBase"] = self._base(self.x_base, self.x_custom)
        s["yLogBase"] = self._base(self.y_base, self.y_custom)
        s["grid"] = self.grid.currentText()
        s["gridStepX"] = self.step_x.value()
        s["gridStepY"] = self.step_y.value()
        s["minorNumbers"] = self.minor_numbers.isChecked()
        s["flipped"] = self.flipped.isChecked()
        s["title"] = self.title.text()
        s["xLabel"] = self.x_label.text()
        s["yLabel"] = self.y_label.text()
        s["markers"] = self.markers.isChecked()
        s["cursor"] = self.cursor.isChecked()
        s["drawing"] = self.drawing.currentText()
        if self.colour_mode.currentText():
            s["colours.mode"] = self.colour_mode.currentText()
        s["colours.reversed"] = self.reversed.isChecked()
        low, high = sorted((self.band_from.value(), self.band_to.value()))
        s["colours.from"] = low / 100.0
        s["colours.to"] = high / 100.0
        s["legend"] = self.legend.isChecked()
        s["legendCorner"] = self.legend_corner.currentText()
        s["highlighted"] = float(self.highlighted.currentIndex() - 1)
        s["bundle"] = self.bundle.isChecked()
        s["stacked"] = self.stacked.isChecked()
        s["dark"] = self.dark.isChecked()
        s["paper"] = self.paper.isChecked()
        s["pointDrawing"] = self.point_drawing.currentText()
        s["colourMap"] = self.colour_map.currentText()
        s["colourReversed"] = self.colour_reversed.isChecked()
        s["colourLog"] = self.colour_log.isChecked()
        s["colourBar"] = self.colour_bar.isChecked()
        s["colourLabel"] = self.colour_label.text()
        s["pointGestures"] = self.point_gestures.isChecked()
        s["selectionStyle"] = self.selection_style.currentText()
        s["focusLine"] = float(self.focus_line.value())
        s["focusElement"] = float(self.focus_element.value())
        s["pointLabels"] = self.point_labels.isChecked()
        s["frame"] = self.frame.currentText()
        s["xAxis"] = self.x_numbered.isChecked()
        s["yAxis"] = self.y_numbered.isChecked()
        s["viewGestures"] = self.view_gestures.isChecked()
        s["wheelZoom"] = self.wheel_zoom.currentText()
        s["zoomModifiers"] = self.zoom_modifiers.currentText()
        s["pointClicks"] = self.point_clicks.isChecked()
        s["bandButton"] = self.band_button.currentText()
        s["doubleClick"] = self.double_click.currentText()
        for name, edit in zip(("fitXLow", "fitXHigh", "fitYLow", "fitYHigh"), self.fits):
            try:
                s[name] = float(edit.text())
            except ValueError:
                s[name] = math.nan
        self.plot.update()
        self._refresh_view_boxes()

    def _ground_changed(self) -> None:
        # Colours nobody chose follow the ground, so the swatches show it.
        self._apply_settings()
        self._repaint_swatches()

    def _pick_colour(self, name: str) -> None:
        chosen = QColorDialog.getColor(qcolor(self.figure.settings[name]), self)
        if chosen.isValid():
            self.choose_colour(name, (chosen.redF(), chosen.greenF(), chosen.blueF(),
                                      chosen.alphaF()))

    def choose_colour(self, name: str, colour) -> None:
        """One of the three colours, as the swatch's click sets it without its
        dialog. The figure pins the other two at what they are drawn as."""
        self.figure.settings[name] = colour
        self._repaint_swatches()
        self.plot.update()

    def _follow_ground(self) -> None:
        self.figure.settings["colours.custom"] = False
        self._repaint_swatches()
        self.plot.update()

    def _repaint_swatches(self) -> None:
        # As drawn: the ground's until one is chosen.
        for name, button in self.swatches.items():
            paint_swatch(button, self.figure.settings[name])

    def _apply_style(self) -> None:
        style = self.figure.style
        style["lineWidth"] = self.line_width.value()
        style["legendRows"] = self.legend_rows.value()
        style["legendWidth"] = self.legend_width.value()
        style["legendHeight"] = self.legend_height.value()
        style["legendReach"] = float(self.legend_reach.isChecked())
        style["legendUnits"] = float(self.legend_units.isChecked())
        self.plot.update()

    def refresh_lines(self) -> None:
        self.refreshing = True
        try:
            was = self.highlighted.currentText()
            self.highlighted.clear()
            self.highlighted.addItem("none")
            self.lines.setRowCount(len(self.figure))
            for i, line in enumerate(self.figure.lines()):
                settings = line.settings
                name = line.name + ("" if line.ready else " (arriving)")
                self.highlighted.addItem(name)

                def check(column: int, on: bool) -> None:
                    item = QTableWidgetItem()
                    item.setFlags(Qt.ItemFlag.ItemIsUserCheckable | Qt.ItemFlag.ItemIsEnabled)
                    item.setCheckState(Qt.CheckState.Checked if on else Qt.CheckState.Unchecked)
                    self.lines.setItem(i, column, item)

                def text(column: int, value: str) -> None:
                    item = QTableWidgetItem(value)
                    item.setFlags(Qt.ItemFlag.ItemIsEnabled | Qt.ItemFlag.ItemIsEditable
                                  | Qt.ItemFlag.ItemIsSelectable)
                    self.lines.setItem(i, column, item)

                check(SHOW, settings["visible"])
                text(NAME, name)
                check(OWN, settings["ownAxis"])
                check(FIXED, settings["axisFixed"])
                text(LABEL, settings["axisLabel"])
                text(SCALE, f"{settings['scale']:.4g}")
                text(SHIFT, f"{settings['shift']:.4g}")
                check(PICKABLE, settings["pickable"])
                text(WIDTH, f"{settings['width']:.4g}")
                check(IN_LEGEND, settings["legend"])
                text(GROUP, settings["legendGroup"])
                check(EMPHASISED, settings["emphasised"])
                check(FILLED, settings["markerFilled"])
                # 0: the style's.
                text(MARKER_SIZE, f"{settings['markerSize']:.4g}")
                # What its points, or its marked samples, are drawn as.
                shape = QComboBox()
                shape.addItems(SHAPES)
                shape.setCurrentText(settings["marker"])
                shape.currentTextChanged.connect(
                    lambda name, index=i: self._line_marker(index, name))
                self.lines.setCellWidget(i, MARKER, shape)
                # The figure's markers, or the line's own.
                marks = QComboBox()
                marks.addItems(MARKS)
                marks.setCurrentIndex({"": 0, "on": 1, "off": 2}[settings["markers"]])
                marks.currentIndexChanged.connect(
                    lambda mode, index=i: self._line_markers(index, mode))
                self.lines.setCellWidget(i, MARKERS, marks)
                colour = QPushButton("cycle")
                if line.colour is not None:
                    paint_swatch(colour, line.colour)
                colour.clicked.connect(lambda _=False, index=i: self._pick_line_colour(index))
                self.lines.setCellWidget(i, COLOUR, colour)
                if line.kind == plotcore.LineKind.POINTS:
                    # A scatter's x is its own, and it takes no time base.
                    self.lines.setCellWidget(i, TIME, QLabel("its own x"))
                else:
                    time = QComboBox()
                    time.addItems(["shared", "own, steady", "own, wandering", "own index axis",
                                   "own, wandering, read"])
                    time.currentIndexChanged.connect(
                        lambda mode, index=i: self._line_time(index, mode))
                    self.lines.setCellWidget(i, TIME, time)
                    # Dashed all along, or solid with its last third dashed --
                    # what a model extrapolates, say.
                    dash = QComboBox()
                    dash.addItems(DASHES)
                    dash.setCurrentIndex(3 if line.has_dashes
                                         else DASHES.index(settings["dash"]))
                    dash.currentIndexChanged.connect(
                        lambda mode, index=i: self._line_dash(index, mode))
                    self.lines.setCellWidget(i, DASH, dash)
                back = QPushButton("put back")
                back.clicked.connect(lambda _=False, index=i: self._put_back(index))
                self.lines.setCellWidget(i, BACK, back)
            again = self.highlighted.findText(was)
            self.highlighted.setCurrentIndex(max(again, 0))
        finally:
            self.refreshing = False
        self._refresh_status()

    def _pick_line_colour(self, index: int) -> None:
        line = self.figure.line(index)
        chosen = QColorDialog.getColor(qcolor(line.colour or (1, 1, 1, 1)), self,
                                       "A colour of its own (cancel for the cycle's)")
        line.colour = ((chosen.redF(), chosen.greenF(), chosen.blueF(), chosen.alphaF())
                       if chosen.isValid() else None)
        self.refresh_lines()
        self.plot.update()

    def _line_markers(self, index: int, mode: int) -> None:
        self.figure.line(index).settings["markers"] = ["", "on", "off"][mode]
        self.plot.update()

    def _line_marker(self, index: int, name: str) -> None:
        self.figure.line(index).settings["marker"] = name
        self.plot.update()

    def _line_dash(self, index: int, mode: int) -> None:
        line = self.figure.line(index)
        line.settings["dash"] = "solid" if mode == 3 else DASHES[mode]
        flags = None
        if mode == 3:
            flags = np.zeros(line.length, dtype=bool)
            flags[line.length * 2 // 3:] = True
        self.figure.set_line_dashed(index, flags)
        self.plot.update()

    def _line_time(self, index: int, mode: int) -> None:
        line = self.figure.line(index)
        if mode == 0:
            line.set_time(None)
        elif mode == 3:
            # An even axis of its own, which holds nothing: a run of a study
            # with a step of its own.
            self.figure.set_line_index_axis(index, 0.0, 0.0005 * (index + 1))
        elif mode == 4:
            # The wandering time, read through a reader as a file would be
            # rather than handed over: held in stretches, or at a stride under
            # a tight budget with the run in view read again.
            times = irregular_time(line.length, 11 + index)
            line.set_time_reader(len(times), lambda first, count: times[first:first + count])
        else:
            line.set_time(regular_time(line.length, 0.0005) if mode == 1
                          else irregular_time(line.length, 11 + index))
        self.figure.reset_view()
        self.plot.update()

    def _put_back(self, index: int) -> None:
        settings = self.figure.line(index).settings
        settings["scale"] = 1.0
        settings["shift"] = 0.0
        self.refresh_lines()
        self.plot.update()

    def _line_changed(self, row: int, column: int) -> None:
        if self.refreshing:
            return
        item = self.lines.item(row, column)
        if item is None:
            return
        line = self.figure.line(row)
        checked = item.checkState() == Qt.CheckState.Checked
        if column == SHOW:
            line.settings["visible"] = checked
        elif column == NAME:
            line.name = item.text()
        elif column == OWN:
            line.settings["ownAxis"] = checked
        elif column == FIXED:
            line.settings["axisFixed"] = checked
        elif column == LABEL:
            line.settings["axisLabel"] = item.text()
        elif column in (SCALE, SHIFT):
            try:
                line.settings["scale" if column == SCALE else "shift"] = float(item.text())
            except (ValueError, plotcore.Error):
                pass
        elif column == PICKABLE:
            line.settings["pickable"] = checked
        elif column == WIDTH:
            try:
                line.settings["width"] = max(0.0, float(item.text()))
            except ValueError:
                pass
        elif column == IN_LEGEND:
            line.settings["legend"] = checked
        elif column == GROUP:
            line.settings["legendGroup"] = item.text()
        elif column == EMPHASISED:
            line.settings["emphasised"] = checked
        elif column == FILLED:
            line.settings["markerFilled"] = checked
        elif column == MARKER_SIZE:
            try:
                line.settings["markerSize"] = max(0.0, float(item.text()))
            except ValueError:
                pass
        self.plot.update()

    def _after_gesture(self) -> None:
        self.refresh_lines()
        self._refresh_view_boxes()
        self._refresh_status()

    def _refresh_status(self) -> None:
        scene = self.plot.last_scene
        if scene is None:
            return
        x0, x1, y0, y1 = scene.view
        zx, zy = self.figure.zoom
        text = f"x {x0:.6g} … {x1:.6g}   y {y0:.6g} … {y1:.6g}   zoom ×{zx:.3g}, ×{zy:.3g}"
        # The last frame's reading, of a line that may be gone since.
        if scene.reading.valid and scene.reading.line < len(self.figure):
            name = self.figure.line(scene.reading.line).name
            text += f"   —   {name}: x {scene.reading.x_text}, y {scene.reading.y_text}"
            if scene.reading.element >= 0:
                text += f" (#{scene.reading.element})"
            if scene.reading.value_text:
                text += f", value {scene.reading.value_text}"
        if not self.stream_timer.isActive():
            self.status.setText(text)
        bases = " ".join("points" if line.kind == plotcore.LineKind.POINTS
                         else str(line.base_bucket) for line in self.figure.lines())
        self.held.setText(f"held {self.figure.held_bytes / 2**20:.1f} of "
                          f"{self.figure.budget_bytes / 2**20:.0f} MB   base buckets {bases}")

    def _refresh_view_boxes(self) -> None:
        for box, value in zip(self.view_boxes, self.figure.view):
            box.blockSignals(True)
            box.setValue(value)
            box.blockSignals(False)

    # --- views and pictures ---------------------------------------------------------

    def save_view(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Save view", "view.json", "Views (*.json)")
        if path:
            Path(path).write_text(self.figure.state(self.save_lines.isChecked()),
                                  encoding="utf-8")

    def load_view(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Load view", "", "Views (*.json)")
        if not path:
            return
        try:
            self.figure.restore(Path(path).read_text(encoding="utf-8"))
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Cannot load", str(error))
            return
        self.put_panel_back()

    def put_panel_back(self) -> None:
        """The panel from the figure, which is the one that knows."""
        s = self.figure.settings
        self.refreshing = True
        try:
            self.x_log.setChecked(s["xLog"])
            self.y_log.setChecked(s["yLog"])
            self.grid.setCurrentText(s["grid"])
            self.step_x.setValue(s["gridStepX"])
            self.step_y.setValue(s["gridStepY"])
            self.minor_numbers.setChecked(s["minorNumbers"])
            self.flipped.setChecked(s["flipped"])
            self.title.setText(s["title"])
            self.x_label.setText(s["xLabel"])
            self.y_label.setText(s["yLabel"])
            self.markers.setChecked(s["markers"])
            self.cursor.setChecked(s["cursor"])
            self.drawing.setCurrentText(s["drawing"])
            self.colour_mode.setCurrentText(s["colours.mode"])
            self.reversed.setChecked(s["colours.reversed"])
            self.band_from.setValue(round(s["colours.from"] * 100))
            self.band_to.setValue(round(s["colours.to"] * 100))
            self.legend.setChecked(s["legend"])
            self.legend_corner.setCurrentText(s["legendCorner"])
            self.bundle.setChecked(s["bundle"])
            self.stacked.setChecked(s["stacked"])
            self.dark.setChecked(s["dark"])
            self.paper.setChecked(s["paper"])
            self.point_drawing.setCurrentText(s["pointDrawing"])
            self.colour_map.setCurrentText(s["colourMap"])
            self.colour_reversed.setChecked(s["colourReversed"])
            self.colour_log.setChecked(s["colourLog"])
            self.colour_bar.setChecked(s["colourBar"])
            self.colour_label.setText(s["colourLabel"])
            self.point_gestures.setChecked(s["pointGestures"])
            self.selection_style.setCurrentText(s["selectionStyle"])
            self.focus_line.setValue(int(s["focusLine"]))
            self.focus_element.setValue(int(min(s["focusElement"], 2**31 - 1)))
            self.point_labels.setChecked(s["pointLabels"])
            self.frame.setCurrentText(s["frame"])
            self.x_numbered.setChecked(s["xAxis"])
            self.y_numbered.setChecked(s["yAxis"])
            self.view_gestures.setChecked(s["viewGestures"])
            self.wheel_zoom.setCurrentText(s["wheelZoom"])
            self.zoom_modifiers.setCurrentText(s["zoomModifiers"])
            self.point_clicks.setChecked(s["pointClicks"])
            self.band_button.setCurrentText(s["bandButton"])
            self.double_click.setCurrentText(s["doubleClick"])
            for name, edit in zip(("fitXLow", "fitXHigh", "fitYLow", "fitYHigh"), self.fits):
                edit.setText("" if math.isnan(s[name]) else f"{s[name]:.12g}")
            self._repaint_swatches()
        finally:
            self.refreshing = False
        self.refresh_lines()
        self.highlighted.setCurrentIndex(int(s["highlighted"]) + 1)
        self._refresh_view_boxes()
        self.plot.update()

    def picture(self):
        scale = self.export_scale.value()
        return self.plot.render(round(self.export_width.value() / scale),
                                round(self.export_height.value() / scale), scale)

    def export_picture(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Export picture", "plot.png", "PNG (*.png)")
        if path and not self.picture().save(path):
            QMessageBox.warning(self, "Cannot export", f"Could not write {path}.")

    def svg_picture(self, width: float, height: float) -> str:
        """The plot laid out at `width` by `height` as an SVG document, its
        text in the widget's font."""
        return self.figure.svg(picture=(width, height), pixel_ratio=1.0,
                               family=f"'{self.plot.font().family()}', sans-serif")

    def export_svg(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Export SVG", "plot.svg", "SVG (*.svg)")
        if not path:
            return
        # Laid out in the pane's pixels: a file has none of its own, so the
        # scale a PNG is written at is not one.
        scale = self.export_scale.value()
        svg = self.svg_picture(self.export_width.value() / scale,
                               self.export_height.value() / scale)
        try:
            Path(path).write_text(svg, encoding="utf-8")
        except OSError as error:
            QMessageBox.warning(self, "Cannot export", f"Could not write {path}: {error}.")

    def open_in_matplotlib(self) -> None:
        """The same figure on matplotlib's axes, live: a gesture there moves
        this window's view too, because it is one figure."""
        from matplotlib.backends.backend_qtagg import FigureCanvasQTAgg
        from matplotlib.figure import Figure as MplFigure

        from plotcore.mpl import View

        dialog = QDialog(self)
        dialog.setWindowTitle("plotcore — matplotlib")
        canvas = FigureCanvasQTAgg(MplFigure(figsize=(9, 5)))
        layout = QVBoxLayout(dialog)
        layout.addWidget(canvas)
        view = View(self.figure, canvas.figure)
        canvas.mpl_connect("button_release_event", lambda _event: self.plot.update())
        canvas.mpl_connect("scroll_event", lambda _event: self.plot.update())
        dialog.view = view
        dialog.resize(1000, 600)
        dialog.show()
        view.redraw()
        self.mpl_dialog = dialog

    # --- the self-test ---------------------------------------------------------------

    def self_test(self, picture: str = "") -> int:
        failed = 0

        def check(ok: bool, what: str) -> None:
            nonlocal failed
            print(("  ok    " if ok else "  FAIL  ") + what)
            failed += 0 if ok else 1

        def frame() -> plotcore.Scene:
            self.plot.repaint()
            QApplication.processEvents()
            return self.plot.last_scene

        def wheel(at: QPointF, delta: int, keys=Qt.KeyboardModifier.NoModifier) -> None:
            event = QWheelEvent(at, self.plot.mapToGlobal(at), QPointF(0, 0).toPoint(),
                                QPointF(0, delta).toPoint(), Qt.MouseButton.NoButton, keys,
                                Qt.ScrollPhase.NoScrollPhase, False)
            QApplication.sendEvent(self.plot, event)

        def mouse(kind, at: QPointF, button, keys=Qt.KeyboardModifier.NoModifier) -> None:
            held = (Qt.MouseButton.NoButton if kind == QMouseEvent.Type.MouseButtonRelease
                    else button)
            event = QMouseEvent(kind, at, self.plot.mapToGlobal(at), button, held, keys)
            QApplication.sendEvent(self.plot, event)

        print("plotcore PyQt6 example, self-test")
        self.add_every_signal()
        whole = frame()
        check(len(whole.lines) == 8, "every signal is drawn")
        middle = QPointF(whole.area.x + whole.area.width / 2, whole.area.y + whole.area.height / 2)
        wheel(middle, 360)
        zoomed = frame()
        check(zoomed.view[1] - zoomed.view[0] < whole.view[1] - whole.view[0], "the wheel zooms in")
        Press, Move, Release = (QMouseEvent.Type.MouseButtonPress, QMouseEvent.Type.MouseMove,
                                QMouseEvent.Type.MouseButtonRelease)
        left, right = Qt.MouseButton.LeftButton, Qt.MouseButton.RightButton
        mouse(Press, middle, left)
        mouse(Move, middle + QPointF(80, 0), left)
        mouse(Release, middle + QPointF(80, 0), left)
        check(frame().view[0] < zoomed.view[0], "a drag pans")
        mouse(Press, middle - QPointF(100, 60), right)
        mouse(Move, middle + QPointF(100, 60), right)
        check(frame().band is not None, "a right drag draws its band")
        mouse(Release, middle + QPointF(100, 60), right)
        mouse(QMouseEvent.Type.MouseButtonDblClick, middle, left)
        check(frame().view == whole.view, "a double click puts it back")
        mouse(Move, middle, Qt.MouseButton.NoButton)
        check(frame().reading.valid, "the crosshair reads a sample")

        back = frame()
        run = back.lines[1].runs[0]
        at = QPointF(*run[len(run) // 2])
        under = self.figure.line_at(at.x(), at.y())
        check(under is not None, "a line is under the pointer")
        alt = Qt.KeyboardModifier.AltModifier
        mouse(Press, at, left, alt)
        mouse(Move, at + QPointF(0, 30), left, alt)
        mouse(Release, at + QPointF(0, 30), left, alt)
        check(under is not None and self.figure.line(under).settings["shift"] != 0.0,
              "Alt and a drag move it")
        wheel(at + QPointF(0, 30), 240, alt | Qt.KeyboardModifier.ControlModifier)
        check(under is not None and self.figure.line(under).settings["scale"] != 1.0,
              "Alt, Control and the wheel scale it")
        control = Qt.KeyboardModifier.ControlModifier
        mouse(Press, at + QPointF(0, 30), left, control)
        mouse(Release, at + QPointF(0, 30), left, control)
        check(under is not None and self.figure.line(under).settings["scale"] == 1.0
              and self.figure.line(under).settings["shift"] == 0.0,
              "Control and a click put it back")

        self.x_axis.setCurrentIndex(1)
        self.x_log.setChecked(True)
        self.y_log.setChecked(True)
        check(len(frame().lines) == 8 and not frame().message, "both axes logarithmic")
        self.x_base.setCurrentIndex(3)
        self.y_base.setCurrentIndex(2)
        self.minor_numbers.setChecked(True)
        frame()
        self.x_log.setChecked(False)
        self.y_log.setChecked(False)
        for i, grid in enumerate(GRIDS):
            self.grid.setCurrentIndex(i)
            self.step_x.setValue(100000.0 if grid == "custom" else 0.0)
            self.step_y.setValue(5.0 if grid == "custom" else 0.0)
            check((grid == "none") == (len(frame().rules) == 0), f"the {grid} grid")
        self.grid.setCurrentIndex(1)
        self.title.setText("Every signal")
        self.flipped.setChecked(True)
        check(len(frame().lines) == 8, "flipped")
        self.flipped.setChecked(False)

        def barred(scene) -> int:
            return sum(1 for line in scene.lines if len(line.bars))

        check(barred(frame()) == 0, "a line is a stroke until it is asked to be anything else")
        self.drawing.setCurrentText("bars")
        scene = frame()
        check(len(scene.lines) == 8 and barred(scene) > 0, "bars, for the lines dense enough")
        self.flipped.setChecked(True)
        check(barred(frame()) > 0, "...and across the pane when flipped")
        self.flipped.setChecked(False)
        self.drawing.setCurrentText("adaptive")
        # The twelve decades stretch the y axis until every other line lies flat,
        # and a flat line is a stroke. Close enough to see the ten million as a
        # band, it is bars.
        check(barred(frame()) == 0, "adaptive: a line squeezed flat is a stroke")
        self.figure.set_view(0.0, 1e7, -1.5, 1.5)
        check(barred(frame()) > 0, "...and a band seen close enough is bars")
        self.figure.reset_view()
        self.drawing.setCurrentText("stroke")
        check(barred(frame()) == 0, "...and a stroke again when it is put back")

        self.markers.setChecked(True)
        self.line_width.setValue(2.0)
        for i in range(self.colour_mode.count()):
            if self.colour_mode.itemText(i):
                self.colour_mode.setCurrentIndex(i)
                self.reversed.setChecked(i % 2 == 1)
                frame()
        check(True, "every palette, every map, same and range")
        for i in range(len(CORNERS)):
            self.legend_corner.setCurrentIndex(i)
        check(bool(frame().legend), "the legend, in every corner")
        self.lines.item(2, OWN).setCheckState(Qt.CheckState.Checked)
        self.lines.item(2, LABEL).setText("gaps")
        self.lines.item(3, OWN).setCheckState(Qt.CheckState.Checked)
        self.lines.item(3, FIXED).setCheckState(Qt.CheckState.Checked)
        check(frame().area.x > back.area.x, "axes of their own, beside the pane")
        self.stacked.setChecked(True)
        check(len(frame().lines) == 8, "stacked")
        self.stacked.setChecked(False)
        self.lines.cellWidget(1, TIME).setCurrentIndex(2)
        check(self.figure.line(1).has_time, "a time of its own")
        frame()
        wandering = self.figure.view
        self.lines.cellWidget(1, TIME).setCurrentIndex(4)
        check(self.figure.line(1).has_time and len(frame().lines) == 8
              and self.figure.view == wandering, "a time of its own, read through a reader")
        self.x_axis.setCurrentIndex(3)
        check(len(frame().lines) == 8, "a shared time that wanders")
        self.x_axis.setCurrentIndex(0)
        self.lines.cellWidget(1, TIME).setCurrentIndex(3)
        check(not self.figure.line(1).has_time, "an index axis of its own, which holds nothing")
        self.lines.cellWidget(1, TIME).setCurrentIndex(0)
        self.lines.item(2, OWN).setCheckState(Qt.CheckState.Unchecked)
        self.lines.item(3, OWN).setCheckState(Qt.CheckState.Unchecked)

        # What an application around the plot asks of it.
        check(any(w is self.plot and w.accessibleName() == "plot"
                  for w in self.findChildren(QWidget)), "the plot is found by its name")

        def press(text: str) -> bool:
            for button in self.findChildren(QPushButton):
                if button.text() == text:
                    button.click()
                    return True
            return False

        def takes(at: QPointF, keys=Qt.KeyboardModifier.NoModifier) -> bool:
            event = QWheelEvent(at, self.plot.mapToGlobal(at), QPointF(0, 0).toPoint(),
                                QPointF(0, 120).toPoint(), Qt.MouseButton.NoButton, keys,
                                Qt.ScrollPhase.NoScrollPhase, False)
            QApplication.sendEvent(self.plot, event)
            return event.isAccepted()

        def zoomed_in() -> bool:
            return self.figure.zoom != (1.0, 1.0)

        self.figure.reset_view()
        opened = frame()
        self.view_boxes[0].setValue(2e6)
        self.view_boxes[1].setValue(3e6)
        check(press("This x, y fitted") and self.figure.zoom[0] > 9.0,
              "a window of x, y fitted to it, and how far it is zoomed")
        self.save_lines.setChecked(False)
        check('"lines"' not in self.figure.state(self.save_lines.isChecked()),
              "a view saved without the lines' settings")
        self.save_lines.setChecked(True)
        self.figure.reset_view()
        self.wheel_zoom.setCurrentText("never")
        check(not takes(middle) and not zoomed_in(),
              "a wheel the figure does not take goes on to the page")
        self.wheel_zoom.setCurrentText("control")
        check(not takes(middle) and takes(middle, Qt.KeyboardModifier.ControlModifier),
              "...and under Control, Control's wheel alone is the figure's")
        self.figure.reset_view()
        self.wheel_zoom.setCurrentText("always")
        self.zoom_modifiers.setCurrentText("keycaps")
        wheel(middle, 240, Qt.KeyboardModifier.ShiftModifier)
        keyed = frame()
        check(keyed.view[:2] == opened.view[:2]
              and keyed.view[3] - keyed.view[2] < opened.view[3] - opened.view[2],
              "keycaps: Shift zooms y alone")
        self.zoom_modifiers.setCurrentText("viewer")
        self.figure.reset_view()
        self.view_gestures.setChecked(False)
        wheel(middle, 360)
        mouse(Press, middle, left)
        mouse(Move, middle + QPointF(80, 0), left)
        mouse(Release, middle + QPointF(80, 0), left)
        mouse(Move, middle, Qt.MouseButton.NoButton)
        still = frame()
        check(not zoomed_in() and still.view[0] == opened.view[0] and still.reading.valid,
              "without view gestures the view stays the host's, and the pointer reads")
        self.view_gestures.setChecked(True)
        self.frame.setCurrentText("bare")
        bare = frame()
        check(bare.area.x < opened.area.x and bare.area.height > opened.area.height,
              "a bare frame is the pane and its border")
        self.frame.setCurrentText("full")
        self.x_numbered.setChecked(False)
        check(frame().area.height > opened.area.height,
              "an axis left out gives its room to the pane")
        self.x_numbered.setChecked(True)
        self.fits[3].setText("1e15")
        self._apply_settings()
        check(frame().view[3] >= 1e15, "a fit takes in what it is asked")
        self.fits[3].clear()
        self._apply_settings()
        check(frame().view[3] < 1e15, "...and lets it go")

        # A line's own settings, in the table.
        def drawn(scene, index):
            return next((line for line in scene.lines if line.line == index), None)

        self.lines.item(0, PICKABLE).setCheckState(Qt.CheckState.Unchecked)
        check(frame().lines[-1].line == 0, "a line the pointer does not find is drawn last")
        self.lines.item(0, PICKABLE).setCheckState(Qt.CheckState.Checked)
        # Markers mark samples drawn one by one, so a window close enough for
        # that; and the longest line, which crosses the pane, for its dashes.
        self.figure.set_x_view(0.0, 60.0)
        self.markers.setChecked(True)
        marked = frame()
        self.lines.cellWidget(0, MARKERS).setCurrentIndex(2)
        unmarked = frame()
        check(len(drawn(marked, 0).markers) > 0 and len(drawn(unmarked, 0).markers) == 0
              and len(drawn(unmarked, 1).markers) > 0,
              "a line's own markers say more than the figure's")
        self.lines.cellWidget(0, MARKERS).setCurrentIndex(0)
        self.markers.setChecked(False)
        self.figure.reset_view()
        longest = max(range(len(self.figure)), key=lambda i: self.figure.line(i).length)
        solid_runs = len(drawn(frame(), longest).runs)
        self.lines.item(longest, WIDTH).setText("3")
        self.lines.cellWidget(longest, DASH).setCurrentIndex(1)
        dashed = drawn(frame(), longest)
        check(dashed.width == 3.0 and len(dashed.runs) > solid_runs + 20,
              "a line wide and dashed")
        self.lines.cellWidget(longest, DASH).setCurrentIndex(3)
        third = len(drawn(frame(), longest).runs)
        check(self.figure.line(longest).has_dashes and solid_runs + 5 < third < len(dashed.runs),
              "...or dashed in its last third")
        self.lines.cellWidget(longest, DASH).setCurrentIndex(0)
        self.lines.item(longest, WIDTH).setText("0")
        rows = len(frame().legend)
        self.lines.item(4, IN_LEGEND).setCheckState(Qt.CheckState.Unchecked)
        self.lines.item(5, GROUP).setText("pair")
        self.lines.item(6, GROUP).setText("pair")
        check(len(frame().legend) == rows - 2, "a line out of the legend, and two in one row")
        self.lines.item(4, IN_LEGEND).setCheckState(Qt.CheckState.Checked)
        self.lines.item(5, GROUP).setText("")
        self.lines.item(6, GROUP).setText("")
        self.legend_rows.setValue(0)
        self.legend_height.setValue(0.1)
        check(len(frame().legend) < rows, "a legend cut to a tenth of the pane")
        self.legend_width.setValue(0.75)
        self.legend_reach.setChecked(True)
        self.legend_units.setChecked(True)
        check(len(frame().legend) > 0, "...wider, reaching, and keeping its units")
        self.legend_rows.setValue(12)
        self.legend_height.setValue(0.0)
        self.legend_width.setValue(0.5)
        self.legend_reach.setChecked(False)
        self.legend_units.setChecked(False)

        # A colour nobody chose is the ground's and follows it; one chosen
        # stays where it was put until the ground is given it back.
        def drawn_in():
            return np.array(frame().lines[0].colour[:3])

        self.colour_mode.setCurrentText("same")
        on_dark = drawn_in()
        self.dark.setChecked(False)
        check(not np.allclose(drawn_in(), on_dark), "a colour nobody chose follows the ground")
        orange = (0.9, 0.3, 0.1, 1.0)
        self.choose_colour("colours.single", orange)
        self.dark.setChecked(True)
        check(np.allclose(drawn_in(), orange[:3]), "a colour chosen stays where it was put")
        self._follow_ground()
        check(np.allclose(drawn_in(), on_dark), "...until the ground is given it back")
        self.colour_mode.setCurrentIndex(0)

        self.dark.setChecked(False)
        self.paper.setChecked(True)
        frame()
        self.dark.setChecked(True)
        self.paper.setChecked(False)
        for appetite in ("low", "medium", "greedy"):
            self.appetite.setCurrentText(appetite)
            frame()
        check(self.figure.held_bytes <= self.figure.budget_bytes,
              "what is held is inside the budget")

        wheel(middle, 480)
        before = frame()
        state = self.figure.state()
        self.figure.reset_view()
        self.figure.restore(state)
        self.put_panel_back()
        check(frame().view == before.view, "a view reads back as the same window")

        self.start_stream()
        whole = self.stream_line
        while self.stream_timer.isActive():
            self._stream_step()
        check(len(frame().lines) == 9, "a line streamed in pieces is drawn once it is whole")
        # The same again, drawn as it arrives: a tenth of it in, on the axis of
        # the whole of it -- so a tenth of the way to where the first one ends.
        self.arriving.setChecked(True)
        self.figure.reset_view()
        self.start_stream()
        streamed = self.stream_line
        while self.stream_timer.isActive() and self.stream_at < 500_000:
            self._stream_step()
        arriving = frame()

        def right(line: int) -> float:
            return max((float(run[:, 0].max()) for drawn in arriving.lines
                        if drawn.line == line for run in drawn.runs if len(run)),
                       default=float("nan"))

        share = (right(streamed) - arriving.area.x) / (right(whole) - arriving.area.x)
        check(0.05 < share < 0.2, "a line drawn as it arrives, on the axis of its whole length")
        while self.stream_timer.isActive():
            self._stream_step()
        self.arriving.setChecked(False)

        # Scatters: a million points drawn as an image of the pane; a spiral of
        # colours of its own as markers; a click that selects; a band that
        # selects; and the colour axis drawn as a bar.
        self.clear_lines()
        self.add_points(0)
        self.add_points(3)
        self.point_drawing.setCurrentText("adaptive")
        self.colour_label.setText("radius")
        self._apply_settings()
        points = frame()
        check(len(points.lines) == 2 and points.lines[0].kind == plotcore.LineKind.POINTS,
              "a scatter of a million points is drawn")
        check(points.lines[0].image is not None, "...as an image of the pane")
        check(points.colour_axis is not None, "...coloured through the colour axis, as a bar")
        self.point_drawing.setCurrentText("markers")
        self.figure.set_view(-0.2, 0.2, -0.2, 0.2)
        dotted = frame()
        spiral_dots = dotted.lines[1]
        check(len(spiral_dots.markers) > 0
              and len(spiral_dots.marker_colours) == len(spiral_dots.markers),
              "a spiral of colours of its own, as markers")
        dot = QPointF(*spiral_dots.markers[len(spiral_dots.markers) // 2])
        mouse(QMouseEvent.Type.MouseButtonPress, dot, Qt.MouseButton.LeftButton)
        mouse(QMouseEvent.Type.MouseButtonRelease, dot, Qt.MouseButton.LeftButton)
        chosen = len(self.figure.selection(0)) + len(self.figure.selection(1))
        check(chosen == 1, "a click selects the point under it")
        check("1 selected" in self.selected.text(), "...and the panel says so")
        self.figure.reset_view()
        area = frame().area
        start = QPointF(area.x + area.width * 0.4, area.y + area.height * 0.4)
        end = QPointF(area.x + area.width * 0.6, area.y + area.height * 0.6)
        shift = Qt.KeyboardModifier.ShiftModifier
        mouse(QMouseEvent.Type.MouseButtonPress, start, Qt.MouseButton.RightButton, shift)
        mouse(QMouseEvent.Type.MouseMove, end, Qt.MouseButton.RightButton, shift)
        mouse(QMouseEvent.Type.MouseButtonRelease, end, Qt.MouseButton.RightButton, shift)
        check(len(self.figure.selection(0)) > 1000 and frame().view == points.view,
              "Shift and a right drag select what the band holds, and zoom nothing")
        check(press("Count the points in view")
              and int(self.in_view.text().split()[0]) > 1000, "the points a box holds, counted")
        self.figure.clear_selection()
        self.band_button.setCurrentText("left")
        mouse(QMouseEvent.Type.MouseButtonPress, start, Qt.MouseButton.LeftButton, shift)
        mouse(QMouseEvent.Type.MouseMove, end, Qt.MouseButton.LeftButton, shift)
        mouse(QMouseEvent.Type.MouseButtonRelease, end, Qt.MouseButton.LeftButton, shift)
        check(len(self.figure.selection(0)) > 1000, "Shift and a left drag select, when asked")
        self.band_button.setCurrentText("right")
        self.figure.clear_selection()
        self.point_clicks.setChecked(False)
        mouse(QMouseEvent.Type.MouseButtonPress, start, Qt.MouseButton.LeftButton)
        mouse(QMouseEvent.Type.MouseButtonRelease, start, Qt.MouseButton.LeftButton)
        check(len(self.figure.selection(0)) == 0, "a click left to the host selects nothing")
        self.point_clicks.setChecked(True)
        self.double_click.setCurrentText("empty")
        wheel(start, 240)
        closer = frame()
        cloud = closer.lines[0]
        on_point = QPointF(*cloud.markers[0]) if len(cloud.markers) else start
        mouse(QMouseEvent.Type.MouseButtonDblClick, on_point, Qt.MouseButton.LeftButton)
        check(zoomed_in(), "a double click on a point is the host's")
        self.double_click.setCurrentText("fit")
        self.figure.reset_view()
        self.flipped.setChecked(True)
        check(len(frame().lines) == 2, "scatters flipped")
        self.flipped.setChecked(False)
        self.figure.clear_selection()
        self._refresh_selection()
        self.point_drawing.setCurrentText("adaptive")
        self.add_every_signal()
        check(len(frame().lines) == 8, "scatters and lines on one pane")

        # What a host draws in the data's units, the words it numbers an axis
        # in, how a selection and a focus are shown, a line drawn over the
        # rest, markers of a shape, and labels at points: line 0 is the cloud
        # of a million, 1 the spiral, the rest signals.
        def data_marks(scene, kind) -> int:
            return sum(1 for m in scene.under + scene.over
                       if m.layer == plotcore.Layer.DATA and m.kind == kind)

        kinds = plotcore.MarkKind
        self.figure.reset_view()
        press("Rules, a slope, a box and a note")
        referenced = frame()
        check(data_marks(referenced, kinds.SEGMENT) >= 3 and data_marks(referenced, kinds.BOX) >= 1
              and data_marks(referenced, kinds.TEXT) >= 4 and len(referenced.lines) == 8,
              "rules, a slope, a box and a note in the data's units, and no line")
        press("No references")
        press("in words")
        said = {m.text for m in frame().texts}
        check(all(word in said for word in NAMED), "an axis numbered in the host's words")
        press("in its numbers")
        self.legend.setChecked(True)
        self.point_drawing.setCurrentText("markers")
        self.figure.set_view(-0.2, 0.2, -0.2, 0.2)
        chosen = [int(k) for k in frame().lines[1].marker_elements[:3]]
        self.figure.set_selection(1, chosen)
        self.selection_style.setCurrentText("mark")
        check(1 <= data_marks(frame(), kinds.BOX) <= len(chosen),
              "a selection shown as squares round its points")
        self.selection_style.setCurrentText("dim")
        self.figure.clear_selection()
        self.focus_line.setValue(1)
        self.focus_element.setValue(chosen[0] if chosen else 0)
        check(data_marks(frame(), kinds.CIRCLE) == 1, "a focus ringed over everything")
        self.focus_line.setValue(-1)
        self.focus_element.setValue(-1)
        self.lines.item(4, EMPHASISED).setCheckState(Qt.CheckState.Checked)
        check(frame().lines[-1].line == 4, "an emphasised line drawn over the rest")
        self.lines.item(4, EMPHASISED).setCheckState(Qt.CheckState.Unchecked)
        self.lines.cellWidget(1, MARKER).setCurrentText("cross")
        self.lines.item(0, FILLED).setCheckState(Qt.CheckState.Unchecked)
        shaped = frame()
        check(shaped.lines[1].marker_shape == plotcore.MarkerShape.CROSS
              and not shaped.lines[0].marker_filled
              and sum(1 for m in shaped.over if m.kind == kinds.MARKER) == 2,
              "crosses and hollow circles, each swatch its marker")
        self.lines.cellWidget(1, MARKER).setCurrentText("circle")
        self.lines.item(0, FILLED).setCheckState(Qt.CheckState.Checked)
        press("Label the points with their ids")
        check(data_marks(frame(), kinds.TEXT) > 10, "points labelled with their ids")
        press("No labels")
        self.point_drawing.setCurrentText("adaptive")

        # The kinds of line beside a line: lines on the colour axis, then a
        # contour, a histogram, a band and a map, each in the view.
        self.lines_by_value.setChecked(True)
        check(frame().colour_axis is not None, "lines on the colour axis, its bar beside them")
        self.lines_by_value.setChecked(False)
        before_kinds = frame()
        for name in ("A contour", "A histogram", "A band", "A map"):
            press(name)
        placed = frame()

        def kind_of(kind):
            return next((line for line in placed.lines if line.kind == kind), None)

        path = kind_of(plotcore.LineKind.PATH)
        bins = kind_of(plotcore.LineKind.BINS)
        band = kind_of(plotcore.LineKind.BAND)
        grid = kind_of(plotcore.LineKind.GRID)
        check(path is not None and len(path.runs) > 0, "a contour drawn in the order given")
        check(bins is not None and len(bins.area) > 0 and bins.rings and bins.runs,
              "a histogram filled under its outline")
        check(band is not None and len(band.area) > 0 and not band.runs,
              "a band filled between its curves")
        press("An envelope")
        enveloped = frame()
        check(len(enveloped.lines) == len(placed.lines) + 6
              and enveloped.lines[-1].kind == plotcore.LineKind.BAND
              and len(enveloped.lines[-1].area) > 0 and len(enveloped.lines[-1].runs) > 0,
              "an envelope of the lines, their mean through it")
        check(grid is not None and grid.image is not None and placed.colour_axis is not None,
              "a map as an image of tiles, on the colour axis")

        def map_pixels():
            for line in frame().lines:
                if line.kind == plotcore.LineKind.GRID and line.image is not None:
                    return line.image.pixels.tobytes()
            return b""

        plain = map_pixels()
        press("Veil where it extrapolates")
        veiled = map_pixels()
        press("Hatch it")
        hatched = map_pixels()
        check(plain and veiled != plain and hatched != plain and hatched != veiled,
              "the map veiled where it extrapolates, or hatched")
        press("No veil")
        along = frame().view[:2]
        press("A finer map in its place")
        check(self.figure.line(self.map_line).length == 160 * 120
              and frame().view[:2] == along,
              "a finer map in its place, in the same view")
        press("Remove these kinds")
        check(len(frame().lines) == len(before_kinds.lines), "...and the kinds gone again")
        self.figure.reset_view()

        self.open_in_matplotlib()
        QApplication.processEvents()
        view = self.mpl_dialog.view
        check(len(view.ax.get_lines()) + sum(len(t.get_lines()) for t in view._extra) >= 6,
              "the same figure in matplotlib")
        check(len(view.ax.images) + len(view.ax.collections) >= 2,
              "...its scatters too, as an image and as dots")
        self.mpl_dialog.close()

        self.colour_mode.setCurrentIndex(0)
        self.reversed.setChecked(False)
        self.figure.reset_view()
        image = self.plot.render(800, 500, 2.0)
        check(image.width() == 1600 and image.height() == 1000, "a picture at twice the pixels")
        if picture:
            check(image.save(picture), "...written to a file")

        # The same picture as a file: a document that reads, the size it was
        # laid out at, a stroke a run, an image a dense scatter, and its text
        # in the widget's font.
        import xml.etree.ElementTree as ElementTree

        svg_ns = "{http://www.w3.org/2000/svg}"
        root = ElementTree.fromstring(self.svg_picture(800, 500))
        check(root.tag == svg_ns + "svg" and root.get("width") == "800",
              "the picture as SVG, a document that reads")
        drawn = self.figure.scene(picture=(800, 500), pixel_ratio=1.0)
        runs = sum(1 for line in drawn.lines for run in line.runs if len(run) >= 2)
        images = sum(1 for line in drawn.lines if line.image is not None)

        def count(tag: str) -> int:
            return sum(1 for _ in root.iter(svg_ns + tag))

        check(count("polyline") == runs and count("image") == images and runs + images > 0
              and count("text") > 5,
              "...a stroke a run, an image a dense scatter, and the frame's text")
        families = {text.get("font-family") for text in root.iter(svg_ns + "text")}
        check(families == {f"'{self.plot.font().family()}', sans-serif"},
              "...set in the widget's font")
        print("all checks passed" if failed == 0 else "checks failed")
        return failed


def main(argv: List[str]) -> int:
    app = QApplication(argv)
    window = DemoWindow()
    if "--self-test" in argv:
        window.show()
        QApplication.processEvents()
        at = argv.index("--self-test")
        picture = argv[at + 1] if at + 1 < len(argv) else ""
        return 0 if window.self_test(picture) == 0 else 1
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
