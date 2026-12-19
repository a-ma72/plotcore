// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

// The scene written as SVG, read back as a reader of the file would: its
// elements counted against what the scene paints, its text against how the
// scene aligns it, and its images decoded -- the PNG inflated here by a
// decoder of the test's own -- against the pixels the scene carries.

#include "plotcore/Figure.hpp"
#include "plotcore/Plot.hpp"
#include "plotcore/Svg.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace plotcore;

namespace {

std::size_t occurrences(std::string_view text, std::string_view what)
{
    std::size_t count = 0;
    for (std::size_t at = text.find(what); at != std::string_view::npos;
         at = text.find(what, at + what.size())) {
        ++count;
    }
    return count;
}

std::vector<double> wave(long long count, double cycles, double phase = 0.0)
{
    std::vector<double> out(static_cast<std::size_t>(count));
    for (long long i = 0; i < count; ++i) {
        out[static_cast<std::size_t>(i)] =
            std::sin(phase + cycles * 6.283185307179586 * static_cast<double>(i) /
                                 static_cast<double>(count));
    }
    return out;
}

// --- reading a PNG back, written apart from the writer ----------------------------

std::string fromBase64(std::string_view text)
{
    const auto digit = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') {
            return c - 'A';
        }
        if (c >= 'a' && c <= 'z') {
            return c - 'a' + 26;
        }
        if (c >= '0' && c <= '9') {
            return c - '0' + 52;
        }
        return c == '+' ? 62 : (c == '/' ? 63 : -1);
    };
    std::string out;
    std::uint32_t held = 0;
    int bits = 0;
    for (const char c : text) {
        const int value = digit(c);
        if (value < 0) {
            break;
        }
        held = (held << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((held >> bits) & 0xFFu));
        }
    }
    return out;
}

std::uint32_t crcBitwise(std::string_view bytes)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const char byte : bytes) {
        crc ^= static_cast<unsigned char>(byte);
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

std::uint32_t bigEndian(std::string_view bytes, std::size_t at)
{
    std::uint32_t value = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        value = (value << 8) | static_cast<unsigned char>(bytes[at + k]);
    }
    return value;
}

