# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-License-Identifier: BSD-3-Clause

"""The PyQt6 widget paints what the scene says and hands the figure what the
reader did; and the example walks every feature without a failure."""

import importlib.util
from pathlib import Path

import numpy as np
import pytest

pytest.importorskip("PyQt6")

from PyQt6.QtCore import QPoint, QPointF, Qt  # noqa: E402
from PyQt6.QtGui import QColor, QMouseEvent, QWheelEvent  # noqa: E402
from PyQt6.QtWidgets import QApplication  # noqa: E402

import plotcore  # noqa: E402
from plotcore.qt import PlotWidget  # noqa: E402

EXAMPLE = Path(__file__).resolve().parents[1] / "pyqt6-demo" / "demo.py"


def test_the_widget_paints_each_line_in_its_colour(qapp):
    widget = PlotWidget()
    widget.figure.add_line(np.full(1000, 1.0), "flat")
    widget.figure.add_line(np.arange(1000.0), "ramp")
    widget.figure.settings["legend"] = False
    # Three pixels wide, so the middle of each stroke is its colour outright
    # rather than shared with the ground by the antialiasing of a hairline.
    widget.figure.style["lineWidth"] = 3.0
    widget.resize(640, 400)
    image = widget.render(640, 400, 1.0)
    scene = widget.figure.scene()
    for line in scene.lines:
        x, y = line.runs[0][len(line.runs[0]) // 2]
        want = QColor.fromRgbF(*line.colour)
        found = False
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                got = image.pixelColor(int(round(x)) + dx, int(round(y)) + dy)
                if (abs(got.redF() - want.redF()) + abs(got.greenF() - want.greenF())
                        + abs(got.blueF() - want.blueF())) < 0.1:
                    found = True
        assert found, f"line {line.line} is painted in its colour at its own point"
    ground = image.pixelColor(2, 2)
    assert (ground.redF(), ground.greenF(), ground.blueF()) == pytest.approx(scene.ground[:3])


def test_bars_fill_what_a_stroke_leaves_slits_in(qapp):
    # A band of noise a line's width of pixels never quite covers as a zigzag,
    # and the same band as bars: a row through the middle of it should be the
    # line's own colour in every column.
    rng = np.random.default_rng(11)
    values = rng.standard_normal(2_000_000)
    with plotcore.Figure() as figure:
        figure.add_line(values, "noise")
        widget = PlotWidget(figure)
        widget.resize(800, 400)
        figure.settings["cursor"] = False
        figure.settings["legend"] = False
        figure.settings["dark"] = False

        def pale_columns() -> int:
            image = widget.render(800, 400, 1.0)
            scene = figure.scene()
            row = int(scene.area.y + scene.area.height / 2)
            ground = image.pixelColor(2, 2)
            first = int(scene.area.x) + 1
            last = int(scene.area.x + scene.area.width) - 1
            inks = [image.pixelColor(x, row) for x in range(first, last)]
            ink = max(set(c.name() for c in inks), key=[c.name() for c in inks].count)
            assert ink != ground.name()
            return sum(1 for c in inks if c.name() != ink)

        assert pale_columns() > 0, "or this data does not show what bars are for"
        figure.settings["drawing"] = "bars"
        assert pale_columns() == 0
        figure.settings["drawing"] = "adaptive"
        assert pale_columns() == 0, "dense noise is bars when each form is chosen, too"


def test_the_widget_hands_the_figure_its_wheel_and_its_drag(qapp):
    widget = PlotWidget()
    widget.figure.add_line(np.arange(10_000.0), "ramp")
    widget.resize(640, 400)
    widget.show()
    widget.repaint()
    QApplication.processEvents()
    before = widget.last_scene.view
    middle = QPointF(320, 200)
    wheel = QWheelEvent(middle, widget.mapToGlobal(middle), QPoint(), QPoint(0, 240),
                        Qt.MouseButton.NoButton, Qt.KeyboardModifier.NoModifier,
                        Qt.ScrollPhase.NoScrollPhase, False)
    QApplication.sendEvent(widget, wheel)
    after = widget.figure.view
    assert after[1] - after[0] < before[1] - before[0]
    for kind, at, held in ((QMouseEvent.Type.MouseButtonPress, middle, Qt.MouseButton.LeftButton),
                           (QMouseEvent.Type.MouseMove, middle + QPointF(60, 0),
                            Qt.MouseButton.LeftButton),
                           (QMouseEvent.Type.MouseButtonRelease, middle + QPointF(60, 0),
                            Qt.MouseButton.NoButton)):
        event = QMouseEvent(kind, at, widget.mapToGlobal(at), Qt.MouseButton.LeftButton, held,
                            Qt.KeyboardModifier.NoModifier)
        QApplication.sendEvent(widget, event)
    assert widget.figure.view[0] < after[0]
    widget.close()


def test_a_wheel_the_figure_leaves_goes_on_to_the_page(qapp):
    widget = PlotWidget()
    widget.figure.add_line(np.arange(10_000.0), "ramp")
    widget.figure.settings["wheelZoom"] = "control"
    widget.resize(640, 400)
    widget.show()
    widget.repaint()
    QApplication.processEvents()
    middle = QPointF(320, 200)

    def turned(keys):
        wheel = QWheelEvent(middle, widget.mapToGlobal(middle), QPoint(), QPoint(0, 240),
                            Qt.MouseButton.NoButton, keys, Qt.ScrollPhase.NoScrollPhase, False)
        QApplication.sendEvent(widget, wheel)
        return wheel.isAccepted()

    assert not turned(Qt.KeyboardModifier.NoModifier)
    assert widget.figure.zoom == (1.0, 1.0)
    assert turned(Qt.KeyboardModifier.ControlModifier)
    assert widget.figure.zoom[0] > 1 and widget.figure.zoom[1] > 1
    widget.close()


def test_the_example_walks_every_feature(qapp, tmp_path):
    pytest.importorskip("matplotlib")
    spec = importlib.util.spec_from_file_location("plotcore_pyqt6_demo", EXAMPLE)
    demo = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(demo)
    window = demo.DemoWindow()
    window.show()
    QApplication.processEvents()
    picture = tmp_path / "demo.png"
    assert window.self_test(str(picture)) == 0
    assert picture.stat().st_size > 10_000
    window.close()


def test_the_widget_paints_a_scatter_in_its_colours_and_selects_by_a_click(qapp):
    rng = np.random.default_rng(5)
    widget = PlotWidget()
    widget.resize(640, 400)
    widget.figure.add_points(rng.random(300), rng.random(300), "cloud")
    widget.figure.set_point_colours(0, np.tile([255, 0, 0, 255], (300, 1)).astype(np.uint8))
    widget.figure.settings["pointDrawing"] = "markers"
    widget.figure.settings["legend"] = False
    image = widget.grab().toImage()
    reds = sum(1 for x in range(0, image.width(), 2) for y in range(0, image.height(), 2)
               if (lambda c: c.red() > 200 and c.green() < 60)(image.pixelColor(x, y)))
    assert reds > 50
    # A click on a dot selects its point, and says so.
    seen = []
    widget.selection_changed.connect(lambda: seen.append(True))
    px, py = widget.last_scene.lines[0].markers[0]
    at = QPointF(px, py)
    for kind in (QMouseEvent.Type.MouseButtonPress, QMouseEvent.Type.MouseButtonRelease):
        QApplication.sendEvent(widget, QMouseEvent(kind, at, at, Qt.MouseButton.LeftButton,
                                                   Qt.MouseButton.LeftButton,
                                                   Qt.KeyboardModifier.NoModifier))
    assert len(widget.figure.selection(0)) == 1 and seen
    # Dense, the image plotcore painted is what is painted.
    widget.figure.add_points(rng.random(200_000), rng.random(200_000), "dense")
    widget.figure.settings["pointDrawing"] = "adaptive"
    widget.grab()
    assert widget.last_scene.lines[1].image is not None

def test_a_line_coloured_by_its_values_is_painted_so(qapp):
    from PyQt6.QtGui import QImage, QPainter

    figure = plotcore.Figure()
    figure.add_line(np.array([0.0, 100.0]), "ramp")
    figure.settings["legend"] = False
    figure.set_size(400, 300)
    line = figure.line(0)
    line.settings["width"] = 5.0
    line.value_colours = [(0.0, (0.0, 0.0, 1.0)), (100.0, (1.0, 0.0, 0.0))]
    widget = PlotWidget(figure)
    scene = figure.scene()
    image = QImage(400, 300, QImage.Format.Format_ARGB32)
    image.fill(0)
    painter = QPainter(image)
    widget.paint_scene(painter, scene)
    painter.end()
    area = scene.area
    for part in (0.2, 0.5, 0.8):
        x0, x1, y0, y1 = figure.view
        at = area.y + (1.0 - (100.0 * part - y0) / (y1 - y0)) * area.height
        ink = image.pixelColor(int(area.x + (part - x0) / (x1 - x0) * area.width), int(at))
        assert ink.redF() == pytest.approx(part, abs=0.06)
        assert ink.blueF() == pytest.approx(1.0 - part, abs=0.06)


def test_a_widget_whose_figure_was_closed_shows_what_it_showed(qapp):
    # PyQt ends the process for an exception that leaves an event handler.
    widget = PlotWidget()
    widget.figure.add_line(np.arange(100.0), "ramp")
    widget.resize(400, 300)
    before = widget.grab().toImage()
    widget.figure.close()
    assert widget.grab().toImage() == before
    at = QPointF(200, 150)
    for kind, button in ((QMouseEvent.Type.MouseMove, Qt.MouseButton.NoButton),
                         (QMouseEvent.Type.MouseButtonPress, Qt.MouseButton.LeftButton),
                         (QMouseEvent.Type.MouseButtonRelease, Qt.MouseButton.LeftButton),
                         (QMouseEvent.Type.MouseButtonDblClick, Qt.MouseButton.LeftButton)):
        QApplication.sendEvent(widget, QMouseEvent(kind, at, at, button, button,
                                                   Qt.KeyboardModifier.NoModifier))
