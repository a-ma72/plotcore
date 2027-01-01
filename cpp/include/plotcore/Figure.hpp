// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-FileCopyrightText: 2026 Andreas Martin
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// A whole plot: the lines, the view onto them, what the reader has chosen, and
// the picture all of that makes.
//
// What the viewer spreads across DatasetPlot, PlotSurface.qml, PlotFrame.qml
// and PlotItem, in one object a host can drive without knowing any of them.
// The host does three things and nothing else: it hands over the pane's size
// and how to measure text, it forwards the pointer and the wheel, and it
// paints the Scene that comes back -- the lines, and the marks to paint
// around them in order, in pane pixels with y down. Every decision between
// those is plotcore's, so a plot drawn from Qt, from Python and from Rust is
// the same plot: the same ticks at the same places, the same gestures moving
// the same windows, the same line in the same colour (golden/ holds the three
// to one another).
//
// The viewer's rules hold here as they do there, because the arithmetic is the
// viewer's -- Ticks.hpp and Camera.hpp are PlotFrame's and PlotSurface's,
// held to them by tst_plotcore_parity.qml. Three things are this file's own,
// all of them from #30, all of them about a line rather than the axes:
//
// - **A line may be moved and scaled on its axis** (LineSettings::scale and
//   shift): its window is the common window's share of a window of its own,
//   so one gesture still moves every line and a moved line stays moved.
// - **Lines may be stacked**, each in an equal band of the pane: the same
//   arithmetic, with the scale and shift that put each line's own extent in
//   its band.
// - **A line may carry a time of its own** (Plot::setLineTime), against the
//   one x axis every line shares.
//
// A scatter is a line of another kind -- points given by an x and a y each,
// drawn as dots -- and everything above holds for it as it holds for a line:
// it is moved, scaled, stacked, coloured, named and hidden as one, and it may
// share the pane with lines. Three things are a scatter's own. Its points may
// each be coloured, by a value through the colour axis -- a third axis, drawn
// as a bar right of the pane -- or by a colour of their own. They may be
// selected, by a click or a band, and a selection is drawn over the rest. And
// a scatter of millions is drawn as an image of the pane, from the points its
// tree says are on top (Scatter.hpp), rather than as a dot a point for the
// host to paint.
//
// A line on an axis of its own, or stacked, is numbered beside the pane in
// its colour, as the viewer draws a separate axis -- and, as there, only while
// a second line is drawn. A line that is only moved or scaled is not: it is a
// reading in the common axis's units, the crosshair reads it in its own, and
// an axis appearing beside the pane on the first pixel of a drag would widen
// the gutter and move every x under the pointer that is dragging.

#include "plotcore/Camera.hpp"
#include "plotcore/LineSource.hpp"
#include "plotcore/Markers.hpp"
#include "plotcore/Palettes.hpp"
#include "plotcore/Plot.hpp"
#include "plotcore/Projection.hpp"
#include "plotcore/Ticks.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace plotcore {

/// The faces text is set in. A host maps each to a font.
enum class TextRole
{
    /// A number on an axis: Theme.readout.
    Tick,
    /// A raised exponent, and a digit between two numbers: Theme.readoutMinor.
    TickMinor,
    /// The title over the pane: Theme.bodyStrong.
    Title,
    /// An axis's name: Theme.bodySmall.
    AxisName,
    /// A line's name in the legend: Theme.monoSmall.
    Legend,
    /// What is said in passing: the legend's count of the lines it leaves
    /// out. Theme.micro.
    Note,
};

/// How a host measures text. All are in pane pixels.
struct TextMeasure
{
    std::function<double(const std::string& text, TextRole role)> width;
    /// The height of a line of type in `role`.
    std::function<double(TextRole role)> height;
    /// How tall a digit is in `role`: less than a line, which has room over
    /// and under it for letters that no number has. It says how close the
    /// numbers up an axis can be. One that does not know it leaves it out, and
    /// it is taken for three fifths of the line.
    std::function<double(TextRole role)> digits = {};
};

/// What the frame is laid out with: Theme's numbers, as a host's own. The
/// defaults are the viewer's, so a figure laid out by any host is the picture
/// the viewer draws.
struct FigureStyle
{
    /// The faces' sizes: Theme.readout, readoutMinor, bodyStrong, bodySmall,
    /// monoSmall and micro.
    double tickPixels = 10.0;
    double tickMinorPixels = 8.0;
    double titlePixels = 14.0;
    double axisNamePixels = 13.0;
    double legendPixels = 12.0;
    double notePixels = 10.0;
    double gapXS = 2.0;
    double gapS = 6.0;
    double gapM = 8.0;
    double gapL = 12.0;
    double s3 = 4.0;
    double s9 = 24.0;
    /// The inset where the axis labels live, on the side of a y label: a
    /// number of several digits written sideways-on to the axis, where an x
    /// label is a column index under it (Theme.plotLabelMargin).
    double labelMargin = 32.0;
    /// Theme.borderWidthAccent, and the hairline every rule is drawn at.
    double accentWidth = 2.0;
    double ruleWidth = 1.0;
    double tickLength = 4.0;
    /// How far an exponent on a logarithmic axis sits above the line of the
    /// number it raises: the `3` of `10³` (Theme.plotExponentRaise).
    ///
    /// matplotlib's mathtext puts a superscript's baseline at a little under
    /// half the height of the type it raises. The tick face is ten pixels,
    /// and four is that on the spacing ladder -- enough that the exponent
    /// reads as raised rather than as a smaller digit beside the power, and
    /// not so much that it leaves the line of type the gutter was measured
    /// for.
    double exponentRaise = 4.0;
    /// A line is a hairline like every other stroke in the viewer's design;
    /// the marker is the smallest dot that still reads as one
    /// (Theme.plotLineWidth, plotMarkerSize).
    double lineWidth = 1.0;
    double markerSize = 4.0;
    /// A dashed line's dash and the gap after it, and a dotted line's gap,
    /// in pane pixels along the line.
    double dashLength = 6.0;
    double dashGap = 4.0;
    double dotGap = 3.0;
    /// How strongly a histogram's bars are filled, as a fraction of its
    /// colour's: enough to read as an area, little enough that a line drawn
    /// over them reads through.
    double binFill = 0.35;
    /// ...and a band, which is read through rather than read: lighter, so the
    /// lines drawn over it and a band inside another both show.
    double bandFill = 0.25;
    /// Theme.radiusS: the corners of a veil.
    double radius = 2.0;
    /// How much of the pane a pointer covers, down and to the right of its
    /// hotspot (Theme.pointerSize): what the band's numbers stay off.
    ///
    /// Not a measurement a host can make: the cursor belongs to the window
    /// system and its size is the reader's own setting. This is the common
    /// one -- a 24-pixel arrow whose hotspot is its tip -- and it exists so
    /// that a readout which follows the pointer can be drawn beside it rather
    /// than underneath it. Wrong by a few pixels on a reader who has scaled
    /// their cursor up; wrong by the whole of it if nothing tries.
    double pointerSize = 24.0;
    /// How wide a reference's label may be where it is set as a tag and says
    /// nothing of its own (Reference::labelWidth): longer, it is cut.
    double tagWidth = 200.0;
    /// The legend's swatch: a stroke of line, not a block of colour, because
    /// what it stands for is a stroke (Theme.plotLegendSwatch).
    double legendSwatch = 12.0;
    /// How wide the bar is that shows the colours of a line coloured by its
    /// values, beside its axis: a ramp has to be wide enough to be a colour.
    double valueBarWidth = 6.0;
    /// How many lines the legend on the plot names before it stops and says
    /// how many are left (Theme.plotLegendRows). A plot of ten thousand lines
    /// has a legend ten thousand rows tall, which is not a legend -- it is the
    /// picture replaced by a list of what is in it. Twelve is about a third of
    /// a pane at the viewer's row height, which is as much of the drawing as
    /// a caption may take.
    ///
    /// Nought is as many as fit: in legendHeight, or in the pane.
    int legendRows = 12;
    /// How much of the pane's width the legend may take across, and with
    /// legendReach, of the figure's instead, up to the pane's right edge --
    /// reaching left over the gutter of the axes of lines of their own when
    /// the pane is narrow, as a host with names like `run_0001 [m]` wants.
    double legendWidth = 0.5;
    bool legendReach = false;
    /// How much of the pane's height it may take down, its rows cut to what
    /// fits and the rest counted; nought is as tall as its rows.
    double legendHeight = 0.0;
    /// Whether a name cut to fit keeps a trailing ` [units]` whole, cutting
    /// the rest of it in the middle -- unless the units alone would take half
    /// the room.
    bool legendUnits = false;
    /// How far the pointer travels, across or down, before a press becomes a
    /// drag: QStyleHints::startDragDistance, which a host sets from its
    /// platform. A band is drawn, and the crosshair put away for it, only
    /// once a right press has gone that far -- as the viewer's DragHandler
    /// waits for the platform's threshold before it is a band at all.
    double dragDistance = 10.0;
    int tickTarget = 8;
    /// How much finer the dense grid is than the numbered ticks
    /// (Theme.plotGridDenseFactor). Four, which after niceStep's rounding to
    /// 1, 2 or 5 is usually five minor rules between two labels and sometimes
    /// two. It is the one quantity that decides what "dense" means, and both
    /// axes read it.
    int denseFactor = 4;

    /// A measure that needs no font: three fifths of the face's size a
    /// character, six fifths of it a line, and three fifths of that a digit. What a headless run
    /// and the golden digests use, so they are about the arithmetic and not a font.
    [[nodiscard]] TextMeasure approximateMeasure() const;
    [[nodiscard]] double pixelsOf(TextRole role) const;
};

enum class Corner
{
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
};

/// How a line is drawn.
enum class LineDrawing
{
    /// A stroke through the extremes of each bucket: smooth where the line is a
    /// line, and with slits in a band the data fills.
    Stroke,
    /// One bar per device column, from the smallest value of the column to the
    /// largest, wherever every column holds an element and the line's share of
    /// the vertex budget reaches a column a pixel: see ColumnGrid.
    Bars,
    /// Each where it is true, along the line: see the head of "Bars where a line
    /// fills its columns" in Levels.hpp.
    Adaptive,
};