/// A deflate stream of blocks in the fixed code, which is all the writer
/// writes, inflated; empty where it is not one.
std::vector<std::uint8_t> inflateFixed(std::string_view data)
{
    static constexpr std::array<int, 29> lengthBase{3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                                    15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                                    67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr std::array<int, 29> lengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                     2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr std::array<int, 30> distanceBase{
        1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    std::size_t bit = 0;
    const auto take = [&](int count) {
        std::uint32_t value = 0;
        for (int k = 0; k < count; ++k, ++bit) {
            if (bit / 8 >= data.size()) {
                throw std::runtime_error("ran out");
            }
            value |= ((static_cast<unsigned char>(data[bit / 8]) >> (bit % 8)) & 1u) << k;
        }
        return value;
    };
    const auto huffman = [&](int count) {
        std::uint32_t code = 0;
        for (int k = 0; k < count; ++k) {
            code = (code << 1) | take(1);
        }
        return code;
    };
    std::vector<std::uint8_t> out;
    bool last = false;
    while (!last) {
        last = take(1) == 1;
        if (take(2) != 1) {
            return {};
        }
        for (;;) {
            // Seven bits, then an eighth, then a ninth, as the fixed code nests.
            int symbol = -1;
            std::uint32_t code = huffman(7);
            if (code <= 0x17u) {
                symbol = 256 + static_cast<int>(code);
            }
            else {
                code = (code << 1) | take(1);
                if (code >= 0x30u && code <= 0xBFu) {
                    symbol = static_cast<int>(code) - 0x30;
                }
                else if (code >= 0xC0u && code <= 0xC7u) {
                    symbol = 280 + static_cast<int>(code) - 0xC0;
                }
                else {
                    code = (code << 1) | take(1);
                    symbol = 144 + static_cast<int>(code) - 0x190;
                }
            }
            if (symbol < 256) {
                out.push_back(static_cast<std::uint8_t>(symbol));
                continue;
            }
            if (symbol == 256) {
                break;
            }
            const auto l = static_cast<std::size_t>(symbol - 257);
            const auto length = lengthBase.at(l) + static_cast<int>(take(lengthExtra.at(l)));
            const auto d = static_cast<std::size_t>(huffman(5));
            const int extra = d < 4 ? 0 : static_cast<int>(d / 2) - 1;
            const auto distance =
                static_cast<std::size_t>(distanceBase.at(d) + static_cast<int>(take(extra)));
            if (distance > out.size()) {
                return {};
            }
            for (int k = 0; k < length; ++k) {
                out.push_back(out[out.size() - distance]);
            }
        }
    }
    return out;
}

/// The pixels of the PNG in `file`, not premultiplied, with its size; and
/// whether every chunk's CRC and the stream's Adler-32 held.
struct Decoded
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    bool checked = false;
};

Decoded decodePng(std::string_view file)
{
    Decoded decoded;
    if (file.substr(0, 8) != std::string_view("\x89PNG\r\n\x1A\n", 8)) {
        return decoded;
    }
    bool checked = true;
    std::string stream;
    for (std::size_t at = 8; at + 12 <= file.size();) {
        const std::uint32_t length = bigEndian(file, at);
        const std::string_view type = file.substr(at + 4, 4);
        const std::string_view body = file.substr(at + 8, length);
        checked = checked &&
                  bigEndian(file, at + 8 + length) == crcBitwise(file.substr(at + 4, length + 4));
        if (type == "IHDR") {
            decoded.width = static_cast<int>(bigEndian(body, 0));
            decoded.height = static_cast<int>(bigEndian(body, 4));
            checked = checked && body.substr(8, 2) == std::string_view("\x08\x06", 2);
        }
        else if (type == "IDAT") {
            stream += body;
        }
        at += 12 + length;
    }
    if (stream.size() < 6 || static_cast<unsigned char>(stream[0]) != 0x78) {
        return decoded;
    }
    const std::vector<std::uint8_t> filtered =
        inflateFixed(std::string_view(stream).substr(2, stream.size() - 6));
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const std::uint8_t byte : filtered) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    checked = checked && ((b << 16) | a) == bigEndian(stream, stream.size() - 4);
    const auto stride = static_cast<std::size_t>(decoded.width) * 4;
    if (filtered.size() != static_cast<std::size_t>(decoded.height) * (stride + 1)) {
        return decoded;
    }
    for (int y = 0; y < decoded.height; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * (stride + 1);
        checked = checked && filtered[row] == 1;
        for (std::size_t k = 0; k < stride; ++k) {
            const std::uint8_t left =
                k >= 4 ? decoded.rgba[decoded.rgba.size() - 4] : std::uint8_t{0};
            decoded.rgba.push_back(static_cast<std::uint8_t>(filtered[row + 1 + k] + left));
        }
    }
    decoded.checked = checked;
    return decoded;
}

} // namespace

