// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "plotcore/Svg.hpp"

#include "Png.hpp"
#include "plotcore/Markers.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string_view>
#include <vector>

namespace plotcore {

SvgOptions SvgOptions::of(const FigureStyle& style)
{
    SvgOptions options;
    for (int role = 0; role < kTextRoles; ++role) {
        options.pixels[static_cast<std::size_t>(role)] =
            style.pixelsOf(static_cast<TextRole>(role));
    }
    return options;
}

namespace {

constexpr std::string_view kPane = "plotcore-pane";

/// The document as it is written.
class Writer
{
public:
    std::string out;

    void raw(std::string_view text) { out += text; }

    /// A coordinate, to a thousandth of a pixel: finer than any reader draws,
    /// and a third of the bytes of a double written whole.
    void number(double value)
    {
        // Bounded by what the buffer takes, and by what a reader does: past
        // this no renderer counts in thousandths.
        value = std::isfinite(value) ? std::clamp(value, -1e12, 1e12) : 0.0;
        char buffer[48];
        const auto written =
            std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, 3);
        std::string_view text(buffer, static_cast<std::size_t>(written.ptr - buffer));
        while (text.ends_with('0')) {
            text.remove_suffix(1);
        }
        if (text.ends_with('.')) {
            text.remove_suffix(1);
        }
        out += text == "-0" ? std::string_view("0") : text;
    }

    void point(Point at)
    {
        number(at.x());
        out += ',';
        number(at.y());
    }

    void attribute(std::string_view name, double value)
    {
        out += ' ';
        out += name;
        out += "=\"";
        number(value);
        out += '"';
    }

    void attribute(std::string_view name, std::string_view value)
    {
        out += ' ';
        out += name;
        out += "=\"";
        escaped(value);
        out += '"';
    }

    /// `paint` as `fill` or `stroke`: a colour, and its opacity where it has
    /// one, as `opacity` names it (`fill-opacity` unless it is said).
    void colour(std::string_view paint, Rgba colour, std::string_view opacity = {})
    {
        static constexpr std::string_view kHex = "0123456789abcdef";
        const auto channel = [](double value) {
            return value > 0.0 ? static_cast<unsigned>(std::lround(std::min(value, 1.0) * 255.0))
                               : 0U;
        };
        out += ' ';
        out += paint;
        out += "=\"#";
        for (const double value : {colour.red, colour.green, colour.blue}) {
            const unsigned byte = channel(value);
            out += kHex[byte >> 4];
            out += kHex[byte & 0xFu];
        }
        out += '"';
        if (colour.alpha < 1.0) {
            out += ' ';
            if (opacity.empty()) {
                out += paint;
                out += "-opacity";
            }
            else {
                out += opacity;
            }
            out += "=\"";
            number(std::max(0.0, colour.alpha));
            out += '"';
        }
    }

