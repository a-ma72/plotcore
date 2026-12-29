// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "plotcore/qt/PlotWidget.hpp"

#include <QCursor>
#include <QEnterEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace plotcore::qt {
namespace {

QColor qcolor(const Rgba& colour)
{
    return QColor::fromRgbF(static_cast<float>(colour.red), static_cast<float>(colour.green),
                            static_cast<float>(colour.blue), static_cast<float>(colour.alpha));
}

QPointF qpoint(const Point& point);

/// What a line is painted in: its colour, or its colours by height.
QBrush inkOf(const DrawnLine& line)
{
    if (line.shades.empty()) {
        return QBrush(qcolor(line.colour));
    }
    const double from = line.shades.front().at;
    const double length = line.shades.back().at - from;
    if (!(length > 0.0)) {
        return QBrush(qcolor(line.shades.front().colour));
    }
    QLinearGradient ramp(line.shadesAcross ? QPointF(from, 0.0) : QPointF(0.0, from),
                         line.shadesAcross ? QPointF(from + length, 0.0)
                                           : QPointF(0.0, from + length));
    for (const Shade& shade : line.shades) {
        ramp.setColorAt(std::clamp((shade.at - from) / length, 0.0, 1.0), qcolor(shade.colour));
    }
    return QBrush(ramp);
}

QPointF qpoint(const Point& point)
{
    return {point.x(), point.y()};
}

/// One marker, as Markers.hpp says: an area in `ink`, or a band or bars `edge`
/// wide inside its outline. The painter's pen and brush are its own after.
void paintMarker(QPainter& painter, const QPointF& centre, const Marker& marker, const QColor& ink)
{
    const double r = marker.radius;
    const double e = marker.edge;
    const double side = r * kMarkerSquare;
    const double inset = marker.filled ? 0.0 : e / 2.0;
    if (marker.stroked()) {
        QPen bar(ink, e);
        bar.setCapStyle(Qt::FlatCap);
        bar.setJoinStyle(Qt::MiterJoin);
        painter.setPen(bar);
        painter.setBrush(Qt::NoBrush);
    }
    else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
    }
    switch (marker.shape) {
    case MarkerShape::Circle:
        painter.drawEllipse(centre, r - inset, r - inset);
        break;
    case MarkerShape::Square:
        painter.drawRect(QRectF(centre.x() - side + inset, centre.y() - side + inset,
                                2.0 * (side - inset), 2.0 * (side - inset)));
        break;
    case MarkerShape::Diamond: {
        // Half an edge inside a side turned 45 degrees is sqrt(2) times as far
        // along an axis.
        const double reach = (side - inset) * std::numbers::sqrt2;
        const QPointF corners[] = {centre + QPointF(0.0, -reach), centre + QPointF(reach, 0.0),
                                   centre + QPointF(0.0, reach), centre + QPointF(-reach, 0.0)};
        painter.drawPolygon(corners, 4);
        break;
    }
    case MarkerShape::Plus:
        painter.drawLine(centre - QPointF(r, 0.0), centre + QPointF(r, 0.0));
        painter.drawLine(centre - QPointF(0.0, r), centre + QPointF(0.0, r));
        break;
    case MarkerShape::Cross:
        painter.drawLine(centre - QPointF(r, r), centre + QPointF(r, r));
        painter.drawLine(centre + QPointF(-r, r), centre + QPointF(r, -r));
        break;
    }
}

Modifiers modifiersOf(Qt::KeyboardModifiers keys)
{
    // The event carries the modifiers Qt last heard. A Shift held down before
    // this widget had the keyboard is not among them, so a gesture would
    // ignore it until a click gave the plot the focus. The platform is asked
    // as well, which is the keys actually down.
    keys |= QGuiApplication::queryKeyboardModifiers();
    return Modifiers{keys.testFlag(Qt::ShiftModifier), keys.testFlag(Qt::ControlModifier),
                     keys.testFlag(Qt::AltModifier)};
}

std::optional<Button> buttonOf(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton:
        return Button::Left;
    case Qt::MiddleButton:
        return Button::Middle;
    case Qt::RightButton:
        return Button::Right;
    default:
        return std::nullopt;
    }
}

std::size_t slot(TextRole role)
{
    return static_cast<std::size_t>(role);
}

} // namespace

PlotWidget::PlotWidget(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::WheelFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(160, 120);
    applyMeasure();
}

void PlotWidget::setRoleFont(TextRole role, const QFont& font)
{
    fonts_[slot(role)] = font;
    fontSet_[slot(role)] = true;
    applyMeasure();
    update();
}

QFont PlotWidget::roleFont(TextRole role) const
{
    if (fontSet_[slot(role)]) {
        return fonts_[slot(role)];
    }
    QFont font = this->font();
    font.setPixelSize(std::max(1, static_cast<int>(std::lround(figure_.style().pixelsOf(role)))));
    if (role == TextRole::Title) {
        font.setWeight(QFont::DemiBold);
    }
    return font;
}