/// What a saved view and the C interface call one.
[[nodiscard]] const char* drawingName(LineDrawing drawing);
/// The one so named, into `out`; false for no such name.
[[nodiscard]] bool drawingOf(const std::string& name, LineDrawing& out);

/// How a scatter's points reach the host.
enum class PointDrawing
{
    /// A dot a point drawn, for the host to paint: DrawnLine::markers.
    Markers,
    /// An image of the pane with every dot in it: DrawnLine::image.
    Image,
    /// Markers while a scatter's share of kMaxMarkers holds what it draws, and
    /// an image past that.
    Adaptive,
};

[[nodiscard]] const char* pointDrawingName(PointDrawing drawing);
[[nodiscard]] bool pointDrawingOf(const std::string& name, PointDrawing& out);

/// What the wheel does over the pane.
enum class WheelZoom
{
    /// Zooms, every turn of it: Shift is x, Control is y, Alt and Control
    /// scale the line under the pointer.
    Always,
    /// Zooms only with Control held -- Control is both axes, Control and Shift
    /// is x, Control and Alt the line under the pointer -- and is the page's
    /// otherwise: a figure in a page that scrolls.
    Control,
    /// Is the page's.
    Never,
};

[[nodiscard]] const char* wheelZoomName(WheelZoom zoom);
[[nodiscard]] bool wheelZoomOf(const std::string& name, WheelZoom& out);

/// Which keys zoom which axis, and what Shift does to a right drag.
enum class ZoomModifiers
{
    /// Shift is across the pane, Control is up it. A right drag zooms both
    /// axes; Shift and the band button select points while a scatter can be
    /// selected.
    Viewer,
    /// The axes are read off the keycaps: the arrow on Shift is up, the wider
    /// Control below it is across, a little frame of y over x. Shift is data y,
    /// Control is data x, and a flipped pane does not swap them. A right drag
    /// with either of them zooms that axis and does not select.
    Keycaps,
};

[[nodiscard]] const char* zoomModifiersName(ZoomModifiers mode);
[[nodiscard]] bool zoomModifiersOf(const std::string& name, ZoomModifiers& out);

/// How a line is stroked along its length.
enum class Dash
{
    Solid,
    /// FigureStyle::dashLength drawn, dashGap left.
    Dashed,
    /// Dots as long as the line is wide, dotGap apart.
    Dotted,
};

[[nodiscard]] const char* dashName(Dash dash);
[[nodiscard]] bool dashOf(const std::string& name, Dash& out);

/// What a double click does.
enum class DoubleClick
{
    /// Fits the view, wherever it falls.
    Fit,
    /// Fits the view where it falls on no point of a scatter; on one it is the
    /// host's -- "open this" -- and leaves the view and what its first click
    /// selected as they are.
    Empty,
};

[[nodiscard]] const char* doubleClickName(DoubleClick click);
[[nodiscard]] bool doubleClickOf(const std::string& name, DoubleClick& out);

/// The most labels at points a frame draws, every scatter's together: more
/// than a pane holds side by side, so a frame stops measuring text once it has
/// placed them, however many points are labelled.
inline constexpr int kMaxPointLabels = 512;

/// How a scatter's selection is shown.
enum class SelectionStyle
{
    /// Every point not selected at the strength of a line not highlighted:
    /// the selection by contrast, which reads well on one scatter.
    Dim,
    /// Nothing dimmed, and a hollow square round each selected point drawn:
    /// for a selection every view shares and tables change too, where
    /// dimming the whole cloud at each change is too loud.
    Mark,
};

[[nodiscard]] const char* selectionStyleName(SelectionStyle style);
[[nodiscard]] bool selectionStyleOf(const std::string& name, SelectionStyle& out);

/// Which button draws the band that selects points, with Shift.
enum class BandButton
{
    /// Shift and a right drag, the left being the pan's.
    Right,
    /// Shift and a left drag, as egui_plot and most applications have it; the
    /// right button's band zooms, with Shift or without.
    Left,
};

[[nodiscard]] const char* bandButtonName(BandButton button);
[[nodiscard]] bool bandButtonOf(const std::string& name, BandButton& out);

/// What is drawn around the pane.
enum class FrameKind
{
    /// The numbers, the names, the title, the axes of lines of their own and
    /// the colour bar, each where it has room.
    Full,
    /// The pane, its ground and its border, as large as the figure, and
    /// nothing outside it: a cell of a grid of figures, whose axes are the
    /// grid's.
    Bare,
};

[[nodiscard]] const char* frameName(FrameKind frame);
[[nodiscard]] bool frameOf(const std::string& name, FrameKind& out);

/// Everything a reader chooses about the plot as a whole -- PlotSurface's
/// drawing settings.
struct FigureSettings
{
    GridMode grid = GridMode::Loose;
    double gridStepX = 0.0;
    double gridStepY = 0.0;
    bool xLog = false;
    bool yLog = false;
    double xLogBase = 10.0;
    double yLogBase = 10.0;
    /// x up the pane and y across it, as `plot(y, x)` draws it.
    bool flipped = false;
    bool minorNumbers = false;
    bool markers = false;
    bool cursor = true;
    std::string title;
    std::string xLabel;
    std::string yLabel;
    /// What is drawn around the pane. The legend, the grid and the reading
    /// are in it, and keep their own settings.
    FrameKind frame = FrameKind::Full;
    /// Whether x's numbers and name are drawn beside the pane; without them
    /// the gutter they would take is not taken. The grid keeps its setting.
    bool xAxis = true;
    /// The same for the common y axis. A line on an axis of its own keeps
    /// that axis.
    bool yAxis = true;
    bool legend = true;
    Corner legendCorner = Corner::TopRight;
    LineColours colours = LineColours::defaults(true);
    int highlighted = -1;
    /// Lines drawn under one another, as a bundle of rows is.
    bool bundle = false;
    /// Whether the reading under the pointer is written in the pane, in a
    /// box in its corner. A host that writes it somewhere of its own -- the
    /// viewer prints it in the bar under the plot -- turns it off and reads
    /// Scene::reading.
    bool readout = true;
    /// Whether a band being drawn writes its corners and its lengths beside
    /// it (PlotBand.qml).
    bool bandReadout = true;
    /// Whether the figure says over the pane why it cannot draw. A host with
    /// a way of its own of saying that a view is empty -- the viewer has one
    /// for every view it has -- turns it off and reads Scene::message.
    bool paneMessage = true;
    /// Whether a line can be moved and scaled on its own: the middle button
    /// or Alt and a drag, Alt and Control and the wheel, and Control and a
    /// click to put it back (#30).
    bool lineGestures = true;
    /// Whether the view can be moved: a drag pans, the wheel zooms, a right
    /// drag zooms to its band, a double click fits. Off, the view is the
    /// host's, and the pointer still reads, selects and moves lines as the
    /// other gestures say.
    bool viewGestures = true;
    /// What the wheel does: a host whose figures sit in a page that scrolls
    /// leaves the plain wheel to the page, and asks takesWheel() which turns
    /// to hand over.
    WheelZoom wheelZoom = WheelZoom::Always;
    /// Which keys zoom which axis, and whether Shift and a right drag selects
    /// or zooms one axis. The viewer's reading is the default.
    ZoomModifiers zoomModifiers = ZoomModifiers::Viewer;
    /// The ground the picture is for.
    bool dark = true;
    /// The picture a page would draw: the light scope, whatever is on screen.
    bool paper = false;
    /// Every drawn line in an equal band of the pane.
    bool stacked = false;
    /// Values a fit takes in beside what the lines hold -- the first view, a
    /// double click and resetView alike: a parameter's bounds, which the axes
    /// span whatever its values do, as egui_plot's include_x and include_y.
    /// NaN for none, as each is until set; a value a logarithmic axis has no
    /// place for is none on it.
    double fitXLow = std::numeric_limits<double>::quiet_NaN();
    double fitXHigh = std::numeric_limits<double>::quiet_NaN();
    double fitYLow = std::numeric_limits<double>::quiet_NaN();
    double fitYHigh = std::numeric_limits<double>::quiet_NaN();
    /// How a line is drawn.
    LineDrawing drawing = LineDrawing::Stroke;

    // --- scatters -------------------------------------------------------------
    /// How a scatter's points reach the host.
    PointDrawing pointDrawing = PointDrawing::Adaptive;
    /// Whether a click selects the point under it and a band with Shift
    /// selects what it holds. A host that selects in a way of its own turns it
    /// off and calls setSelection.
    bool pointGestures = true;
    /// Whether a click selects, of the point gestures: off, a click is the
    /// host's -- which asks pointAt -- and the band still selects.
    bool pointClicks = true;
    /// Which button's band selects.
    BandButton bandButton = BandButton::Right;
    /// What a double click does.
    DoubleClick doubleClick = DoubleClick::Fit;
    /// How a scatter's selection is shown.
    SelectionStyle selectionStyle = SelectionStyle::Dim;
    /// Whether a scatter's labels (Plot::setPointLabels) are drawn beside its
    /// points.
    bool pointLabels = true;
    /// The focus: an element of a line or a scatter, ringed over everything,
    /// which neither dims nor selects anything -- the run a table's cursor is
    /// on. -1 for none. Not written into a view's state: it names data.
    int focusLine = -1;
    long long focusElement = -1;
    /// The colour axis: what a scatter's values are coloured through. A ramp,
    /// the whole of it, low values at its start unless reversed.
    std::string colourMap = "viridis";
    /// Colours of the host's own in place of a ramp by name, evenly apart along
    /// it; none, and `colourMap` is what it says.
    std::vector<Rgba> colourStops;
    bool colourReversed = false;
    bool colourLog = false;
    double colourLogBase = 10.0;
    /// The window of values the map runs over; one with no span -- the
    /// default, both nought -- is the extent of every drawn scatter's values.
    double colourLow = 0.0;
    double colourHigh = 0.0;
    std::string colourLabel;
    /// Whether the colour axis is drawn, as a bar right of the pane, while a
    /// drawn scatter or line is coloured by its values.
    bool colourBar = true;
    /// What a point or a line coloured by a value is drawn in where the value
    /// is NaN, or one the colour axis cannot place (at or below zero on a
    /// logarithmic one): none is the faint ink, and a colour with no alpha
    /// leaves it undrawn.
    std::optional<Rgba> colourMissing;