    /// Text as XML carries it: the five characters that mean something
    /// escaped, the controls XML forbids left out, and a byte that is no
    /// UTF-8 replaced, so that a name written by anyone leaves a document
    /// that reads.
    void escaped(std::string_view text)
    {
        std::size_t i = 0;
        while (i < text.size()) {
            const auto byte = static_cast<unsigned char>(text[i]);
            if (byte < 0x80) {
                switch (byte) {
                case '&':
                    out += "&amp;";
                    break;
                case '<':
                    out += "&lt;";
                    break;
                case '>':
                    out += "&gt;";
                    break;
                case '"':
                    out += "&quot;";
                    break;
                case '\'':
                    out += "&apos;";
                    break;
                default:
                    if (byte >= 0x20 || byte == '\t' || byte == '\n' || byte == '\r') {
                        out += static_cast<char>(byte);
                    }
                }
                ++i;
                continue;
            }
            const std::size_t length = utf8Length(text, i);
            if (length == 0) {
                out += "\xEF\xBF\xBD";
                ++i;
                continue;
            }
            out += text.substr(i, length);
            i += length;
        }
    }

private:
    /// The length of the well-formed UTF-8 sequence at `i`, or 0.
    static std::size_t utf8Length(std::string_view text, std::size_t i)
    {
        const auto at = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
        const unsigned char lead = at(i);
        std::size_t length = 0;
        std::uint32_t code = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1Fu;
        }
        else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0Fu;
        }
        else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code = lead & 0x07u;
        }
        else {
            return 0;
        }
        if (i + length > text.size()) {
            return 0;
        }
        for (std::size_t k = 1; k < length; ++k) {
            if ((at(i + k) & 0xC0u) != 0x80u) {
                return 0;
            }
            code = (code << 6) | (at(i + k) & 0x3Fu);
        }
        // Overlong, a surrogate, or past Unicode.
        const std::uint32_t least = length == 3 ? 0x800u : 0x10000u;
        if ((length > 2 && code < least) || (code >= 0xD800u && code <= 0xDFFFu) ||
            code > 0x10FFFFu) {
            return 0;
        }
        return length;
    }
};

double textOffset(TextItem::Align align, double extent)
{
    switch (align) {
    case TextItem::Align::Middle:
        return -extent / 2.0;
    case TextItem::Align::End:
        return -extent;
    case TextItem::Align::Start:
        break;
    }
    return 0.0;
}

void writeText(Writer& w, const TextItem& text, const SvgOptions& options)
{
    const std::string& base = text.base.empty() ? text.text : text.base;
    if (base.empty() && text.exponent.empty()) {
        return;
    }
    const auto slot = [](TextRole role) {
        return std::min(static_cast<std::size_t>(role), static_cast<std::size_t>(kTextRoles - 1));
    };
    const double size = options.pixels[slot(text.role)];
    // The baseline below the anchor, as a host that sets the line of type
    // from its top at the place the alignment says puts it.
    const double baseline =
        textOffset(text.down, options.lineHeight * size) + options.ascent * size;
    w.raw("<text");
    if (text.turn != 0.0) {
        // Turned about the anchor, and aligned in the turned frame.
        w.raw(" transform=\"translate(");
        w.number(text.at.x());
        w.raw(" ");
        w.number(text.at.y());
        w.raw(") rotate(");
        w.number(text.turn);
        w.raw(")\"");
        w.attribute("x", 0.0);
        w.attribute("y", baseline);
    }
    else {
        w.attribute("x", text.at.x());
        w.attribute("y", text.at.y() + baseline);
    }
    w.attribute("font-family", options.family);
    w.attribute("font-size", size);
    if (text.role == TextRole::Title) {
        w.raw(" font-weight=\"600\"");
    }
    if (text.across == TextItem::Align::Middle) {
        w.raw(" text-anchor=\"middle\"");
    }
    else if (text.across == TextItem::Align::End) {
        w.raw(" text-anchor=\"end\"");
    }
    w.colour("fill", text.colour);
    w.raw(">");
    w.escaped(base);
    if (!text.exponent.empty()) {
        // Raised by a relative shift, which keeps it in the base's chunk of
        // text, so the anchor holds the base and the exponent as one.
        w.raw("<tspan");
        w.attribute("dy", -text.raise);
        w.attribute("font-size", options.pixels[slot(TextRole::TickMinor)]);
        w.raw(">");
        w.escaped(text.exponent);
        w.raw("</tspan>");
    }
    w.raw("</text>\n");
}