void PlotWidget::applyMeasure()
{
    // Read the fonts when asked rather than captured now, so a font changed
    // later is the one the next frame is laid out in.
    TextMeasure measure;
    measure.width = [this](const std::string& text, TextRole role) {
        return QFontMetricsF(roleFont(role)).horizontalAdvance(QString::fromStdString(text));
    };
    measure.height = [this](TextRole role) { return QFontMetricsF(roleFont(role)).height(); };
    measure.digits = [this](TextRole role) {
        return QFontMetricsF(roleFont(role)).tightBoundingRect(QStringLiteral("0")).height();
    };
    figure_.setMeasure(std::move(measure));
}

void PlotWidget::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::FontChange) {
        update();
    }
    QWidget::changeEvent(event);
}

void PlotWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // A window that opens under the pointer never gets an enter. The plot
    // takes the keyboard then, so a dock's first box does not keep it.
    if (!tookFocus_) {
        tookFocus_ = true;
        setFocus(Qt::OtherFocusReason);
    }
}

void PlotWidget::enterEvent(QEnterEvent* event)
{
    // Shift and Ctrl are this plot's gestures. They arrive only at the widget
    // that has the keyboard, so the pointer arriving is enough and a click is
    // not required first.
    setFocus(Qt::MouseFocusReason);
    QWidget::enterEvent(event);
}

void PlotWidget::followModifiers()
{
    if (QGuiApplication::mouseButtons() == Qt::NoButton) {
        return;
    }
    const QPoint at = mapFromGlobal(QCursor::pos());
    if (!rect().contains(at)) {
        return;
    }
    figure_.move(at.x(), at.y(), modifiersOf(QGuiApplication::queryKeyboardModifiers()));
    update();
}

void PlotWidget::keyPressEvent(QKeyEvent* event)
{
    const int key = event->key();
    if (!event->isAutoRepeat() &&
        (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt)) {
        followModifiers();
    }
    QWidget::keyPressEvent(event);
}

void PlotWidget::keyReleaseEvent(QKeyEvent* event)
{
    const int key = event->key();
    if (!event->isAutoRepeat() &&
        (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt)) {
        followModifiers();
    }
    QWidget::keyReleaseEvent(event);
}

void PlotWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    update();
}

void PlotWidget::paintEvent(QPaintEvent*)
{
    try {
        figure_.setSize(width(), height(), devicePixelRatioF());
        scene_ = figure_.scene();
    }
    catch (...) {
        // An exception out of an event handler ends the process. With no memory
        // for a frame, or a reader of the host's that threw, the last one stands.
    }
    QPainter painter(this);
    paintScene(painter, scene_);
}