    // --- a host's own ground ----------------------------------------------------
    /// The ground the figure is on, and the pane's where it is another: the
    /// chrome's when unset, and the figure's. A host whose figures sit on a
    /// tile of its own gives the tile's colour, and the pane may be set apart
    /// from the numbers beside it. The pane's is the first mark under the
    /// lines. Neither is the paper's, whose ground is the page. Written into a
    /// view's state only once set.
    std::optional<Rgba> groundColour;
    std::optional<Rgba> paneColour;
    /// The band a drag draws over the pane, its edge, and what is said in the
    /// pane -- the band's numbers and the reading -- with the ground it is said
    /// on: the chrome's when unset. A host with a design of its own has a colour
    /// for a selection and a box for a readout already, and a band in another
    /// blue beside them reads as another program's. None of them is the
    /// paper's. Written into a view's state only once set.
    std::optional<Rgba> bandFillColour;
    std::optional<Rgba> bandEdgeColour;
    std::optional<Rgba> readoutGroundColour;
    std::optional<Rgba> readoutInkColour;
    /// Whether a window the host states (setViewRange, setXView) is shown as
    /// it was stated, as far past the lines and as wide as it was asked for,
    /// rather than clipped to what a gesture can reach: figures that show one
    /// window between them have bounds of their own, and each clipped to its
    /// own they came apart. A gesture is clipped either way. Written into a
    /// view's state only while on.
    bool viewAsStated = false;
    /// Whether x is seconds and written as a clock: its ticks, its readings and
    /// a band's corners as h:mm:ss and a fraction, what is nought at the front
    /// left out and what is under a minute in seconds with their unit, at the
    /// steps a clock is read in (Ticks.hpp, clockTicks). On a
    /// logarithmic x it is not. Written into a view's state only while on.
    bool xClock = false;
    /// Whether the numbers a figure writes have a decimal comma: its ticks, its
    /// readings and a band's corners, as most of Europe writes them. Only what
    /// is read is written so, and never what a host named; a view's state is
    /// JSON and has points. Written into a view's state only while on.
    bool decimalComma = false;
};

/// What a line coloured by its values is drawn in where it is at one
/// (LineSettings::valueColours).
struct ValueColour
{
    double value = 0.0;
    Rgba colour;

    friend bool operator==(const ValueColour&, const ValueColour&) = default;
};

/// What a reader chooses about one line.
struct LineSettings
{
    bool visible = true;
    /// A colour of its own, over whatever cycle is in force.
    std::optional<Rgba> colour;
    /// On a y axis of its own: the line alone, linear, zoomed by the common
    /// axis's share. See H5Scope's CLAUDE.md, "A line of a custom tab may also be drawn
    /// against a y axis of its own".
    bool ownAxis = false;
    /// ...and left at its whole extent whatever the zoom.
    bool axisFixed = false;
    std::string axisLabel;
    /// Side axes that share a number above nought share one window, one
    /// column and one name. Nought with `ownAxis` is the older axis of this
    /// line alone; nought without it is the common axis.
    int axisGroup = 0;
    /// Where this side axis stands among the others, left to right. Nought
    /// keeps the order of the lines.
    int axisOrder = 0;
    /// On an x axis of its own, as `ownAxis` is of y: what the line alone
    /// spans, on the scale of the figure's x, zoomed by the common axis's
    /// share and numbered in the line's colour under the pane. For lines that
    /// are over different things -- one over seconds and one over hertz. These
    /// three are written into a view's state only while they are set.
    bool ownXAxis = false;
    std::string xAxisLabel;
    /// Whether that axis is seconds, written as a clock (FigureSettings::xClock,
    /// which is of the common one).
    bool xAxisClock = false;
    /// Moved and scaled on its axis: its whole window is the window it would
    /// have, shrunk by `scale` about its centre and moved by `shift` -- in the
    /// axis's positions, decades on a logarithmic one.
    double scale = 1.0;
    double shift = 0.0;
    /// Drawn x is `x * xFactor + xOffset`, and drawn y is
    /// `y * yFactor + yOffset`. The axis window stays, so the curve moves
    /// against its ticks. Scale and shift still move the window. Defaults
    /// leave the values as they are; `xFactor` of nought is refused.
    double xFactor = 1.0;
    double xOffset = 0.0;
    double yFactor = 1.0;
    double yOffset = 0.0;
    /// How wide it is drawn, in pane pixels: the style's lineWidth when
    /// nought. Doubled while it is highlighted, as the style's is.
    double width = 0.0;
    /// How it is stroked: solid, or dashed or dotted all along -- or, where
    /// its source dashes stretches of it (LineSource::dashedStretches), the
    /// pattern of those, dashed unless this says dotted.
    Dash dash = Dash::Solid;
    /// Whether its samples are marked: the figure's `markers` when unset. A
    /// line of two samples drawn as a bound has no samples worth a marker on a
    /// plot whose values have.
    std::optional<bool> markers;
    /// Whether it has a row in the legend: off for a line that is a part of
    /// something rather than a thing -- a contour, a piece of a model.
    bool legend = true;
    /// Lines of one group share a row, named for the group, its swatch the
    /// first's: a model drawn in pieces, five runs of fading colour. None
    /// when empty.
    std::string legendGroup;
    /// Whether the pointer finds it: off, it is drawn and nothing else -- not
    /// read, picked, selected or moved -- and drawn over the lines that are,
    /// as a preview over what it previews.
    bool pickable = true;
    /// Drawn last, at FigureStyle::accentWidth and full strength, and nothing
    /// else dimmed for it: what `highlighted` does for a series, for one line,
    /// without taking anything from the others.
    bool emphasised = false;
    /// Drawn last, at the line's own width: a chosen curve in front, with its
    /// casing, without thickening a folded stroke.
    bool front = false;
    /// What its points, or its samples when they are marked, are drawn as
    /// (Markers.hpp), whether a circle, a square or a diamond is filled, and
    /// how wide across it is in pixels -- 0 for FigureStyle::markerSize.
    MarkerShape marker = MarkerShape::Circle;
    bool markerFilled = true;
    double markerSize = 0.0;
    /// On the colour axis, as a scatter's points are: coloured by `colourValue`
    /// through the map, counted in its window, and named on its bar -- a run of
    /// a study coloured by the parameter it was run at. Over `colour`. A NaN
    /// value is FigureSettings::colourMissing.
    bool colourByValue = false;
    double colourValue = std::numeric_limits<double>::quiet_NaN();
    /// Drawn as a staircase: each sample's value held to the next sample's x,
    /// and then a step to it -- what a sampled signal is between its samples,
    /// where a straight stroke claims values nobody took. Before a missing
    /// sample the value is held up to its x. The corners are of
    /// the stroke alone: the samples are what is marked, read and picked.
    /// Written into a view's state only while on.
    bool steps = false;
    /// Coloured by what it is at: in each of these colours at its value,
    /// lowest first, mixed in a straight line up the pane from one to the next
    /// and, past the first and the last, in theirs. Over `colour`, which still
    /// numbers an axis of its own. None of them draws it in one colour, and so
    /// do values that are not finite or do not rise.
    ///
    /// Not the colour axis, which gives a line one value and every line of the
    /// figure one map: here the value is y, so a colour is a height of the
    /// pane and needs no legend but the axis it is read against.
    std::vector<ValueColour> valueColours;
    /// Whether that is shown as a bar beside the numbers of the axis the line
    /// is read against, between them and the pane: the colour of each height
    /// at that height, so the axis's own numbers are the bar's. Not on a
    /// flipped plot, nor in a bare frame.
    bool valueBar = false;
    /// An edge around the stroke, this much wider to either side of it: what
    /// tells a line from the ground where its colour is nearly the ground's.
    /// None while it is clear or no wider.
    Rgba casing = Rgba::of(0.0, 0.0, 0.0, 0.0);
    double casingWidth = 0.0;
};

/// Which button a press came from.
enum class Button
{
    Left,
    Middle,
    Right,
};

struct Modifiers
{
    bool shift = false;
    bool control = false;
    bool alt = false;
};

/// A piece of text, at a point and an alignment. `base` is set in `role`'s
/// face, `exponent` raised beside it in TickMinor's; `text` is the whole of it
/// in one string with the exponent in superscript digits, for a host that sets
/// one string.
struct TextItem
{
    enum class Align
    {
        Start,
        Middle,
        End,
    };

    std::string text;
    std::string base;
    std::string exponent;
    Point at;
    Align across = Align::Start;
    Align down = Align::Start;
    TextRole role = TextRole::Tick;
    Rgba colour;
    /// Turned about `at` by this many degrees, clockwise on the pane, and
    /// aligned in the turned frame: -90 runs up the side, as an axis name does.
    double turn = 0.0;
    /// How far the exponent's baseline sits above the base's.
    double raise = 0.0;
};

/// One thing to paint, in pane pixels with y down.
///
/// A scene lists them in the order they are painted, and a host translates
/// each into its toolkit's call and decides nothing about it: every colour,
/// width and radius is here. That is what makes a plot drawn from Qt, from
/// Python and from Rust the same plot -- the four hosts used to make their own
/// crosshair, legend and band, and no two of them made the same one.
struct Mark
{
    enum class Kind
    {
        Segment,
        Box,
        Circle,
        Text,
        /// One marker, as a scatter's are drawn (Markers.hpp): `shape` at
        /// `from`, `radius` its radius and `width` its edge, in `fill` when it
        /// is an area and in `stroke` when it is a band or bars. A legend's
        /// swatch for a scatter whose markers are not filled circles.
        Marker,
    };