/// One marker, without its paint when `own` is null: the group it is in
/// paints it.
void writeMarker(Writer& w, Point centre, const Marker& marker, const Rgba* own)
{
    const double r = marker.radius;
    const double side = r * kMarkerSquare;
    const double inset = marker.filled ? 0.0 : marker.edge / 2.0;
    const double x = centre.x();
    const double y = centre.y();
    switch (marker.shape) {
    case MarkerShape::Circle:
        w.raw("<circle");
        w.attribute("cx", x);
        w.attribute("cy", y);
        w.attribute("r", std::max(0.0, r - inset));
        break;
    case MarkerShape::Square:
        w.raw("<rect");
        w.attribute("x", x - side + inset);
        w.attribute("y", y - side + inset);
        w.attribute("width", std::max(0.0, 2.0 * (side - inset)));
        w.attribute("height", std::max(0.0, 2.0 * (side - inset)));
        break;
    case MarkerShape::Diamond: {
        // Half an edge inside a side turned 45 degrees is sqrt(2) times as far
        // along an axis.
        const double reach = (side - inset) * std::numbers::sqrt2;
        w.raw("<polygon points=\"");
        w.point(Point{x, y - reach});
        w.raw(" ");
        w.point(Point{x + reach, y});
        w.raw(" ");
        w.point(Point{x, y + reach});
        w.raw(" ");
        w.point(Point{x - reach, y});
        w.raw("\"");
        break;
    }
    case MarkerShape::Plus:
        w.raw("<path d=\"M");
        w.point(Point{x - r, y});
        w.raw("H");
        w.number(x + r);
        w.raw("M");
        w.point(Point{x, y - r});
        w.raw("V");
        w.number(y + r);
        w.raw("\"");
        break;
    case MarkerShape::Cross:
        w.raw("<path d=\"M");
        w.point(Point{x - r, y - r});
        w.raw("L");
        w.point(Point{x + r, y + r});
        w.raw("M");
        w.point(Point{x - r, y + r});
        w.raw("L");
        w.point(Point{x + r, y - r});
        w.raw("\"");
        break;
    }
    if (own != nullptr) {
        w.colour(marker.stroked() ? "stroke" : "fill", *own);
    }
    w.raw("/>\n");
}

/// The group markers of `marker` are painted in: their ink, when they share
/// one, and the edge they are stroked at.
void openMarkers(Writer& w, const Marker& marker, const Rgba* ink)
{
    w.raw("<g");
    if (marker.stroked()) {
        w.raw(" fill=\"none\"");
        if (ink != nullptr) {
            w.colour("stroke", *ink);
        }
        w.attribute("stroke-width", marker.edge);
    }
    else if (ink != nullptr) {
        w.colour("fill", *ink);
    }
    w.raw(">\n");
}

void writeImage(Writer& w, const PaneImage& image)
{
    const auto width = static_cast<std::size_t>(std::max(0, image.width));
    const auto height = static_cast<std::size_t>(std::max(0, image.height));
    if (width == 0 || height == 0 || image.rgba.size() < width * height * 4) {
        return;
    }
    // A PNG's colours are not premultiplied.
    std::vector<std::uint8_t> straight(width * height * 4);
    for (std::size_t p = 0; p < width * height; ++p) {
        const std::uint8_t* from = image.rgba.data() + 4 * p;
        std::uint8_t* to = straight.data() + 4 * p;
        const unsigned alpha = from[3];
        if (alpha == 0) {
            continue;
        }
        for (int k = 0; k < 3; ++k) {
            to[k] = static_cast<std::uint8_t>(std::min(255u, (from[k] * 255u + alpha / 2) / alpha));
        }
        to[3] = static_cast<std::uint8_t>(alpha);
    }
    const std::string png = detail::pngOf(image.width, image.height, straight);
    w.raw("<image");
    w.attribute("x", image.at.x);
    w.attribute("y", image.at.y);
    w.attribute("width", image.at.width);
    w.attribute("height", image.at.height);
    w.raw(" preserveAspectRatio=\"none\" xlink:href=\"data:image/png;base64,");
    w.raw(detail::base64Of(png));
    w.raw("\"/>\n");
}

struct Context
{
    const SvgOptions& options;
    int ramps = 0;
};