QImage PlotWidget::render(QSize size, double scale)
{
    const double width = std::max(1, size.width());
    const double height = std::max(1, size.height());
    QImage image(static_cast<int>(std::lround(width * scale)),
                 static_cast<int>(std::lround(height * scale)),
                 QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    // Laid out at the size asked for, as a picture: the pane goes on being the
    // pane, and the lines are asked for nothing on the picture's account.
    SceneRequest request;
    request.picture = true;
    request.width = width;
    request.height = height;
    request.pixelRatio = scale;
    const Scene picture = figure_.scene(request);
    {
        QPainter painter(&image);
        paintScene(painter, picture);
    }
    return image;
}

void PlotWidget::drawText(QPainter& painter, const TextItem& text) const
{
    const QFont font = roleFont(text.role);
    const QFont raised = roleFont(TextRole::TickMinor);
    const QFontMetricsF metrics(font);
    const QFontMetricsF raisedMetrics(raised);
    const QString base = QString::fromStdString(text.base.empty() ? text.text : text.base);
    const QString exponent = QString::fromStdString(text.exponent);
    const double baseWidth = metrics.horizontalAdvance(base);
    const double width =
        baseWidth + (exponent.isEmpty() ? 0.0 : raisedMetrics.horizontalAdvance(exponent));
    const double height = metrics.height();

    const auto offset = [](TextItem::Align align, double extent) {
        switch (align) {
        case TextItem::Align::Middle:
            return -extent / 2.0;
        case TextItem::Align::End:
            return -extent;
        case TextItem::Align::Start:
            break;
        }
        return 0.0;
    };

    painter.save();
    painter.translate(qpoint(text.at));
    painter.rotate(text.turn);
    const double left = offset(text.across, width);
    const double top = offset(text.down, height);
    painter.setPen(qcolor(text.colour));
    painter.setFont(font);
    painter.drawText(QPointF(left, top + metrics.ascent()), base);
    if (!exponent.isEmpty()) {
        painter.setFont(raised);
        painter.drawText(QPointF(left + baseWidth, top + metrics.ascent() - text.raise), exponent);
    }
    painter.restore();
}

void PlotWidget::paintMark(QPainter& painter, const Mark& mark, const QRectF& area) const
{
    painter.save();
    if (mark.clipped) {
        painter.setClipRect(area);
    }
    if (mark.kind == Mark::Kind::Text) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        drawText(painter, mark.text);
        painter.restore();
        return;
    }
    if (mark.width > 0.0) {
        QPen pen(qcolor(mark.stroke), mark.width);
        pen.setCapStyle(Qt::FlatCap);
        if (mark.dashed) {
            pen.setStyle(Qt::DashLine);
        }
        painter.setPen(pen);
    }
    else {
        painter.setPen(Qt::NoPen);
    }
    if (mark.kind == Mark::Kind::Box && mark.fillTo.alpha > 0.0) {
        // The colour bar's ramp: from the fill at the top to fillTo at the foot.
        QLinearGradient ramp(qpoint(mark.from), QPointF(mark.from.x(), mark.to.y()));
        ramp.setColorAt(0.0, qcolor(mark.fill));
        ramp.setColorAt(1.0, qcolor(mark.fillTo));
        painter.setBrush(QBrush(ramp));
    }
    else {
        painter.setBrush(mark.fill.alpha > 0.0 ? QBrush(qcolor(mark.fill)) : QBrush(Qt::NoBrush));
    }
    switch (mark.kind) {
    case Mark::Kind::Segment:
        // Crisp rather than smeared over two rows.
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.drawLine(qpoint(mark.from), qpoint(mark.to));
        break;
    case Mark::Kind::Box: {
        // Filled to its bounds, and edged inside them.
        const QRectF box(qpoint(mark.from), qpoint(mark.to));
        painter.setRenderHint(QPainter::Antialiasing, mark.radius > 0.0);
        const QPen edge = painter.pen();
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(box, mark.radius, mark.radius);
        if (mark.width > 0.0) {
            const double half = mark.width / 2.0;
            const double radius = std::max(0.0, mark.radius - half);
            painter.setPen(edge);
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(box.adjusted(half, half, -half, -half), radius, radius);
        }
        break;
    }
    case Mark::Kind::Circle:
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.drawEllipse(qpoint(mark.from), mark.radius, mark.radius);
        break;
    case Mark::Kind::Marker: {
        painter.setRenderHint(QPainter::Antialiasing, true);
        Marker marker;
        marker.shape = mark.shape;
        marker.filled = mark.fill.alpha > 0.0;
        marker.radius = mark.radius;
        marker.edge = mark.width;
        paintMarker(painter, qpoint(mark.from), marker,
                    qcolor(marker.filled ? mark.fill : mark.stroke));
        break;
    }
    case Mark::Kind::Text:
        break;
    }
    painter.restore();
}