    /// What a mark is part of, for a host that paints only some of it: one
    /// whose axes are its own -- matplotlib's -- paints the overlay and draws
    /// the frame its own way.
    enum class Layer
    {
        /// The rules across the pane, under the lines.
        Grid,
        /// The axes, their numbers and names, the title and the legend.
        Frame,
        /// What answers the reader: the crosshair and its reading, the band,
        /// and why the pane cannot draw.
        Overlay,
        /// What the host drew in the data's units: references and labels at
        /// points. A host whose axes are its own paints it with the overlay.
        Data,
    };

    Kind kind = Kind::Segment;
    Layer layer = Layer::Frame;
    /// Painted only inside the pane (Scene::area).
    bool clipped = false;
    /// A segment's two ends; a box's top left and bottom right; a circle's
    /// centre, in `from`.
    Point from;
    Point to;
    /// The inside of a box or a circle. Not painted where it is clear.
    Rgba fill = Rgba::of(0.0, 0.0, 0.0, 0.0);
    /// A box filled from `fill` at its top to this at its bottom, in a straight
    /// line between them -- the colour bar's ramp, a box between two stops;
    /// clear for a box of one fill.
    Rgba fillTo = Rgba::of(0.0, 0.0, 0.0, 0.0);
    /// A segment, and the edge of a box or a circle. Not painted at a width
    /// of 0. A box's edge lies inside the box, as a QML Rectangle's border
    /// does, so a box is exactly as big as it says; a circle's is centred on
    /// its radius.
    Rgba stroke;
    double width = 0.0;
    /// A circle's radius, and the radius a box's corners are rounded to.
    double radius = 0.0;
    /// The edge in dashes rather than whole.
    bool dashed = false;
    TextItem text;
    /// A marker's shape.
    MarkerShape shape = MarkerShape::Circle;
};

/// Something drawn in the data's units that is not data: a rule across the
/// pane, a rule at a slope, a box, or a line of text.
///
/// The bounds and nominal values a reader checks a cloud against were drawn as
/// lines of two samples, from the first point to the last, and that cost five
/// things: they ended where the data ended, so a pan showed their ends; they
/// had a row in the legend; the pointer picked them and the crosshair read
/// them; they took markers with the data; and a host had to know the data's
/// extent to draw a rule across the pane. A reference is none of that. It is
/// drawn across the pane at any zoom, on a logarithmic axis as on a linear
/// one, and it is no line: no legend row, no picking, no reading. It is not
/// written into a view's state either, because it is data the host holds.
///
/// It is drawn on the common axes, as a line on no axis of its own is, unless
/// it names a line: then it is read on that line's axes, wherever the line is
/// moved to, and is there while the line is.
struct Reference
{
    enum class Kind
    {
        /// Across the pane at x = `x0`.
        XRule,
        /// Across the pane at y = `y0`.
        YRule,
        /// y = y0 + slope (x - x0), across the pane: y = x is the parity
        /// plot's. Straight on two linear axes, and on two logarithmic ones
        /// through the origin; a curve, sampled across the pane, otherwise.
        Slope,
        /// From (x0, y0) to (x1, y1). A corner at an infinity leaves the box
        /// open on that side -- a bound only one side has -- and its edge
        /// there undrawn; so does one at or below zero on a logarithmic axis.
        Box,
        /// `label`, written at (x0, y0) and aligned by `across` and `down`.
        Text,
        /// A marker at (x0, y0), `marker` and `markerSize` across, its edge
        /// `width` wide and its inside `fill`, with `label` beside it.
        Point,
    };

    Kind kind = Kind::YRule;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double slope = 1.0;
    /// The rule, the box's edge, the text; FigureStyle's faint ink when none.
    std::optional<Rgba> colour;
    /// The inside of a box. Clear by default.
    Rgba fill = Rgba::of(0.0, 0.0, 0.0, 0.0);
    /// Cut by plotcore, as a line's is.
    Dash dash = Dash::Solid;
    /// 0: FigureStyle::ruleWidth.
    double width = 0.0;
    /// Written at the pane's edge beside a rule ("upper", "nominal"), inside a
    /// box's top left corner, or as the text itself.
    std::string label;
    /// How a Text is aligned on its place: by default it starts there and
    /// stands on it.
    TextItem::Align across = TextItem::Align::Start;
    TextItem::Align down = TextItem::Align::End;
    /// Whether a fit takes it in, as it takes in a line: a bound a reader is
    /// meant to see whether the cloud reaches.
    bool inFit = false;
    /// Drawn over the lines rather than under them, after the grid.
    bool over = false;
    /// A point's marker, and how wide across it is: 0 for a little more than
    /// twice FigureStyle::markerSize. Hollow unless `markerFilled`.
    MarkerShape marker = MarkerShape::Circle;
    bool markerFilled = false;
    double markerSize = 0.0;
    /// The label as a tag: on a ground of its own over everything drawn, and
    /// at a place looked for, on no other tag, no point's marker and not on
    /// the legend. A rule's stands at its end, one beside another's under it;
    /// a box's inside it, that of one open above and below at the top of the
    /// pane; a point's beside it, off the lines where it can be, with a line
    /// to it. One that finds no room is left out, and what it names stays:
    /// earlier references choose first.
    bool tag = false;
    /// Set after a tag's label, quieter, and cut or left out before it.
    std::string note;
    /// The tag's ground: `colour` when none. Its ink: black or white when
    /// none, whichever is read on the ground.
    std::optional<Rgba> ground;
    std::optional<Rgba> ink;
    /// How wide the tag may be; 0 for FigureStyle::tagWidth.
    double labelWidth = 0.0;
    /// The line whose axes it is read on: -1 for the common ones.
    int line = -1;
};

/// What a reference is drawn on (References.hpp).
struct ReferenceFrame;

/// What of a reference is under the pointer.
struct ReferenceHit
{
    enum class Part
    {
        Tag,
        /// The marker, the rule, the box's edge.
        Mark,
        /// A box, away from its edges.
        Inside,
    };

    int id = -1;
    Part part = Part::Mark;
};

/// A picture of part of the pane, in its device pixels.
struct PaneImage
{
    /// Device pixels across and down.
    int width = 0;
    int height = 0;
    /// Where it is painted, in pane pixels: `width` and `height` device pixels
    /// over this, its corners on device pixels.
    PaneRect at;
    /// Premultiplied red, green, blue and alpha, a byte each, the top row first.
    std::vector<std::uint8_t> rgba;
};

/// The colour of a line coloured by its values at one height of the pane.
struct Shade
{
    /// In pane pixels: down it, or across it in a flipped one.
    double at = 0.0;
    Rgba colour;
};

/// What a line of these shades, in the order of `at`, is drawn in at a
/// height: mixed in a straight line between the two around it, and the first's
/// and the last's past them.
[[nodiscard]] Rgba shadeAt(std::span<const Shade> shades, double at);

/// One line, as it is drawn.
struct DrawnLine
{
    int line = -1;
    /// A line, or a scatter, which has markers or an image and nothing else.
    LineKind kind = LineKind::Line;
    Rgba colour;
    double width = 1.0;
    /// The strokes as polylines, for a host that strokes them itself.
    std::vector<std::vector<Point>> runs;
    /// ...and as triangles, three points each, for one that fills them.
    std::vector<Point> triangles;
    /// ...and as one triangle strip a run, two points a sample: the same
    /// triangles at a third of the points, for a host that draws strips.
    std::vector<std::vector<Point>> strips;
    /// The line as bars, wherever FigureSettings::drawing and the host have it
    /// so: two corners a bar, its top left and its bottom right, filled in the
    /// line's colour. They are on device pixels across a column and carry a
    /// fraction of one along it, so a host fills them antialiased and each end
    /// of a bar covers what it should; and they do not overlap, so a line drawn
    /// at part strength stays one strength.
    ///
    /// A line drawn adaptively has both these and runs, which end inside the
    /// bars they meet, so a host paints both, and in this order.
    std::vector<Point> bars;
    /// ...and the same corners in the data's own units, for the host `values`
    /// is for.
    std::vector<Point> barValues;
    /// Where a marker goes, when markers are on and the line is its samples --
    /// and a scatter's points, as dots, when they are drawn as markers.
    std::vector<Point> markers;
    double markerRadius = 2.0;
    /// What each marker is (Markers.hpp): every one of a line is the same.
    MarkerShape markerShape = MarkerShape::Circle;
    bool markerFilled = true;
    double markerEdge = 1.0;
    /// A scatter's: each marker's colour, when they are not all `colour`, in
    /// the order they are painted.
    std::vector<Rgba> markerColours;
    /// ...which point each is, by its element...
    std::vector<long long> markerElements;
    /// ...and where, in the data's own units, for the host `values` is for.
    std::vector<Point> markerValues;
    /// A scatter drawn as an image of the pane, in place of markers; a map,
    /// which is never drawn otherwise -- a host that asks for no images is
    /// handed nothing of one. A map's image is the ground the rest is drawn
    /// on: a host paints every map's image first, then every line's area,
    /// then every line, a scatter's image in its place among them.
    std::optional<PaneImage> image;
    /// An area -- a histogram's bars, a band -- filled in `fill`, under every line: a
    /// host paints every line's area first, and then every line. As
    /// triangles, three points each, for a host that fills them...
    Rgba fill = Rgba::of(0.0, 0.0, 0.0, 0.0);
    std::vector<Point> area;
    /// ...and as closed rings, one a stretch with nothing missing, for a host
    /// that fills a path; a ring does not repeat its first point. Its edge is
    /// the line's runs.
    std::vector<std::vector<Point>> rings;
    /// ...and the rings again in the data's own units, for the host `values`
    /// is for.
    std::vector<std::vector<Point>> ringValues;
    /// The runs again in the data's own units, point for point: x as the x
    /// axis reads it and y as `y` reads it. For a host whose axes are its own
    /// -- matplotlib's -- and which is handed values to draw rather than
    /// pixels.
    std::vector<std::vector<Point>> values;
    /// The window y is read in: the common axis's, or the line's own when it
    /// is on an axis of its own, moved, scaled or stacked.
    Span y;
    bool yLogarithmic = false;
    bool own = false;
    /// Whether that window is numbered beside the pane.
    bool numbered = false;
    /// The window x is read in, and whether it is the line's own
    /// (LineSettings::ownXAxis) rather than the common axis's.
    Span x;
    bool ownX = false;
    /// A line coloured by its values (LineSettings::valueColours): its colour
    /// by height, in the order of `at`, which is an x where `shadesAcross` --
    /// the plot is flipped -- and a y otherwise. Painted in these in place of
    /// `colour`. Its strokes and its bars are cut at every one of them, so a
    /// host that colours each corner by itself (shadeAt) has the line exactly,
    /// and one that fills with a gradient may.
    std::vector<Shade> shades;
    bool shadesAcross = false;
    /// The edge around the line after this one (LineSettings::casing), which
    /// it has the number of: painted as a line is, and not a line to read.
    bool casing = false;
    /// What this drawing of the line is at: a host that keeps the shapes of a
    /// line paints them again while this is what it was.
    std::uint64_t stamp = 0;
};

