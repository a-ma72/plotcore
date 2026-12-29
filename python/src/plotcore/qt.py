# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""A figure in a PyQt6 widget.

What plotcore::qt::PlotWidget does in C++, in Python: tell the figure the
widget's size and how its fonts measure, hand it every wheel, press, move and
release, and paint the Scene that comes back. Nothing here decides where a tick
goes or what a gesture does. A scatter is its markers, each in its own colour,
or -- when it is dense -- an image plotcore painted, which this blits.

    pip install plotcore[qt]
"""

from __future__ import annotations

import ctypes
import functools
import math
from typing import Dict, Optional

import numpy as np

try:
    from PyQt6.QtCore import QPointF, QRectF, QSize, Qt, pyqtSignal
    from PyQt6.QtGui import (
        QBrush,
        QColor,
        QCursor,
        QFont,
        QFontMetricsF,
        QImage,
        QLinearGradient,
        QPainter,
        QPainterPath,
        QPen,
        QPolygonF,
    )
    from PyQt6.QtWidgets import QApplication, QWidget
except ImportError as error:  # pragma: no cover -- said once, plainly
    raise ImportError("plotcore.qt needs PyQt6: pip install plotcore[qt]") from error

from .figure import Button, Error, Figure, Modifiers
from .scene import (
    FORM_AREAS,
    FORM_BARS,
    FORM_IMAGE,
    FORM_RUNS,
    MARKER_SQUARE,
    Align,
    LineKind,
    Mark,
    MarkerShape,
    MarkKind,
    Scene,
    TextRole,
)

# Runs, bars, images and areas. Triangles and per-sample values are what a
# hover used to build and copy out on every move, and this host does not paint
# them.
_PAINTED = FORM_RUNS | FORM_BARS | FORM_IMAGE | FORM_AREAS

def _qcolor(colour) -> QColor:
    return QColor.fromRgbF(*(float(c) for c in colour))


def _ink(line, ratio: float = 1.0) -> QBrush:
    """What a line is painted in: its colour, or its colours by height."""
    if not len(line.shades):
        return QBrush(_qcolor(line.colour))
    first, last = float(line.shades[0]) * ratio, float(line.shades[-1]) * ratio
    if not last > first:
        return QBrush(_qcolor(line.shade_colours[0]))
    ramp = (QLinearGradient(first, 0.0, last, 0.0) if line.shades_across
            else QLinearGradient(0.0, first, 0.0, last))
    for at, colour in zip(line.shades.tolist(), line.shade_colours):
        ramp.setColorAt(min(max((at * ratio - first) / (last - first), 0.0), 1.0),
                        _qcolor(colour))
    return QBrush(ramp)


def _paint_marker(painter: QPainter, x: float, y: float, shape: MarkerShape, filled: bool,
                  r: float, e: float, ink: QColor) -> None:
    """One marker, as plotcore's MarkerShape says: an area in `ink`, or a band
    or bars `e` wide inside its outline."""
    side = r * MARKER_SQUARE
    inset = 0.0 if filled else e / 2.0
    if not filled or shape in (MarkerShape.CROSS, MarkerShape.PLUS):
        bar = QPen(ink, e)
        bar.setCapStyle(Qt.PenCapStyle.FlatCap)
        bar.setJoinStyle(Qt.PenJoinStyle.MiterJoin)
        painter.setPen(bar)
        painter.setBrush(Qt.BrushStyle.NoBrush)
    else:
        painter.setPen(Qt.PenStyle.NoPen)
        painter.setBrush(ink)
    if shape == MarkerShape.CIRCLE:
        painter.drawEllipse(QPointF(x, y), r - inset, r - inset)
    elif shape == MarkerShape.SQUARE:
        painter.drawRect(QRectF(x - side + inset, y - side + inset,
                                2.0 * (side - inset), 2.0 * (side - inset)))
    elif shape == MarkerShape.DIAMOND:
        # Half an edge inside a side turned 45 degrees is sqrt(2) times as far
        # along an axis.
        reach = (side - inset) * math.sqrt(2.0)
        painter.drawPolygon(QPolygonF([QPointF(x, y - reach), QPointF(x + reach, y),
                                       QPointF(x, y + reach), QPointF(x - reach, y)]))
    elif shape == MarkerShape.PLUS:
        painter.drawLine(QPointF(x - r, y), QPointF(x + r, y))
        painter.drawLine(QPointF(x, y - r), QPointF(x, y + r))
    else:
        painter.drawLine(QPointF(x - r, y - r), QPointF(x + r, y + r))
        painter.drawLine(QPointF(x - r, y + r), QPointF(x + r, y - r))


def _modifiers(keys) -> Modifiers:
    out = Modifiers.NONE
    if keys & Qt.KeyboardModifier.ShiftModifier:
        out |= Modifiers.SHIFT
    if keys & Qt.KeyboardModifier.ControlModifier:
        out |= Modifiers.CONTROL
    if keys & Qt.KeyboardModifier.AltModifier:
        out |= Modifiers.ALT
    return out


def _held(event) -> Modifiers:
    # The event carries the modifiers Qt last heard. A Shift held down before
    # this widget had the keyboard is not among them, so the gesture would
    # ignore it until a click gave the plot the focus. The platform is asked
    # as well, which is the keys actually down.
    return _modifiers(event.modifiers() | QApplication.queryKeyboardModifiers())


def _button(button) -> Optional[Button]:
    return {
        Qt.MouseButton.LeftButton: Button.LEFT,
        Qt.MouseButton.MiddleButton: Button.MIDDLE,
        Qt.MouseButton.RightButton: Button.RIGHT,
    }.get(button)


def _envelope(run: np.ndarray) -> bool:
    # A fold draws the minimum and the maximum of a column one after the other,
    # so the stroke reverses the height of the pane at every sample.
    if len(run) < 64:
        return False
    dy = np.abs(np.diff(run[:, 1]))
    return dy.size > 0 and float(dy.mean()) > 20.0


def _polygon(points: np.ndarray) -> QPolygonF:
    # A QPointF is two doubles, which is already how a run is stored. Building
    # one Python QPointF per sample is what made a hover cost more than the
    # fold: five thousand points, and the pane missed the next move.
    array = np.ascontiguousarray(points, dtype=np.float64)
    polygon = QPolygonF()
    count = int(array.shape[0])
    if count == 0:
        return polygon
    polygon.resize(count)
    ctypes.memmove(int(polygon.data()), array.ctypes.data, count * 16)
    return polygon


_MODIFIER_KEYS = (Qt.Key.Key_Shift, Qt.Key.Key_Control, Qt.Key.Key_Alt)


def _spared(handler):
    """An event handler out of which plotcore's refusals do not come: PyQt ends
    the process for an exception that leaves one. A figure that was closed, or
    has no memory left, leaves the widget showing what it showed."""

    @functools.wraps(handler)
    def spared(self, event):
        try:
            handler(self, event)
        except Error:
            pass

    return spared


class PlotWidget(QWidget):
    """A QWidget over a plotcore Figure. `changed` is emitted after anything
    the reader did moved the view, a line or the reading, and
    `selection_changed` after a click or a band changed what is selected."""

    changed = pyqtSignal()
    selection_changed = pyqtSignal()

    def __init__(self, figure: Optional[Figure] = None, parent: Optional[QWidget] = None):
        super().__init__(parent)
        self.figure = figure if figure is not None else Figure()
        self.last_scene: Optional[Scene] = None
        self._fonts: Dict[TextRole, QFont] = {}
        self._sizes: Dict[TextRole, float] = {}
        self.setMouseTracking(True)
        self.setFocusPolicy(Qt.FocusPolicy.WheelFocus)
        self.setAttribute(Qt.WidgetAttribute.WA_OpaquePaintEvent)
        self.setMinimumSize(160, 120)
        self._metrics: Dict[TextRole, QFontMetricsF] = {}
        self._selection = self.figure.selection_version
        self.figure.set_text_measure(self._text_width, self._text_height, self._digit_height)
        self._took_focus = False
        self._body: Optional[QImage] = None
        self._body_ratio = 0.0
        self._body_scene: Optional[Scene] = None

    def sizeHint(self) -> QSize:  # noqa: N802 -- Qt's name
        return QSize(800, 500)

    # --- fonts ----------------------------------------------------------------

    def set_role_font(self, role: TextRole, font: QFont) -> None:
        self._fonts[role] = font
        self._metrics.pop(role, None)
        self.update()

    def role_font(self, role: TextRole) -> QFont:
        if role in self._fonts:
            return self._fonts[role]
        font = QFont(self.font())
        sizes = {
            TextRole.TICK: "tickPixels",
            TextRole.TICK_MINOR: "tickMinorPixels",
            TextRole.TITLE: "titlePixels",
            TextRole.AXIS_NAME: "axisNamePixels",
            TextRole.LEGEND: "legendPixels",
            TextRole.NOTE: "notePixels",
        }
        try:
            self._sizes[role] = self.figure.style[sizes[role]]
        except Error:
            pass  # closed: the size its last frame was written in
        font.setPixelSize(max(1, round(self._sizes.get(role, 10.0))))
        if role == TextRole.TITLE:
            font.setWeight(QFont.Weight.DemiBold)
        return font

    def _font_metrics(self, role: TextRole) -> QFontMetricsF:
        if role not in self._metrics:
            self._metrics[role] = QFontMetricsF(self.role_font(role))
        return self._metrics[role]

    def _text_width(self, text: str, role: TextRole) -> float:
        return self._font_metrics(role).horizontalAdvance(text)

    def _text_height(self, role: TextRole) -> float:
        return self._font_metrics(role).height()

    def _digit_height(self, role: TextRole) -> float:
        return self._font_metrics(role).tightBoundingRect("0").height()

    def changeEvent(self, event) -> None:  # noqa: N802
        # Also called while the widget is still being built, before there is
        # anything measured to forget.
        metrics = getattr(self, "_metrics", None)
        if metrics is not None:
            metrics.clear()
        super().changeEvent(event)

    # --- painting ---------------------------------------------------------------

    @_spared
    def paintEvent(self, _event) -> None:  # noqa: N802
        ratio = self.devicePixelRatioF()
        try:
            self.figure.set_size(self.width(), self.height(), ratio)
            # Runs only: this host strokes polylines, and asking for the
            # triangles and the values as well built them and copied them out on
            # every move.
            scene = self.figure.scene(forms=_PAINTED)
        except Error:
            # No figure to ask, or no memory for its answer: what was painted
            # last is painted again.
            scene = self.last_scene
            if scene is None:
                return
        self.last_scene = scene
        painter = QPainter(self)
        try:
            # The crosshair moves and the lines do not. Stroking them again on
            # every move is what made the pane lag the pointer once a line was
            # long, so the ground, the grid and the lines stay and are blitted.
            if not self._body_matches(scene, ratio):
                self._store_body(scene, ratio)
            painter.drawImage(QPointF(0, 0), self._body)
            self._paint_over(painter, scene)
        finally:
            painter.end()

    def _body_matches(self, scene: Scene, ratio: float) -> bool:
        kept = self._body_scene
        if kept is None or self._body is None or self._body_ratio != ratio:
            return False
        if (kept.width, kept.height, kept.ground, kept.view, kept.area) != (
                scene.width, scene.height, scene.ground, scene.view, scene.area):
            return False
        if kept.lines_generation != scene.lines_generation:
            return False
        if kept.under != scene.under or len(kept.lines) != len(scene.lines):
            return False
        for old, new in zip(kept.lines, scene.lines):
            if (old.colour, old.width, old.marker_radius) != (
                    new.colour, new.width, new.marker_radius):
                return False
            if ((old.image is None) != (new.image is None) or len(old.bars) != len(new.bars) or
                    len(old.rings) != len(new.rings)):
                return False
            if len(old.runs) != len(new.runs) or old.markers.shape != new.markers.shape:
                return False
            if not np.array_equal(old.markers, new.markers):
                return False
            for old_run, new_run in zip(old.runs, new.runs):
                if old_run.shape != new_run.shape or not np.array_equal(old_run, new_run):
                    return False
        return True

    def _store_body(self, scene: Scene, ratio: float) -> None:
        # The ratio is applied by the painter, not by the image. Setting it on
        # the image first makes Qt stroke an envelope for seconds; see
        # _paint_body. It is set afterwards so the blit is still the right size.
        image = QImage(max(1, round(scene.width * ratio)), max(1, round(scene.height * ratio)),
                       QImage.Format.Format_ARGB32_Premultiplied)
        image.fill(Qt.GlobalColor.transparent)
        painter = QPainter(image)
        try:
            painter.scale(ratio, ratio)
            self._paint_body(painter, scene, ratio)
        finally:
            painter.end()
        image.setDevicePixelRatio(ratio)
        self._body = image
        self._body_ratio = ratio
        self._body_scene = scene

    def render(self, width: int, height: int, scale: float = 1.0) -> QImage:
        """The picture at `width` x `height` logical pixels, drawn at `scale`
        device pixels each -- laid out again at that size, not magnified."""
        image = QImage(round(width * scale), round(height * scale),
                       QImage.Format.Format_ARGB32_Premultiplied)
        image.fill(Qt.GlobalColor.transparent)
        scene = self.figure.scene(forms=_PAINTED, picture=(width, height), pixel_ratio=scale)
        painter = QPainter(image)
        try:
            painter.scale(scale, scale)
            self._paint_body(painter, scene, scale)
            self._paint_over(painter, scene)
        finally:
            painter.end()
        image.setDevicePixelRatio(scale)
        return image

    def _draw_text(self, painter: QPainter, text: Mark) -> None:
        font = self.role_font(text.role)
        raised = self.role_font(TextRole.TICK_MINOR)
        metrics = self._font_metrics(text.role)
        raised_metrics = self._font_metrics(TextRole.TICK_MINOR)
        base = text.base or text.text
        base_width = metrics.horizontalAdvance(base)
        width = base_width + (raised_metrics.horizontalAdvance(text.exponent)
                              if text.exponent else 0.0)
        height = metrics.height()

        def offset(align: Align, extent: float) -> float:
            return {Align.START: 0.0, Align.MIDDLE: -extent / 2.0, Align.END: -extent}[align]

        painter.save()
        painter.translate(QPointF(text.x0, text.y0))
        painter.rotate(text.turn)
        left = offset(text.across, width)
        top = offset(text.down, height)
        painter.setPen(_qcolor(text.colour))
        painter.setFont(font)
        painter.drawText(QPointF(left, top + metrics.ascent()), base)
        if text.exponent:
            painter.setFont(raised)
            painter.drawText(QPointF(left + base_width, top + metrics.ascent() - text.rise),
                             text.exponent)
        painter.restore()

    @staticmethod
    def _blit(painter: QPainter, image) -> None:
        """An image plotcore painted into the pane's own device pixels: blitted
        onto them, and nothing about it decided here."""
        pixels = image.pixels
        height, width = pixels.shape[:2]
        picture = QImage(pixels.tobytes(), width, height, 4 * width,
                         QImage.Format.Format_RGBA8888_Premultiplied)
        r = image.rect
        painter.drawImage(QRectF(r.x, r.y, r.width, r.height), picture,
                          QRectF(0, 0, width, height))

    def _paint_mark(self, painter: QPainter, mark: Mark, area: QRectF) -> None:
        painter.save()
        if mark.clipped:
            painter.setClipRect(area)
        if mark.kind == MarkKind.TEXT:
            painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
            self._draw_text(painter, mark)
            painter.restore()
            return
        if mark.width > 0.0:
            pen = QPen(_qcolor(mark.stroke), mark.width)
            pen.setCapStyle(Qt.PenCapStyle.FlatCap)
            if mark.dashed:
                pen.setStyle(Qt.PenStyle.DashLine)
            painter.setPen(pen)
        else:
            painter.setPen(Qt.PenStyle.NoPen)
        if mark.kind == MarkKind.BOX and mark.fill_to[3] > 0.0:
            # The colour bar's ramp: from the fill at the top to fill_to at the foot.
            ramp = QLinearGradient(QPointF(mark.x0, mark.y0), QPointF(mark.x0, mark.y1))
            ramp.setColorAt(0.0, _qcolor(mark.fill))
            ramp.setColorAt(1.0, _qcolor(mark.fill_to))
            painter.setBrush(ramp)
        else:
            painter.setBrush(_qcolor(mark.fill) if mark.fill[3] > 0.0
                             else Qt.BrushStyle.NoBrush)
        if mark.kind == MarkKind.SEGMENT:
            # Crisp rather than smeared over two rows.
            painter.setRenderHint(QPainter.RenderHint.Antialiasing, False)
            painter.drawLine(QPointF(mark.x0, mark.y0), QPointF(mark.x1, mark.y1))
        elif mark.kind == MarkKind.BOX:
            # Filled to its bounds, and edged inside them.
            painter.setRenderHint(QPainter.RenderHint.Antialiasing, mark.radius > 0.0)
            box = QRectF(QPointF(mark.x0, mark.y0), QPointF(mark.x1, mark.y1))
            edge = painter.pen()
            painter.setPen(Qt.PenStyle.NoPen)
            painter.drawRoundedRect(box, mark.radius, mark.radius)
            if mark.width > 0.0:
                half = mark.width / 2.0
                radius = max(0.0, mark.radius - half)
                painter.setPen(edge)
                painter.setBrush(Qt.BrushStyle.NoBrush)
                painter.drawRoundedRect(box.adjusted(half, half, -half, -half), radius, radius)
        elif mark.kind == MarkKind.CIRCLE:
            painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
            painter.drawEllipse(QPointF(mark.x0, mark.y0), mark.radius, mark.radius)
        elif mark.kind == MarkKind.MARKER:
            painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
            filled = mark.fill[3] > 0.0
            _paint_marker(painter, mark.x0, mark.y0, mark.shape, filled, mark.radius, mark.width,
                          _qcolor(mark.fill if filled else mark.stroke))
        painter.restore()

    def _paint_body(self, painter: QPainter, scene: Scene, ratio: float = 1.0) -> None:
        """The ground, the grid and the lines: what does not move with the pointer."""
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        if scene.ground[3] > 0.0:
            painter.fillRect(QRectF(0, 0, scene.width, scene.height), _qcolor(scene.ground))
        area = QRectF(scene.area.x, scene.area.y, scene.area.width, scene.area.height)
        for mark in scene.under:
            self._paint_mark(painter, mark, area)

        painter.save()
        painter.setClipRect(area)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        # A map's image is the ground, under every area and every line.
        for line in scene.lines:
            if line.kind == LineKind.GRID and line.image is not None:
                self._blit(painter, line.image)
        # Every line's area before any line, so a line drawn over a histogram
        # reads through it: each stretch one ring, filled whole, so no seam
        # shows between its bars.
        for line in scene.lines:
            if not line.rings or line.fill[3] <= 0.0:
                continue
            path = QPainterPath()
            path.setFillRule(Qt.FillRule.WindingFill)
            for ring in line.rings:
                path.addPolygon(QPolygonF([QPointF(x, y) for x, y in ring.tolist()]))
                path.closeSubpath()
            painter.fillPath(path, _qcolor(line.fill))
        for line in scene.lines:
            # Antialiased, which on a bar's two ends is what the fraction of a
            # pixel they carry is for; its sides are on device pixels, so they
            # stay sharp and two neighbours neither blend twice nor leave a seam.
            if len(line.bars):
                corners = line.bars.reshape(-1, 4).tolist()
                painter.setPen(Qt.PenStyle.NoPen)
                painter.setBrush(_ink(line))
                painter.drawRects([QRectF(x0, y0, x1 - x0, y1 - y0) for x0, y0, x1, y1 in corners])
                painter.setBrush(Qt.BrushStyle.NoBrush)
            pen = QPen(_ink(line), line.width)
            pen.setJoinStyle(Qt.PenJoinStyle.RoundJoin)
            pen.setCapStyle(Qt.PenCapStyle.RoundCap)
            painter.setPen(pen)
            painter.setBrush(Qt.BrushStyle.NoBrush)
            for run in line.runs:
                if len(run) == 1:
                    painter.drawPoint(QPointF(run[0, 0], run[0, 1]))
                    continue
                # Qt's stroker takes seconds on an envelope once a device pixel
                # ratio turns the hairline into a wider pen, or the ratio is a
                # transform on the stroke. One device pixel, with the ratio
                # already in the coordinates, is the same line and stays quick.
                if not line.casing and _envelope(run) and (ratio != 1.0 or line.width != 1.0):
                    painter.save()
                    painter.resetTransform()
                    painter.setClipRect(QRectF(area.x() * ratio, area.y() * ratio,
                                               area.width() * ratio, area.height() * ratio))
                    painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
                    hairline = QPen(_ink(line, ratio), 1.0)
                    hairline.setJoinStyle(Qt.PenJoinStyle.RoundJoin)
                    hairline.setCapStyle(Qt.PenCapStyle.RoundCap)
                    painter.setPen(hairline)
                    painter.drawPolyline(_polygon(run * ratio))
                    painter.restore()
                else:
                    painter.drawPolyline(_polygon(run))
            if line.image is not None and line.kind != LineKind.GRID:
                # A dense scatter, in its place among the lines. A map was
                # blitted first, as the ground.
                self._blit(painter, line.image)
            if len(line.markers):
                # A scatter's markers each in a colour of their own, when they
                # have one, in the order given: the later over the earlier.
                ink = _qcolor(line.colour)
                own = len(line.marker_colours) == len(line.markers)
                for i, (x, y) in enumerate(line.markers.tolist()):
                    _paint_marker(painter, x, y, line.marker_shape, line.marker_filled,
                                  line.marker_radius, line.marker_edge,
                                  _qcolor(line.marker_colours[i]) if own else ink)
                painter.setPen(Qt.PenStyle.NoPen)
                painter.setBrush(Qt.BrushStyle.NoBrush)
        painter.restore()

    def _paint_over(self, painter: QPainter, scene: Scene) -> None:
        area = QRectF(scene.area.x, scene.area.y, scene.area.width, scene.area.height)
        for mark in scene.over:
            self._paint_mark(painter, mark, area)

    def paint_scene(self, painter: QPainter, scene: Scene, ratio: float = 1.0) -> None:
        """Paint `scene`: all a host other than this widget needs to draw a
        figure with QPainter. Every colour, width and place is the scene's."""
        self._paint_body(painter, scene, ratio)
        self._paint_over(painter, scene)

    # --- events ---------------------------------------------------------------

    def showEvent(self, event) -> None:  # noqa: N802
        super().showEvent(event)
        # A window that opens under the pointer never gets an enter. The plot
        # takes the keyboard then, so a dock's first box does not keep it.
        if not self._took_focus:
            self._took_focus = True
            self.setFocus(Qt.FocusReason.OtherFocusReason)

    def enterEvent(self, event) -> None:  # noqa: N802
        # Shift and Ctrl are this plot's gestures. They arrive only at the
        # widget that has the keyboard, so the pointer arriving is enough and
        # a click is not required first.
        self.setFocus(Qt.FocusReason.MouseFocusReason)
        super().enterEvent(event)

    def _follow_modifiers(self) -> None:
        if QApplication.mouseButtons() == Qt.MouseButton.NoButton:
            return
        at = self.mapFromGlobal(QCursor.pos())
        if not self.rect().contains(at):
            return
        self.figure.move(float(at.x()), float(at.y()),
                         _modifiers(QApplication.queryKeyboardModifiers()))
        self.update()

    @_spared
    def keyPressEvent(self, event) -> None:  # noqa: N802
        if not event.isAutoRepeat() and event.key() in _MODIFIER_KEYS:
            self._follow_modifiers()
        super().keyPressEvent(event)

    @_spared
    def keyReleaseEvent(self, event) -> None:  # noqa: N802
        if not event.isAutoRepeat() and event.key() in _MODIFIER_KEYS:
            self._follow_modifiers()
        super().keyReleaseEvent(event)

    @_spared
    def wheelEvent(self, event) -> None:  # noqa: N802
        at = event.position()
        delta = event.angleDelta()
        # Qt reports a vertical wheel with Alt held as a horizontal one.
        angle = delta.y() if delta.y() != 0 else delta.x()
        # A wheel the figure leaves to the page goes on to the widget it sits
        # in: a QScrollArea scrolls by it (the setting wheelZoom). The keys are
        # the ones actually down, not only the ones Qt heard after a click.
        held = _held(event)
        if not self.figure.takes_wheel(held):
            event.ignore()
            return
        self.figure.wheel(at.x(), at.y(), angle, held)
        event.accept()
        self.update()
        self.changed.emit()

    @_spared
    def mousePressEvent(self, event) -> None:  # noqa: N802
        button = _button(event.button())
        if button is None:
            super().mousePressEvent(event)
            return
        at = event.position()
        self.setFocus(Qt.FocusReason.MouseFocusReason)
        self.figure.press(at.x(), at.y(), button, _held(event))
        event.accept()
        self.update()

    @_spared
    def mouseMoveEvent(self, event) -> None:  # noqa: N802
        at = event.position()
        self.figure.move(at.x(), at.y(), _held(event))
        event.accept()
        self.update()
        if event.buttons() != Qt.MouseButton.NoButton:
            self.changed.emit()

    @_spared
    def mouseReleaseEvent(self, event) -> None:  # noqa: N802
        button = _button(event.button())
        if button is None:
            super().mouseReleaseEvent(event)
            return
        at = event.position()
        self.figure.release(at.x(), at.y(), button, _held(event))
        event.accept()
        self.update()
        self.changed.emit()
        self._announce_selection()

    def _announce_selection(self) -> None:
        version = self.figure.selection_version
        if version != self._selection:
            self._selection = version
            self.selection_changed.emit()

    @_spared
    def mouseDoubleClickEvent(self, event) -> None:  # noqa: N802
        button = _button(event.button())
        if button is None:
            super().mouseDoubleClickEvent(event)
            return
        at = event.position()
        self.figure.double_click(at.x(), at.y(), button)
        event.accept()
        self.update()
        self.changed.emit()
        self._announce_selection()

    @_spared
    def leaveEvent(self, event) -> None:  # noqa: N802
        self.figure.leave()
        self.update()
        super().leaveEvent(event)