void writeMark(Writer& w, const Mark& mark, Context& context)
{
    switch (mark.kind) {
    case Mark::Kind::Text:
        writeText(w, mark.text, context.options);
        return;
    case Mark::Kind::Segment:
        if (mark.width <= 0.0) {
            return;
        }
        // Crisp rather than smeared over two rows, as the widget draws it.
        w.raw("<line");
        w.attribute("x1", mark.from.x());
        w.attribute("y1", mark.from.y());
        w.attribute("x2", mark.to.x());
        w.attribute("y2", mark.to.y());
        w.colour("stroke", mark.stroke);
        w.attribute("stroke-width", mark.width);
        if (mark.dashed) {
            w.raw(" stroke-dasharray=\"");
            w.number(4.0 * mark.width);
            w.raw(" ");
            w.number(2.0 * mark.width);
            w.raw("\"");
        }
        w.raw(" shape-rendering=\"crispEdges\"/>\n");
        return;
    case Mark::Kind::Box: {
        // Filled to its bounds, and edged inside them.
        const double x0 = std::min(mark.from.x(), mark.to.x());
        const double y0 = std::min(mark.from.y(), mark.to.y());
        const double width = std::abs(mark.to.x() - mark.from.x());
        const double height = std::abs(mark.to.y() - mark.from.y());
        const auto rect = [&](double inset, double radius) {
            w.raw("<rect");
            w.attribute("x", x0 + inset);
            w.attribute("y", y0 + inset);
            w.attribute("width", std::max(0.0, width - 2.0 * inset));
            w.attribute("height", std::max(0.0, height - 2.0 * inset));
            if (radius > 0.0) {
                w.attribute("rx", radius);
            }
            else {
                w.raw(" shape-rendering=\"crispEdges\"");
            }
        };
        if (mark.fillTo.alpha > 0.0) {
            // The colour bar's ramp: from the fill at the top to fillTo at the
            // foot.
            const std::string id = "plotcore-ramp-" + std::to_string(context.ramps++);
            w.raw("<defs><linearGradient");
            w.attribute("id", id);
            w.raw(" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"><stop offset=\"0\"");
            w.colour("stop-color", mark.fill, "stop-opacity");
            w.raw("/><stop offset=\"1\"");
            w.colour("stop-color", mark.fillTo, "stop-opacity");
            w.raw("/></linearGradient></defs>\n");
            rect(0.0, mark.radius);
            w.raw(" fill=\"url(#");
            w.raw(id);
            w.raw(")\"/>\n");
        }
        else if (mark.fill.alpha > 0.0) {
            rect(0.0, mark.radius);
            w.colour("fill", mark.fill);
            w.raw("/>\n");
        }
        if (mark.width > 0.0) {
            const double half = mark.width / 2.0;
            rect(half, std::max(0.0, mark.radius - half));
            w.raw(" fill=\"none\"");
            w.colour("stroke", mark.stroke);
            w.attribute("stroke-width", mark.width);
            w.raw("/>\n");
        }
        return;
    }
    case Mark::Kind::Circle:
        w.raw("<circle");
        w.attribute("cx", mark.from.x());
        w.attribute("cy", mark.from.y());
        w.attribute("r", mark.radius);
        if (mark.fill.alpha > 0.0) {
            w.colour("fill", mark.fill);
        }
        else {
            w.raw(" fill=\"none\"");
        }
        if (mark.width > 0.0) {
            w.colour("stroke", mark.stroke);
            w.attribute("stroke-width", mark.width);
        }
        w.raw("/>\n");
        return;
    case Mark::Kind::Marker: {
        Marker marker;
        marker.shape = mark.shape;
        marker.filled = mark.fill.alpha > 0.0;
        marker.radius = mark.radius;
        marker.edge = mark.width;
        const Rgba ink = marker.filled ? mark.fill : mark.stroke;
        openMarkers(w, marker, &ink);
        writeMarker(w, mark.from, marker, nullptr);
        w.raw("</g>\n");
        return;
    }
    }
}