/// One row of the legend: a swatch from `from` to `to`, and the name set in
/// TextRole::Legend starting at `textAt` and centred on it vertically.
struct LegendEntry
{
    int line = -1;
    /// A scatter's swatch is a dot: what it stands for is a dot.
    LineKind kind = LineKind::Line;
    std::string name;
    Rgba colour;
    Point from;
    Point to;
    Point textAt;
    /// A scatter's marker, which its swatch is drawn as.
    MarkerShape marker = MarkerShape::Circle;
    bool markerFilled = true;
};

/// One of the numbers a band being drawn writes beside itself: a corner
/// ("start", "end") or a length ("widthAbove", "widthBelow", "heightLeft",
/// "heightRight"), in the box it is drawn in and turned by `turn` degrees.
/// Of a band that takes one axis alone, its corners are numbers of that axis.
/// What PlotBand.labels was, so a test can hold the layout to its rules.
struct BandLabel
{
    std::string key;
    std::string text;
    PaneRect box;
    double turn = 0.0;
};

/// The sample under the pointer, when there is one.
struct Reading
{
    bool valid = false;
    int line = -1;
    double x = 0.0;
    double y = 0.0;
    /// Where it was drawn.
    Point at;
    /// The two numbers, written as the axes write theirs.
    std::string xText;
    std::string yText;
    /// Which element of its line it is, or -1 where the drawing does not say:
    /// a scatter's point, a line's sample.
    long long element = -1;
    /// What the point is coloured by, written as the colour bar writes it; NaN
    /// and empty for anything not coloured by a value.
    double value = std::numeric_limits<double>::quiet_NaN();
    std::string valueText;
};

/// One axis as it was numbered and ruled, in its own values.
///
/// The marks say where the numbers and the rules were painted, in whole
/// pixels; this says what they were. A host that draws its frame in its own
/// toolkit takes the numbers from here rather than reading them back off the
/// marks, and so does a test that asks which values an axis was ruled at
/// rather than which pixels: a rule rounded to a pixel is a value known to
/// within half of one, and the viewer's suite held its axes to the exact
/// fraction for as long as the frame was QML it could ask.
struct SceneAxis
{
    /// The line this is the axis of, or -1 for a common one. A shared side
    /// axis names the first line drawn on it.
    int line = -1;
    /// The shared side axis this is, or nought for a common axis and for a
    /// line's own axis that no other line shares.
    int group = 0;
    /// Whether that is the line's x axis rather than its y.
    bool ofX = false;
    /// What it runs between, and on which scale.
    Span window;
    bool logarithmic = false;
    double base = 10.0;
    /// Its numbers: the values, the label written at each, and the ticks.
    TickSet ticks;
    /// The rules across the pane from it, each at a fraction of the axis.
    std::vector<Rule> grid;
    /// The digits between two of its numbers, where they are asked for.
    std::vector<MinorNumber> minor;
    /// For an axis of a line's own: the colour it is drawn in, which is its
    /// line's; its name; and where it stands, in pane pixels -- of a y axis a
    /// column left of the pane, or a row under it when the plot is flipped,
    /// and of an x axis the other of the two.
    Rgba colour;
    std::string label;
    PaneRect box;
};

/// One frame.
struct Scene
{
    double width = 0.0;
    double height = 0.0;
    Rgba ground;
    /// What everything that is not a line is drawn in -- the ink of the text,
    /// the legend's border, the crosshair -- so a host paints the frame in
    /// the scope it was laid out for without working it out again.
    Chrome chrome;
    /// The pane inside the gutters, where the lines are -- clipped to it.
    PaneRect area;
    /// What is painted under the lines, in order: the grid.
    std::vector<Mark> under;
    std::vector<DrawnLine> lines;
    /// What is painted over them, in order: everything else.
    std::vector<Mark> over;
    /// The legend's rows and where they were laid out, for a host or a test
    /// that asks which line is which; `over` paints them. Only the rows it
    /// had room for (FigureStyle::legendRows, legendHeight) are here; the
    /// legend's last row counts the rest.
    std::vector<LegendEntry> legend;
    PaneRect legendRect;
    Reading reading;
    /// The rectangle a right-drag is drawing, while it is, and what is
    /// written beside it.
    std::optional<PaneRect> band;
    std::vector<BandLabel> bandLabels;
    /// Why nothing can be drawn, said over the pane; empty when it can. The
    /// title is the same thing said in a few words.
    std::string message;
    std::string messageTitle;
    Span x;
    Span y;
    /// The common axes as they were numbered and ruled -- y's without numbers
    /// or rules when no line is drawn against it -- and each axis of a line's
    /// own, in the order they stand beside the pane. Not carried across the C
    /// interface yet: its hosts paint the marks.
    SceneAxis xAxis;
    SceneAxis yAxis;
    std::vector<SceneAxis> sideAxes;
    /// The colour axis, while its bar is drawn: `box` is the bar.
    std::optional<SceneAxis> colourAxis;
    /// What the lines are at (Figure::linesGeneration): the scene's lines
    /// are the figure's lines at this generation. A host that keeps them
    /// hands it back (SceneRequest::linesHeld), and `linesLeftOut` says the
    /// lines were left out of this scene because they are the ones it holds.
    std::uint64_t linesGeneration = 0;
    bool linesLeftOut = false;

    /// The texts painted over the lines, in order: what a test reads the
    /// numbers off.
    [[nodiscard]] std::vector<TextItem> texts() const;
    /// The marks of one kind over the lines -- or under them -- in order.
    [[nodiscard]] std::vector<Mark> marks(Mark::Kind kind, bool underLines = false) const;
};

/// Which forms of the lines a scene carries. Each is the whole of every line
/// again, and a scene of ten thousand lines is a great many points, so a host
/// asks for the forms it draws and goes without the rest.
struct SceneOptions
{
    bool runs = true;
    bool triangles = true;
    bool strips = false;
    bool values = true;
    /// Whether this host paints DrawnLine::bars. One that does not is handed
    /// the stroke, whatever FigureSettings::drawing says.
    bool bars = true;
    /// Whether this host paints DrawnLine::image. One that does not is handed
    /// markers, every one, whatever FigureSettings::pointDrawing says.
    bool images = true;
    /// Whether this host fills DrawnLine::area or `rings` in DrawnLine::fill:
    /// both, since a host that strokes its own lines may still fill only
    /// triangles, and an area is no more bars than the pane has columns; and
    /// `ringValues` with `values`. One that does not is handed the edge alone.
    bool areas = true;

    friend bool operator==(const SceneOptions&, const SceneOptions&) = default;
};

/// A sample to draw the crosshair on, named rather than pointed at: the line,
/// and the sample in the data's own units.
struct PinnedSample
{
    int line = -1;
    double x = 0.0;
    double y = 0.0;
};

/// What a scene is asked for. The default is the pane as it stands.
///
/// A *picture* is the same figure laid out again for somewhere else -- the
/// viewer's copied plot, at a size and in colours of the reader's choosing
/// (PlotPicture.qml). It is not a second figure, because what it draws is
/// exactly what the pane draws; it is the pane's lines in a frame of another
/// size. So a picture asks the lines for nothing -- no new window, no new
/// width, nothing for a source to fold or read on the picture's account --
/// and is drawn from what they hold for the pane. Nobody is pointing at a
/// picture and nobody is dragging across it: it has no band, and a reading
/// only when one is pinned. Bars are the one thing that is folded again for it,
/// because a bar is a pixel wide and a picture has pixels of its own; that is a
/// question of what is already held (LineSource::drawColumns), and it reads
/// nothing.
struct SceneRequest
{
    SceneOptions geometry;
    bool picture = false;
    /// The picture's size in pane pixels and its pixel ratio; zero for the
    /// pane's own.
    double width = 0.0;
    double height = 0.0;
    double pixelRatio = 0.0;
    /// The light scope's picture, whatever the settings say: the page's.
    bool paper = false;
    /// No ground at all, so a page's own colour shows through.
    bool transparent = false;
    /// The crosshair on this sample, placed by the picture's own axes
    /// (PlotFrame.givenReading).
    std::optional<PinnedSample> reading;
    /// The lines generation of the lines the host holds, from the last scene
    /// it was handed (Scene::linesGeneration); 0 for none. While the lines
    /// are still at it, and this asks for the forms they were drawn in, the
    /// scene leaves them out (Scene::linesLeftOut) and lays out everything
    /// else as it was laid out with them -- the frame, the legend, and the
    /// reading under the pointer, which is read off what they drew. A picture
    /// is never left without its lines.
    std::uint64_t linesHeld = 0;
};

/// One of the two common axes.
enum class FigureAxis
{
    X,
    Y,
};

/// How far each axis is zoomed in from the whole of what it spans: 1 is not at
/// all.
struct ViewZoom
{
    double x = 1.0;
    double y = 1.0;
};