TEST_CASE("a scene written as SVG has an element for each run, bar, area, marker and text")
{
    Figure figure;
    figure.setSize(800, 500, 1.0);
    const std::vector<double> dense = wave(200000, 300.0);
    figure.plot().addLine(dense.data(), static_cast<long long>(dense.size()), "dense");
    const std::vector<double> x{1000.0, 50000.0, 90000.0, 150000.0, 190000.0};
    const std::vector<double> y{0.5, -0.5, 0.25, -0.25, 0.0};
    figure.plot().addPoints(x.data(), y.data(), static_cast<long long>(x.size()), "points");
    const std::vector<double> edges{0.0, 40000.0, 80000.0, 120000.0};
    const std::vector<double> counts{0.2, 0.6, 0.4};
    figure.plot().addBins(edges.data(), counts.data(), 3, "bins");
    FigureSettings settings = figure.settings();
    settings.drawing = LineDrawing::Bars;
    settings.title = "A title";
    settings.yLabel = "volts";
    settings.pointDrawing = PointDrawing::Markers;
    figure.setSettings(settings);
    LineSettings marked = figure.lineSettings(1);
    marked.marker = MarkerShape::Cross;
    figure.setLineSettings(1, marked);
    Reference rule;
    rule.kind = Reference::Kind::YRule;
    rule.y0 = 0.75;
    figure.addReference(rule);

    const Scene scene = figure.scene();
    const std::string svg = svgOf(scene, SvgOptions::of(figure.style()));
    CHECK(svg.starts_with("<?xml"));
    CHECK(svg.ends_with("</svg>\n"));
    CHECK(occurrences(svg, "<g") == occurrences(svg, "</g>"));

    std::size_t polylines = 0;
    std::size_t barPaths = 0;
    std::size_t areaPaths = 0;
    std::size_t markers = 0;
    for (const DrawnLine& line : scene.lines) {
        for (const auto& run : line.runs) {
            polylines += run.size() >= 2 ? 1 : 0;
        }
        barPaths += line.bars.empty() ? 0 : 1;
        areaPaths += line.fill.alpha > 0.0 && !line.rings.empty() ? 1 : 0;
        markers += line.markers.size();
    }
    REQUIRE(barPaths == 1);
    REQUIRE(areaPaths == 1);
    REQUIRE(markers == 5);
    CHECK(occurrences(svg, "<polyline") == polylines);
    // A cross is a path of its two bars: the bars, the area and five crosses,
    // and the legend's swatch for the scatter.
    std::size_t swatches = 0;
    for (const Mark& mark : scene.over) {
        swatches += mark.kind == Mark::Kind::Marker && mark.shape == MarkerShape::Cross ? 1 : 0;
    }
    CHECK(occurrences(svg, "<path") == barPaths + areaPaths + markers + swatches);

    // Every text, and the rule across the pane among the segments.
    std::size_t texts = 0;
    std::size_t segments = 0;
    for (const auto* marks : {&scene.under, &scene.over}) {
        for (const Mark& mark : *marks) {
            texts += mark.kind == Mark::Kind::Text ? 1 : 0;
            segments += mark.kind == Mark::Kind::Segment && mark.width > 0.0 ? 1 : 0;
        }
    }
    CHECK(occurrences(svg, "<text") == texts);
    CHECK(occurrences(svg, "<line ") == segments);
    CHECK(occurrences(svg, ">A title</text>") == 1);
}

TEST_CASE("a text is anchored as the scene aligns it and set at the figure's sizes")
{
    Figure figure;
    figure.setSize(640, 400, 1.0);
    const std::vector<double> values = wave(1000, 2.0);
    figure.plot().addLine(values.data(), 1000, "line");
    FigureSettings settings = figure.settings();
    settings.yLabel = "volts";
    settings.title = "Title";
    figure.setSettings(settings);
    FigureStyle style = figure.style();
    style.titlePixels = 21.0;
    figure.setStyle(style);

    const Scene scene = figure.scene();
    const std::string svg = svgOf(scene, SvgOptions::of(figure.style()));
    std::size_t ends = 0;
    std::size_t middles = 0;
    std::size_t turned = 0;
    for (const TextItem& text : scene.texts()) {
        ends += text.across == TextItem::Align::End ? 1 : 0;
        middles += text.across == TextItem::Align::Middle ? 1 : 0;
        turned += text.turn != 0.0 ? 1 : 0;
    }
    REQUIRE(ends > 0);
    REQUIRE(turned == 1);
    CHECK(occurrences(svg, "text-anchor=\"end\"") == ends);
    CHECK(occurrences(svg, "text-anchor=\"middle\"") == middles);
    // The axis's name runs up the side, turned about its anchor.
    CHECK(occurrences(svg, "rotate(-90)") == 1);
    CHECK(occurrences(svg, "font-size=\"21\" font-weight=\"600\"") == 1);

    SvgOptions options = SvgOptions::of(figure.style());
    options.family = "'DejaVu Sans', sans-serif";
    const std::string named = svgOf(scene, options);
    CHECK(occurrences(named, "font-family=\"&apos;DejaVu Sans&apos;, sans-serif\"") ==
          scene.texts().size());
}