void openPane(Writer& w)
{
    w.raw("<g clip-path=\"url(#");
    w.raw(kPane);
    w.raw(")\">\n");
}

/// Marks in order, what is clipped to the pane in a group clipped to it.
void writeMarks(Writer& w, const std::vector<Mark>& marks, Context& context)
{
    bool clipped = false;
    for (const Mark& mark : marks) {
        if (mark.clipped != clipped) {
            if (clipped) {
                w.raw("</g>\n");
            }
            else {
                openPane(w);
            }
            clipped = mark.clipped;
        }
        writeMark(w, mark, context);
    }
    if (clipped) {
        w.raw("</g>\n");
    }
}

void writeArea(Writer& w, const DrawnLine& line)
{
    if (line.fill.alpha <= 0.0 || (line.rings.empty() && line.area.size() < 3)) {
        return;
    }
    // Each stretch one ring, filled whole, so no seam shows between its bars;
    // a scene without rings has the same area as triangles.
    w.raw("<path d=\"");
    if (!line.rings.empty()) {
        for (const std::vector<Point>& ring : line.rings) {
            for (std::size_t i = 0; i < ring.size(); ++i) {
                w.raw(i == 0 ? "M" : "L");
                w.point(ring[i]);
            }
            w.raw("Z");
        }
    }
    else {
        for (std::size_t i = 0; i + 2 < line.area.size(); i += 3) {
            w.raw("M");
            w.point(line.area[i]);
            w.raw("L");
            w.point(line.area[i + 1]);
            w.raw("L");
            w.point(line.area[i + 2]);
            w.raw("Z");
        }
    }
    w.raw("\"");
    w.colour("fill", line.fill);
    w.raw("/>\n");
}

/// What a line is painted in as `name`: its colour, or the gradient `ramp` of
/// its shades.
void writeInk(Writer& w, std::string_view name, const DrawnLine& line, const std::string& ramp)
{
    if (ramp.empty()) {
        w.colour(name, line.colour);
        return;
    }
    w.raw(" ");
    w.raw(name);
    w.raw("=\"url(#");
    w.raw(ramp);
    w.raw(")\"");
}