/// A point or a sample under the pointer, named.
/// A point of a scatter: its line, and its element.
struct PointRef
{
    int line = -1;
    long long element = -1;

    friend bool operator==(const PointRef&, const PointRef&) = default;
};

struct Picked
{
    int line = -1;
    /// Its element: a scatter's point, a line's sample, or -1 where the
    /// drawing does not say.
    long long element = -1;
    double x = 0.0;
    double y = 0.0;
};

class Figure
{
public:
    Figure();
    ~Figure();
    Figure(Figure&&) noexcept;
    Figure& operator=(Figure&&) noexcept;
    Figure(const Figure&) = delete;
    Figure& operator=(const Figure&) = delete;

    /// The figure's own lines, which it draws unless it is handed a source.
    [[nodiscard]] Plot& plot() { return plot_; }
    [[nodiscard]] const Plot& plot() const { return plot_; }
    /// Draw the host's lines instead of its own -- or its own again, given
    /// null. The source is the host's and must outlive the figure's use of it.
    /// What is chosen about each line (lineSettings) is kept by the line's
    /// number, which is the host's to keep in step with its lines.
    void setSource(LineSource* source);
    [[nodiscard]] LineSource& source()
    {
        return source_ != nullptr ? *source_ : static_cast<LineSource&>(plot_);
    }
    [[nodiscard]] const LineSource& source() const
    {
        return source_ != nullptr ? *source_ : static_cast<const LineSource&>(plot_);
    }
    [[nodiscard]] Camera& camera() { return camera_; }
    [[nodiscard]] const Camera& camera() const { return camera_; }

    [[nodiscard]] const FigureSettings& settings() const { return settings_; }
    /// Change the settings. A change of either axis's scale or of the flip
    /// resets the view, for PlotSurface's reason: a pan in decades and a pan
    /// in units have no reading that is both.
    void setSettings(const FigureSettings& settings);

    /// Take a line of the figure's own plot away, and what was chosen about it
    /// with it: the lines after it move down one, settings and all. With a
    /// source of the host's, the host has taken its line away already, and
    /// this moves what was chosen about the lines after it down with them.
    void removeLine(int line);
    /// Every line of its own plot, and everything chosen about any line.
    void clear();

    /// One line's settings; a line that has none yet gets the defaults.
    [[nodiscard]] LineSettings lineSettings(int line) const;
    void setLineSettings(int line, const LineSettings& settings);
    /// The four values a line's drawn x and y are made of: `value * factor +
    /// offset` on each axis. One command, so a host sets them together.
    /// `xFactor` of nought is refused and the line is left as it was.
    void setLineTransform(int line, double xFactor, double xOffset, double yFactor, double yOffset);

    [[nodiscard]] const FigureStyle& style() const { return style_; }
    void setStyle(const FigureStyle& style);
    /// How the host measures text; one without both halves goes back to the
    /// style's approximation.
    void setMeasure(TextMeasure measure);

    /// The whole picture's size in pane pixels, and how many device pixels
    /// each one is.
    void setSize(double width, double height, double pixelRatio = 1.0);

    // --- gestures, in pane pixels with y down -----------------------------
    /// A wheel turned by `angleDelta` eighths of a degree, as Qt counts them:
    /// 120 is one notch. Shift is across the pane and Control is up it, unless
    /// zoomModifiers is Keycaps, in which case the keycaps' little frame is y
    /// over x, Shift is data y and Control is data x, and a flipped pane does
    /// not swap them. Alt and Control together scale the line under the
    /// pointer and nothing else. See WheelZoom.
    void wheel(double px, double py, double angleDelta, Modifiers modifiers);
    /// Whether a wheel turned with these keys held is the figure's -- or the
    /// page's around it, which a host then leaves it to (WheelZoom).
    [[nodiscard]] bool takesWheel(Modifiers modifiers) const;
    /// Left drags the view; right draws a band to zoom to. Shift and the band
    /// button select what that band holds, while a scatter can be selected;
    /// zoomModifiers::Keycaps makes the right drag a zoom of one data axis
    /// instead, the keys the wheel uses. Middle, or left with Alt, moves the
    /// line under the pointer up and down its axis. Control and a left click
    /// puts that line back.
    void press(double px, double py, Button button, Modifiers modifiers);
    void move(double px, double py, Modifiers modifiers);
    void release(double px, double py, Button button, Modifiers modifiers);
    /// Left puts the view back to the whole of every line.
    void doubleClick(double px, double py, Button button);
    void hover(double px, double py);
    void leave();
    void resetView();
    /// Moves the window of one y axis by `pixels` down the pane, and no other
    /// axis. Group nought is the common axis; a side axis then keeps the
    /// window the drag left until resetView.
    void panYAxis(int group, double pixels);
    /// Moves every line along x by `pixels` across the pane.
    void panXAxis(double pixels);
    /// Scales every line of the y axis about the value under `py`.
    void scaleYAxis(int group, double py, double factor);
    /// The window named in values -- the viewer's four boxes -- clipped to
    /// what the axes can draw.
    void setViewRange(double x0, double x1, double y0, double y1);
    /// A window of x, with y fitted to what the lines on the common axis hold
    /// inside it, as a fit fits y to the whole of them: the view a host keeps
    /// when the data under a zoomed x changes, without drawing a scene to learn
    /// the new y first. y is left as it was when nothing lies in the window.
    void setXView(double x0, double x1);

    /// Number an axis with the host's words instead of its own: a tick and a
    /// grid rule at each value in view, written as its label -- the parallel
    /// coordinates' axis per parameter at x = 0, 1, 2. Nothing between them is
    /// numbered or ruled. No values put the axis's own numbers back. Like a
    /// reference, it is the host's and not a view's state.
    ///
    /// Throws std::invalid_argument when there are not as many labels as
    /// values, or a value is not finite.
    void setTicks(FigureAxis axis, std::vector<double> values, std::vector<std::string> labels);
    /// What an axis of this figure would be numbered at if it ran `low`..`high`
    /// over `extent` pixels, by the figure's own rules and style: for a host
    /// that draws a second axis of its own beside the figure -- an overview of
    /// all of x under a pane that shows some of it -- and wants the two to be
    /// ruled and written alike. Not the host's own words (setTicks).
    [[nodiscard]] TickSet ticksBetween(FigureAxis axis, double low, double high,
                                       double extent) const;
    /// A value as such an axis writes one between its ticks.
    [[nodiscard]] std::string textOn(FigureAxis axis, double value, double low, double high) const;
    /// How far the view is zoomed in on each axis.
    [[nodiscard]] ViewZoom zoom() const { return {camera_.x.view.zoom, camera_.y.view.zoom}; }

    // --- the picture -------------------------------------------------------
    [[nodiscard]] Scene scene() { return scene(SceneRequest{}); }
    [[nodiscard]] Scene scene(const SceneRequest& request);

    /// A number that changes whenever a scene asked for now could differ from
    /// one asked for before -- the lines, the settings, the style, the size,
    /// the measure, the view, the selection, the references, the pointer --
    /// and stays put while none of them has. A host that keeps what it painted
    /// paints it again while this is what it was, and asks for no scene.
    ///
    /// 6.9 of docs/metasim-needs.md: a figure that is shown is asked for its
    /// scene in every frame, and 200 lines of 500 points cost 8.4 ms of an
    /// 8 ms frame, whether anything had moved or not -- which a page of 36
    /// figures, or two or three beside each other, pays for each of them.
    [[nodiscard]] std::uint64_t generation() const;
    /// The same for the lines alone: everything generation() follows but the
    /// pointer, which moves only the reading, the crosshair and the band, and
    /// those are laid out from what the lines drew last (SceneRequest::
    /// linesHeld). A source that cannot say what it is at
    /// (LineSource::generation) moves this on every asking.
    [[nodiscard]] std::uint64_t linesGeneration() const;
    /// How many times the lines have been drawn: what a test counts a frame
    /// that left them out by.
    [[nodiscard]] long long linesDrawn() const { return linesDrawn_; }

    /// A value on an axis, written as that axis writes its ticks -- to the
    /// decimals the span on screen asks for, logarithmically where the axis
    /// is numbered so (PlotSurface.xNumber and yNumber). What the band's
    /// corners are written in, and what a host writing a position in words of
    /// its own asks.
    [[nodiscard]] std::string xNumber(double value);
    [[nodiscard]] std::string yNumber(double value);

    /// The windows a line is seen through, of x and of y: those of its own
    /// axes where it is on such, moved and scaled as it is, and else the common
    /// ones, which -1 asks for. Nothing for a line that is not drawn.
    [[nodiscard]] std::optional<std::array<Span, 2>> lineView(int line);
    /// The value under a pane pixel, x and y, through the axes as they are
    /// drawn -- or through the window of `line` where it has one of its own,
    /// for a host that places something by a line's y. Not clamped to the
    /// pane; nothing for a line that is not drawn.
    [[nodiscard]] std::optional<Point> dataAt(double px, double py, int line = -1);
    /// Where the value (`x`, `y`) is drawn, in pane pixels: the inverse of
    /// dataAt. Nothing for a value a logarithmic axis has no place for.
    [[nodiscard]] std::optional<Point> pixelAt(double x, double y, int line = -1);

    /// The line drawn nearest (`px`, `py`), within `reach` pixels, or -1.
    /// A pointer inside a folded bar hits that line, the front one of any.
    [[nodiscard]] int lineAt(double px, double py, double reach = 12.0);
    /// What is under (`px`, `py`): the point of a scatter whose dot covers it,
    /// the last drawn of any -- or a folded bar that covers it, on the nearer
    /// edge of its envelope -- or else the point or sample nearest it, within
    /// `reach` pixels. `pointsOnly` asks of the scatters alone.
    [[nodiscard]] std::optional<Picked> pointAt(double px, double py, double reach = 12.0,
                                                bool pointsOnly = false);