TEST_CASE("a name that is no XML or no UTF-8 is written so that the document still reads")
{
    Figure figure;
    figure.setSize(640, 400, 1.0);
    const std::vector<double> values = wave(1000, 2.0);
    figure.plot().addLine(values.data(), 1000, "a<b & \"c\" \xFF\x01 \xC3\xA9");
    figure.plot().addLine(values.data(), 1000, "second");
    const std::string svg = svgOf(figure.scene());
    CHECK(occurrences(svg, ">a&lt;b &amp; &quot;c&quot; \xEF\xBF\xBD \xC3\xA9</text>") == 1);
    CHECK(svg.find('\xFF') == std::string::npos);
    CHECK(svg.find('\x01') == std::string::npos);
}

TEST_CASE("a dense scatter's image is a PNG of its pixels, and much less than its pixels")
{
    Figure figure;
    figure.setSize(800, 500, 1.0);
    std::vector<double> x(20000);
    std::vector<double> y(20000);
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double t = static_cast<double>(i) * 0.01;
        x[i] = std::cos(t) * (1.0 + 0.1 * std::sin(7.0 * t));
        y[i] = std::sin(t) * (1.0 + 0.1 * std::cos(5.0 * t));
    }
    figure.plot().addPoints(x.data(), y.data(), static_cast<long long>(x.size()), "cloud");
    FigureSettings settings = figure.settings();
    settings.pointDrawing = PointDrawing::Image;
    figure.setSettings(settings);
    const Scene scene = figure.scene();
    REQUIRE(scene.lines.size() == 1);
    REQUIRE(scene.lines[0].image.has_value());
    const PaneImage& image = *scene.lines[0].image;

    const std::string svg = svgOf(scene);
    REQUIRE(occurrences(svg, "<image") == 1);
    const std::string_view prefix = "xlink:href=\"data:image/png;base64,";
    const std::size_t from = svg.find(prefix) + prefix.size();
    const std::string png =
        fromBase64(std::string_view(svg).substr(from, svg.find('"', from) - from));
    const Decoded decoded = decodePng(png);
    CHECK(decoded.checked);
    REQUIRE(decoded.width == image.width);
    REQUIRE(decoded.height == image.height);
    REQUIRE(decoded.rgba.size() == image.rgba.size());
    // The pixels, each made straight from the premultiplied ones the scene
    // holds: a clear pixel clear, and an opaque one exactly its colour.
    std::size_t differ = 0;
    std::size_t opaque = 0;
    for (std::size_t p = 0; p < image.rgba.size(); p += 4) {
        const unsigned alpha = image.rgba[p + 3];
        if (decoded.rgba[p + 3] != alpha) {
            ++differ;
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const unsigned premultiplied =
                alpha == 0 ? 0 : (decoded.rgba[p + k] * alpha + 127) / 255;
            differ += premultiplied != image.rgba[p + k] ? 1 : 0;
        }
        opaque += alpha == 255 ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(opaque > 1000);
    // A ring of dots on a clear pane: a small part of its pixels.
    CHECK(png.size() * 10 < image.rgba.size());
}

TEST_CASE("a line coloured by its values is written in a gradient down the picture")
{
    Figure figure;
    const std::vector<double> values = wave(200, 2.0);
    figure.plot().addLine(values.data(), 200, "wave");
    figure.setSize(600.0, 300.0);
    LineSettings line = figure.lineSettings(0);
    line.valueColours = {{-0.5, Rgba::of(0.0, 0.0, 1.0)}, {0.5, Rgba::of(1.0, 0.0, 0.0)}};
    line.valueBar = true;
    figure.setLineSettings(0, line);
    const std::string text = svgOf(figure.scene());
    CHECK(occurrences(text, "gradientUnits=\"userSpaceOnUse\"") == 1);
    CHECK(occurrences(text, "stroke=\"url(#plotcore-ramp-0)\"") == 1);
    // The line's two stops, and two for each piece of the bar.
    CHECK(occurrences(text, "<stop ") >= 2 + 2);
    CHECK(occurrences(text, "plotcore-ramp-1\"") >= 1);
}