void writeLine(Writer& w, const DrawnLine& line, Context& context)
{
    std::string ramp;
    if (!line.shades.empty()) {
        // Where its colours are in the picture, whatever is painted in them.
        ramp = "plotcore-ramp-" + std::to_string(context.ramps++);
        const double from = line.shades.front().at;
        const double length = std::max(line.shades.back().at - from, 1e-9);
        w.raw("<defs><linearGradient gradientUnits=\"userSpaceOnUse\"");
        w.attribute("id", ramp);
        w.attribute("x1", line.shadesAcross ? from : 0.0);
        w.attribute("y1", line.shadesAcross ? 0.0 : from);
        w.attribute("x2", line.shadesAcross ? from + length : 0.0);
        w.attribute("y2", line.shadesAcross ? 0.0 : from + length);
        w.raw(">");
        for (const Shade& shade : line.shades) {
            w.raw("<stop");
            w.attribute("offset", (shade.at - from) / length);
            w.colour("stop-color", shade.colour, "stop-opacity");
            w.raw("/>");
        }
        w.raw("</linearGradient></defs>\n");
    }
    if (line.bars.size() >= 2) {
        // Two corners a bar, which do not overlap: one path, filled once.
        w.raw("<path d=\"");
        for (std::size_t c = 0; c + 1 < line.bars.size(); c += 2) {
            w.raw("M");
            w.point(line.bars[c]);
            w.raw("H");
            w.number(line.bars[c + 1].x());
            w.raw("V");
            w.number(line.bars[c + 1].y());
            w.raw("H");
            w.number(line.bars[c].x());
            w.raw("Z");
        }
        w.raw("\"");
        writeInk(w, "fill", line, ramp);
        w.raw("/>\n");
    }
    bool strokes = false;
    for (const std::vector<Point>& run : line.runs) {
        if (run.size() < 2) {
            continue;
        }
        if (!strokes) {
            w.raw("<g fill=\"none\"");
            writeInk(w, "stroke", line, ramp);
            w.attribute("stroke-width", line.width);
            w.raw(" stroke-linejoin=\"round\" stroke-linecap=\"round\">\n");
            strokes = true;
        }
        w.raw("<polyline points=\"");
        for (std::size_t i = 0; i < run.size(); ++i) {
            if (i > 0) {
                w.raw(" ");
            }
            w.point(run[i]);
        }
        w.raw("\"/>\n");
    }
    if (strokes) {
        w.raw("</g>\n");
    }
    for (const std::vector<Point>& run : line.runs) {
        if (run.size() == 1) {
            // A sample alone, as a pen with round caps draws a point: a dot as
            // wide as the line.
            w.raw("<circle");
            w.attribute("cx", run.front().x());
            w.attribute("cy", run.front().y());
            w.attribute("r", line.width / 2.0);
            writeInk(w, "fill", line, ramp);
            w.raw("/>\n");
        }
    }
    if (line.kind != LineKind::Grid && line.image.has_value()) {
        // A dense scatter, in its place among the lines.
        writeImage(w, *line.image);
    }
    if (!line.markers.empty()) {
        // A scatter's markers each in a colour of their own, when they have
        // one, in the order given: the later over the earlier.
        Marker marker;
        marker.shape = line.markerShape;
        marker.filled = line.markerFilled;
        marker.radius = line.markerRadius;
        marker.edge = line.markerEdge;
        const bool own = line.markerColours.size() == line.markers.size();
        openMarkers(w, marker, own ? nullptr : &line.colour);
        for (std::size_t i = 0; i < line.markers.size(); ++i) {
            writeMarker(w, line.markers[i], marker, own ? &line.markerColours[i] : nullptr);
        }
        w.raw("</g>\n");
    }
}

} // namespace

std::string svgOf(const Scene& scene, const SvgOptions& options)
{
    Writer w;
    w.raw("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
          "<svg xmlns=\"http://www.w3.org/2000/svg\" "
          "xmlns:xlink=\"http://www.w3.org/1999/xlink\" version=\"1.1\"");
    w.attribute("width", scene.width);
    w.attribute("height", scene.height);
    w.raw(" viewBox=\"0 0 ");
    w.number(scene.width);
    w.raw(" ");
    w.number(scene.height);
    w.raw("\">\n<defs><clipPath");
    w.attribute("id", kPane);
    w.raw("><rect");
    w.attribute("x", scene.area.x);
    w.attribute("y", scene.area.y);
    w.attribute("width", scene.area.width);
    w.attribute("height", scene.area.height);
    w.raw("/></clipPath></defs>\n");
    if (scene.ground.alpha > 0.0) {
        w.raw("<rect");
        w.attribute("width", scene.width);
        w.attribute("height", scene.height);
        w.colour("fill", scene.ground);
        w.raw("/>\n");
    }

    Context context{options};
    writeMarks(w, scene.under, context);
    if (!scene.lines.empty()) {
        // The lines, inside the pane: every map's image, the ground the rest
        // is drawn on; every area, under every line; then every line.
        openPane(w);
        for (const DrawnLine& line : scene.lines) {
            if (line.kind == LineKind::Grid && line.image.has_value()) {
                writeImage(w, *line.image);
            }
        }
        for (const DrawnLine& line : scene.lines) {
            writeArea(w, line);
        }
        for (const DrawnLine& line : scene.lines) {
            writeLine(w, line, context);
        }
        w.raw("</g>\n");
    }
    writeMarks(w, scene.over, context);
    w.raw("</svg>\n");
    return std::move(w.out);
}

} // namespace plotcore