    // --- a scatter's selection ------------------------------------------------
    /// The points of `line` selected, by element, ascending.
    [[nodiscard]] std::vector<long long> selection(int line) const;
    [[nodiscard]] long long selectionCount(int line) const;
    /// Select these points of `line`, and no others of it.
    void setSelection(int line, std::span<const long long> elements);
    /// Nothing selected anywhere.
    void clearSelection();
    /// The points the box between two pane points holds, drawn as the pane
    /// draws them now: by line in the order drawn, each line's ascending. What
    /// a band with Shift would select, for a host whose band is its own.
    [[nodiscard]] std::vector<PointRef> pointsIn(double px0, double py0, double px1, double py1);

    /// A reference, and the number it keeps until it is removed: a number
    /// rather than a place, so removing one leaves every other's alone.
    int addReference(const Reference& reference);
    /// Whether `id` named one.
    bool setReference(int id, const Reference& reference);
    [[nodiscard]] std::optional<Reference> reference(int id) const;
    bool removeReference(int id);
    void clearReferences();
    /// Every reference's number, in the order they are drawn.
    [[nodiscard]] std::vector<int> referenceIds() const;
    /// The reference under (`px`, `py`), within `reach` of its mark: a tag
    /// before a mark, a mark before the inside of a box, and of two marks the
    /// nearer. Tags are where the last scene has them.
    [[nodiscard]] std::optional<ReferenceHit> referenceAt(double px, double py, double reach);
    /// Counts every change of any selection, by a gesture or by a call: what a
    /// host compares to know whether to ask again.
    [[nodiscard]] std::uint64_t selectionVersion() const { return selectionVersion_; }
    /// What drawing scatters has visited, summed over every frame: what the
    /// tests and the bench hold the walk to, as Plot::columnsFolded.
    [[nodiscard]] const PointWalk& pointsWalked() const { return pointsWalked_; }

    // --- a view, written down ------------------------------------------------
    /// The settings, every line's settings and the window, as JSON -- or,
    /// without `lines`, the settings and the window alone: the view of a
    /// quantity a host remembers apart from the lines it will make again,
    /// which restore() then leaves as they are.
    [[nodiscard]] std::string state(bool lines = true) const;
    /// Put back what state() wrote. A setting this build does not know is
    /// passed over and costs that setting, not the view. False when `json` is
    /// not a view at all.
    bool restore(const std::string& json);

private:
    struct ColumnMemory
    {
        ColumnGrid grid;
        std::vector<unsigned char> filled;
    };
    /// One line's bars, and what the stroke beside them needs to know.
    struct LineBars
    {
        /// Two corners a bar, in the pane as it is before a flip.
        std::vector<Point> corners;
        /// The columns folded, reaching past the pane by `margin` either side,
        /// and which of them are bars.
        ColumnGrid grid;
        std::vector<unsigned char> dense;
        int margin = 0;
        /// Whether what was decided counts as what this line last drew, which
        /// a picture's does not; and then what that was.
        bool remember = false;
        std::optional<ColumnMemory> memory;
    };
    /// A scatter's selection: a bit an element, and what it is as the tree
    /// last drawn sees it.
    struct Chosen
    {
        std::vector<std::uint64_t> bits;
        long long count = 0;
        PointSelection onTree;
        bool stale = true;
    };

    struct Layout;
    struct LineWindow;

    /// Ask the source which lines are drawn and what they span, once, and set
    /// the axes' bounds from the answers. Every entry point that reads the
    /// lines starts here, and nothing after it asks the source again for what
    /// it holds: the viewer's Plot tab is ten thousand lines, and a question
    /// asked per line inside a loop over the lines is a hundred million.
    void refresh();
    /// Whether the line drawn at `position` is drawn on the common window, and
    /// whether its extent is part of that window's whole -- which a moved
    /// line's still is.
    [[nodiscard]] bool commonLine(int position) const;
    [[nodiscard]] bool spansCommon(int position) const;
    /// The side axis the line is drawn against: its group, a negative key of
    /// its own when it asked for an axis alone, or nought on the common axis.
    [[nodiscard]] int axisKeyOf(int line) const;
    [[nodiscard]] std::vector<int> linesOnAxis(int group) const;
    void holdSideAxes();
    /// The window the line drawn at `position` is drawn in; with `always`, the
    /// one it would have if it were moved by nothing, which for a line on the
    /// common axis is that axis's view.
    [[nodiscard]] LineWindow windowOf(int position, bool always = false) const;
    /// Where a line is among those drawn, or -1.
    [[nodiscard]] int positionOf(int line) const;
    [[nodiscard]] std::string reason() const;
    /// What a line is seen through, or with -1 the common axes.
    struct Seen
    {
        Span x;
        Span y;
        bool yLog = false;
    };
    [[nodiscard]] std::optional<Seen> seenOn(int line) const;
    [[nodiscard]] double commonFraction(double value) const;
    /// Whether any line drawn is on the common x axis, or none is drawn.
    [[nodiscard]] bool anyOnCommonX() const;
    /// The window of x of the line drawn at `position`, which is on an x axis
    /// of its own.
    [[nodiscard]] Span xWindowOf(int position) const;
    /// Tell the source what is on screen: the common window, and those of the
    /// lines with an x axis of their own.
    void tellView();
    /// Have a line projected in its own window, where it has one.
    static void drawnIn(PlotLine& line, const LineWindow& window);
    /// What a line comes to in a frame.
    struct DrawnStroke;
    [[nodiscard]] Layout layout() const;
    [[nodiscard]] PlotView paneView(const Layout& layout) const;
    [[nodiscard]] Scene compose(const SceneRequest& request);
    /// What a frame draws of each line that is one: the others are empty.
    void drawStrokes(const PlotView& upright, const PlotView& pane, const Layout& layout,
                     const SceneRequest& request, std::vector<DrawnStroke>& out,
                     const std::vector<char>* redraw = nullptr) const;
    /// ...and of the one at `position`. Lines are drawn at once on several
    /// threads, so what one leaves for the next frame is in `out` as well.
    void drawStroke(int position, const PlotView& upright, const PlotView& pane,
                    const Layout& layout, const SceneRequest& request, DrawnStroke& out) const;
    /// `line` as bars in `view`, or false when it is to be stroked.
    [[nodiscard]] bool barsOf(int index, const PlotLine& line, const PlotView& view,
                              LineBars& out) const;
    /// The numbers a band being drawn writes beside itself (PlotBand.qml).
    void bandReadout(Scene& scene, const Layout& layout) const;
    [[nodiscard]] PaneRect bandRectangle(const PaneRect& area) const;
    /// `text` cut to `width` in `role`'s face, with an ellipsis at its end
    /// or, `middle`, in its middle -- as Qt elides a Text.
    /// `elided`, cut in the middle, keeping a trailing ` [units]` whole while
    /// they take no more than half of `width`.
    [[nodiscard]] std::string elidedKeepingUnits(const std::string& text, double width,
                                                 TextRole role) const;
    [[nodiscard]] std::string elided(const std::string& text, double width, TextRole role,
                                     bool middle = false) const;
    /// `text` broken into lines no wider than `width` in `role`'s face.
    [[nodiscard]] std::vector<std::string> wrapped(const std::string& text, double width,
                                                   TextRole role) const;
    /// A scatter's points drawn for a scene, as markers or as an image.
    void drawScatter(int position, const PlotView& upright, const PlotView& pane,
                     const LineWindow& window, const Layout& layout, const SceneRequest& request,
                     DrawnLine& out);
    /// The view a line drawn at `position` is drawn in, upright: the pane's,
    /// with the line's own y where it has one.
    [[nodiscard]] PlotView viewOf(const PlotView& upright, const LineWindow& window) const;
    /// The point of the scatter drawn at `position` under (`px`, `py`) on the
    /// pane, in pane pixels from its corner, within `reach`: its slot, its
    /// distance, and whether its dot covers the pointer.
    [[nodiscard]] std::optional<PointPick> pickAt(int position, const PlotView& pane, double px,
                                                  double py, double reach,
                                                  const PointTree** tree = nullptr);
    /// Where the point (`x`, `y`) of the line drawn at `position` is drawn, in
    /// pane pixels from its corner.
    [[nodiscard]] Point placeOn(int position, const PlotView& pane, double x, double y) const;

    // The kinds that are neither a line nor a scatter -- a path -- each drawn,
    // read, picked and fitted by one function that asks which kind it is,
    // in FigureKinds.cpp, rather than by a branch in every loop over the lines.

    /// Whether a line of `kind` is one of those.
    [[nodiscard]] static bool shaped(LineKind kind)
    {
        return kind != LineKind::Line && kind != LineKind::Points;
    }
    /// The line drawn at `position`, of one of those kinds, drawn for a scene.
    void drawShape(int position, const PlotView& upright, const PlotView& pane,
                   const LineWindow& window, const Layout& layout, const SceneRequest& request,
                   DrawnLine& out);
    /// What the line drawn at `position` has nearest (`px`, `py`), in pane
    /// pixels from its corner: where, what, and how far.
    struct ShapePick
    {
        double x = 0.0;
        double y = 0.0;
        double px = 0.0;
        double py = 0.0;
        long long element = -1;
        double value = std::numeric_limits<double>::quiet_NaN();
        /// From the pointer, in pixels.
        double distance = std::numeric_limits<double>::infinity();
        /// Whether what it found is under the pointer, which beats anything
        /// only near it, as a scatter's dot does.
        bool covers = false;
        /// What it is read as, where that is a span rather than a value: a
        /// bin's edges, a band's two curves.
        std::optional<Span> xRange;
        std::optional<Span> yRange;
        /// An envelope's mean there, read after its two curves.
        double mean = std::numeric_limits<double>::quiet_NaN();
    };
    [[nodiscard]] std::optional<ShapePick> pickShape(int position, const PlotView& pane, double px,
                                                     double py) const;
    /// The least and greatest y the line drawn at `position` has over x from
    /// `low` to `high`, for setXView; nothing when it has none there.
    [[nodiscard]] std::optional<Span> shapeYWithin(int position, double low, double high) const;
    /// The selection of `line` as `tree` sees it, worked out again when either
    /// has changed; null when nothing of it is selected.
    [[nodiscard]] const PointSelection* selectionOf(int line, const PointTree& tree);
    /// What the colour axis runs between, on which scale, and whether any drawn
    /// scatter is coloured through it.
    [[nodiscard]] bool colourWindow(double& low, double& high) const;
    /// What `value` is drawn in on the colour axis, or colourMissing.
    [[nodiscard]] Rgba valueColour(double value) const;
    /// What line `line`, drawn `position`th, is drawn in: its value's colour
    /// when it is on the colour axis, else its own or its series'.
    [[nodiscard]] Rgba lineColour(int line, int position) const;
    /// What the band between two pane points holds, by scatter: each a set
    /// of its elements as bits.
    [[nodiscard]] std::vector<std::pair<int, std::vector<std::uint64_t>>> bandPoints(Point from,
                                                                                     Point to);
    /// Select what the band between two pane points holds.
    void selectBand(Point from, Point to, bool adding);
    /// Select the point under a click, or toggle it; or clear, on nothing.
    void selectClick(double px, double py, bool toggle);
    /// Whether the line drawn at `position` is a scatter the pointer selects
    /// from.
    [[nodiscard]] bool selectable(std::size_t position) const;
    /// ...and whether any drawn line is.
    [[nodiscard]] bool anySelectable() const;
    /// The marker line `line`, of `series`, is drawn with, in pane pixels: its
    /// shape, and a radius wider by what a highlighted stroke is wider by.
    [[nodiscard]] Marker markerOf(int line, int series) const;
    void scaleLine(int line, double py, double factor);
    void shiftLine(int line, double dy);
    void ensureLine(int line);