void PlotWidget::paintScene(QPainter& painter, const Scene& scene) const
{
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (scene.ground.alpha > 0.0) {
        painter.fillRect(QRectF(0, 0, scene.width, scene.height), qcolor(scene.ground));
    }
    const QRectF area(scene.area.x, scene.area.y, scene.area.width, scene.area.height);
    for (const Mark& mark : scene.under) {
        paintMark(painter, mark, area);
    }

    // The lines, inside the pane: a run drawn past either end is clipped here
    // as the viewer's item clips it.
    painter.save();
    painter.setClipRect(area);
    painter.setRenderHint(QPainter::Antialiasing, true);
    // A map's image is the ground, under every area and every line.
    const auto blit = [&painter](const PaneImage& image) {
        // Painted by plotcore into the pane's own device pixels: blitted onto
        // them, and nothing about it decided here.
        const QImage pixels(image.rgba.data(), image.width, image.height, 4 * image.width,
                            QImage::Format_RGBA8888_Premultiplied);
        painter.drawImage(QRectF(image.at.x, image.at.y, image.at.width, image.at.height), pixels,
                          QRectF(0, 0, image.width, image.height));
    };
    for (const DrawnLine& line : scene.lines) {
        if (line.kind == LineKind::Grid && line.image.has_value() && !line.image->rgba.empty()) {
            blit(*line.image);
        }
    }
    // Every line's area before any line, so a line drawn over a histogram
    // reads through it: each stretch one ring, filled whole, so no seam shows
    // between its bars.
    for (const DrawnLine& line : scene.lines) {
        if (line.rings.empty() || line.fill.alpha <= 0.0) {
            continue;
        }
        QPainterPath path;
        path.setFillRule(Qt::WindingFill);
        for (const std::vector<Point>& ring : line.rings) {
            QPolygonF polygon;
            polygon.reserve(static_cast<qsizetype>(ring.size()));
            for (const Point& point : ring) {
                polygon.append(qpoint(point));
            }
            path.addPolygon(polygon);
            path.closeSubpath();
        }
        painter.fillPath(path, qcolor(line.fill));
    }
    for (const DrawnLine& line : scene.lines) {
        // Antialiased, which on a bar's two ends is what the fraction of a pixel
        // they carry is for; its sides are on device pixels, so they stay sharp
        // and two neighbours neither blend twice nor leave a seam.
        if (!line.bars.empty()) {
            std::vector<QRectF> bars;
            bars.reserve(line.bars.size() / 2);
            for (std::size_t c = 0; c + 1 < line.bars.size(); c += 2) {
                bars.emplace_back(qpoint(line.bars[c]), qpoint(line.bars[c + 1]));
            }
            painter.setPen(Qt::NoPen);
            painter.setBrush(inkOf(line));
            painter.drawRects(bars.data(), static_cast<int>(bars.size()));
            painter.setBrush(Qt::NoBrush);
        }
        QPen pen(inkOf(line), line.width);
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setCapStyle(Qt::RoundCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        for (const std::vector<Point>& run : line.runs) {
            if (run.size() == 1) {
                painter.drawPoint(qpoint(run.front()));
                continue;
            }
            QPolygonF polygon;
            polygon.reserve(static_cast<qsizetype>(run.size()));
            for (const Point& point : run) {
                polygon.append(qpoint(point));
            }
            painter.drawPolyline(polygon);
        }
        if (line.kind != LineKind::Grid && line.image.has_value() && !line.image->rgba.empty()) {
            // A dense scatter, in its place among the lines.
            blit(*line.image);
        }
        if (!line.markers.empty()) {
            // A scatter's markers each in a colour of their own, when they have
            // one, in the order given: the later over the earlier.
            const bool own = line.markerColours.size() == line.markers.size();
            Marker marker;
            marker.shape = line.markerShape;
            marker.filled = line.markerFilled;
            marker.radius = line.markerRadius;
            marker.edge = line.markerEdge;
            const QColor ink = qcolor(line.colour);
            for (std::size_t i = 0; i < line.markers.size(); ++i) {
                paintMarker(painter, qpoint(line.markers[i]), marker,
                            own ? qcolor(line.markerColours[i]) : ink);
            }
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::NoBrush);
        }
    }
    painter.restore();

    for (const Mark& mark : scene.over) {
        paintMark(painter, mark, area);
    }
}

void PlotWidget::wheelEvent(QWheelEvent* event)
{
    const QPointF at = event->position();
    // Qt reports a vertical wheel with Alt held as a horizontal one.
    const QPoint delta = event->angleDelta();
    const double angle = delta.y() != 0 ? delta.y() : delta.x();
    // A wheel the figure leaves to the page goes on to the widget it sits in:
    // a QScrollArea scrolls by it (the setting wheelZoom).
    if (!figure_.takesWheel(modifiersOf(event->modifiers()))) {
        event->ignore();
        return;
    }
    figure_.wheel(at.x(), at.y(), angle, modifiersOf(event->modifiers()));
    event->accept();
    update();
    emit changed();
}

void PlotWidget::mousePressEvent(QMouseEvent* event)
{
    const std::optional<Button> button = buttonOf(event->button());
    if (!button.has_value()) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QPointF at = event->position();
    setFocus(Qt::MouseFocusReason);
    figure_.press(at.x(), at.y(), *button, modifiersOf(event->modifiers()));
    event->accept();
    update();
}

void PlotWidget::mouseMoveEvent(QMouseEvent* event)
{
    const QPointF at = event->position();
    figure_.move(at.x(), at.y(), modifiersOf(event->modifiers()));
    event->accept();
    update();
    if (event->buttons() != Qt::NoButton) {
        emit changed();
    }
}

void PlotWidget::mouseReleaseEvent(QMouseEvent* event)
{
    const std::optional<Button> button = buttonOf(event->button());
    if (!button.has_value()) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const QPointF at = event->position();
    figure_.release(at.x(), at.y(), *button, modifiersOf(event->modifiers()));
    event->accept();
    update();
    emit changed();
    announceSelection();
}

void PlotWidget::announceSelection()
{
    if (figure_.selectionVersion() != selection_) {
        selection_ = figure_.selectionVersion();
        emit selectionChanged();
    }
}

void PlotWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    const std::optional<Button> button = buttonOf(event->button());
    if (!button.has_value()) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    const QPointF at = event->position();
    figure_.doubleClick(at.x(), at.y(), *button);
    event->accept();
    update();
    emit changed();
    announceSelection();
}

void PlotWidget::leaveEvent(QEvent* event)
{
    figure_.leave();
    update();
    QWidget::leaveEvent(event);
}

} // namespace plotcore::qt