    Plot plot_;
    LineSource* source_ = nullptr;
    /// What refresh() found about each line drawn, in drawing order.
    struct Drawn
    {
        int line = -1;
        LineExtent extent;
        Span x;
        double xPositive = 0.0;
        LineKind kind = LineKind::Line;
        /// A scatter's values or a map's, which the colour axis runs over.
        LineExtent values;
        /// Whether it is on an x axis of its own: asked to be, and not alone.
        bool ownX = false;
    };
    std::vector<Drawn> drawn_;
    /// The references by number, in the order they were added.
    std::vector<std::pair<int, Reference>> references_;
    /// Where the last scene has their tags.
    std::vector<std::pair<int, PaneRect>> tags_;
    [[nodiscard]] std::vector<std::pair<int, Reference>>::iterator referenceOf(int id);
    /// What `reference` is drawn on: the common axes, or its line's. None
    /// when its line is not drawn.
    [[nodiscard]] std::optional<ReferenceFrame>
    referenceFrame(const Reference& reference, const PaneRect& area, Rgba ink) const;
    int nextReference_ = 0;
    /// The host's ticks for x and for y, by FigureAxis; none for the axis's own.
    struct NamedTicks
    {
        std::vector<double> values;
        std::vector<std::string> labels;
    };
    std::optional<NamedTicks> namedTicks_[2];
    /// The ticks for one common axis: the host's, when it named them, or the
    /// axis's own over `extent` pixels.
    [[nodiscard]] TickSet ticksOn(FigureAxis axis, double extent, bool up,
                                  const TickStyle& style) const;
    /// What the numbers of any axis are spaced by: the style's, and what the
    /// host's measure says of a digit and of a number.
    [[nodiscard]] TickStyle tickStyle() const;
    [[nodiscard]] double widthOf(const TickLabel& label) const;
    /// Numbers as they are read: with a comma before their decimals where
    /// that is set (FigureSettings::decimalComma).
    [[nodiscard]] std::string pointed(std::string text) const;
    [[nodiscard]] TickLabel pointed(TickLabel label) const;
    [[nodiscard]] TickSet pointed(TickSet ticks) const;
    Camera camera_;
    /// Whether some line was on the common x axis when the window was last
    /// looked at; none before it was, or since one was restored.
    std::optional<bool> commonX_;
    FigureSettings settings_;
    std::vector<LineSettings> lines_;
    /// A side axis the reader has dragged: the share of its home window it
    /// shows, held until the view is reset.
    struct AxisHold
    {
        bool held = false;
        double bottom = 0.0;
        double top = 1.0;
    };
    std::map<int, AxisHold> axisHolds_;
    /// What each line's columns last answered, by the line's number: see
    /// filledColumns. Renumbered as a line is removed, and forgotten with the
    /// lines and with the source, as pointMemory_ is.
    std::map<int, ColumnMemory> columnMemory_;
    /// What is selected of each scatter, by the line's number, as lineSettings.
    std::map<int, Chosen> selections_;
    std::uint64_t selectionVersion_ = 0;
    /// The selections as they were before the last click changed them, which a
    /// double click puts back: its first click was not a selection.
    std::optional<std::map<int, Chosen>> beforeClick_;
    PointScratch pointScratch_;
    /// What each scatter's last frame on the pane knew whole, by the line's
    /// number, so a pan walks only what it uncovers.
    std::map<int, PointMemory> pointMemory_;
    /// The squares a frame's scatters drew round their selected points under
    /// SelectionStyle::Mark, each a centre on the pane and a half side: found
    /// where the points are placed, painted with the marks.
    std::vector<std::pair<Point, double>> selectionMarks_;
    /// The scatters a frame drew whose points are not in the scatter's
    /// colour -- by value or by colours of their own -- whose swatch is
    /// therefore drawn in ink.
    std::vector<int> inked_;
    /// The labelled points a frame's scatters drew, in the order drawn, each
    /// to be labelled beside where it is if nothing labelled after it is
    /// there already.
    struct Labelled
    {
        int line = -1;
        std::uint32_t element = 0;
        Point centre;
        double reach = 0.0;
    };
    std::vector<Labelled> labelled_;
    PointWalk pointsWalked_;
    FigureStyle style_;
    TextMeasure measure_;
    bool approximate_ = true;
    double width_ = 640.0;
    double height_ = 400.0;
    double pixelRatio_ = 1.0;
    // What a gesture in progress is doing.
    enum class Drag
    {
        None,
        Pan,
        Band,
        Line,
    };
    Drag drag_ = Drag::None;
    Point pressed_;
    Point last_;
    int dragLine_ = -1;
    bool moved_ = false;
    /// Whether a right press has gone far enough to be a band.
    bool banding_ = false;
    /// Which pane directions the band in progress will zoom. The wheel's
    /// choice, from the modifiers of the latest move.
    ZoomAxes bandAxes_ = ZoomAxes::Both;
    /// Whether the band selects rather than zooms, and adds to what is
    /// selected rather than replacing it.
    bool selecting_ = false;
    bool adding_ = false;
    /// The button the band was drawn with.
    Button bandWith_ = Button::Right;
    bool controlClick_ = false;
    std::optional<Point> pointer_;
    /// The envelope edge a folded bar last read, kept while the pointer stays
    /// in that column of that line.
    struct BarHold
    {
        int line = -1;
        double column = 0.0;
        bool high = false;
    };
    BarHold barHold_;
    /// Bars of the last pane scene, front last, for a pick that is not a scene.
    struct PickBars
    {
        int line = -1;
        std::vector<Point> bars;
    };
    std::vector<PickBars> pickBars_;
    std::uint64_t pickStamp_ = 0;
    /// What generation() and linesGeneration() count: every change to the
    /// figure, every move of the pointer, and what each answer was last made
    /// of -- so that asking twice with nothing between answers the same.
    std::uint64_t version_ = 1;
    std::uint64_t pointerVersion_ = 0;
    mutable std::uint64_t linesGeneration_ = 1;
    mutable std::uint64_t generation_ = 1;
    mutable std::uint64_t seenVersion_ = 0;
    mutable std::uint64_t seenSource_ = 0;
    mutable std::uint64_t seenLines_ = 0;
    mutable std::uint64_t seenPointer_ = 0;
    /// Moves when the view, the size or a figure setting changes: every line
    /// is drawn again. A line's own settings move `lineStamp_` instead.
    std::uint64_t viewStamp_ = 1;
    std::vector<std::uint64_t> lineStamp_;
    long long linesDrawn_ = 0;
    /// A change to the figure: everything drawn may differ.
    void touched()
    {
        ++version_;
        ++viewStamp_;
    }
    /// A change to one line: the others may keep the drawing they have.
    void touchedLine(int line);
    /// What a drawing of `line` is at, for a host that keeps its shapes.
    [[nodiscard]] std::uint64_t stampOf(int line) const;
    /// What the last scene that drew its lines left for the rest of a scene,
    /// kept for one that leaves them out (SceneRequest::linesHeld).
    struct HeldLines;
    std::unique_ptr<HeldLines> heldLines_;
    /// Copies of drawn values with the line's factor and offset applied.
    /// Held lines point into these until the next frame that draws the lines
    /// again.
    struct TransformCopy
    {
        std::vector<double> values;
        std::vector<double> xs;
        std::vector<double> axis;
        std::vector<double> closer;
    };
    mutable std::vector<TransformCopy> transformCopies_;
    /// The front bar under (`px`, `py`) of the last pane scene, if any.
    [[nodiscard]] std::optional<std::array<double, 5>> barAt(double px, double py);
    [[nodiscard]] double mapX(int line, double x) const;
    [[nodiscard]] double mapY(int line, double y) const;
    [[nodiscard]] double unmapX(int line, double x) const;
    [[nodiscard]] double unmapY(int line, double y) const;
    [[nodiscard]] bool identityX(int line) const;
    [[nodiscard]] bool identityY(int line) const;
    [[nodiscard]] Span unmapXSpan(int line, double low, double high) const;
    void applyLineTransform(int position, int line, PlotLine& drawn, PlotAxis& axis) const;
    void applyLineTransform(int line, PlotLine& drawn, PlotAxis& axis, TransformCopy& copy) const;
    /// The display grid inverse-mapped through the line's x transform, for a
    /// source that folds in the data's x. Nothing when that is no ColumnGrid.
    [[nodiscard]] std::optional<ColumnGrid> dataGridOf(int line, const ColumnGrid& display) const;
};

} // namespace plotcore
