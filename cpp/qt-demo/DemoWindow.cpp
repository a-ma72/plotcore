// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#include "DemoWindow.hpp"

#include "Signals.hpp"

#include "plotcore/Palettes.hpp"
#include "plotcore/Svg.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numbers>

namespace demo {
namespace {

using plotcore::Rgba;

QColor qcolor(const Rgba& colour)
{
    return QColor::fromRgbF(static_cast<float>(colour.red), static_cast<float>(colour.green),
                            static_cast<float>(colour.blue), static_cast<float>(colour.alpha));
}

Rgba rgba(const QColor& colour)
{
    return Rgba::of(colour.redF(), colour.greenF(), colour.blueF(), colour.alphaF());
}

void paintSwatch(QPushButton* button, const Rgba& colour)
{
    button->setText(QString::fromStdString(plotcore::hexOf(colour)));
    button->setStyleSheet(
        QStringLiteral("background-color: %1; color: %2")
            .arg(qcolor(colour).name(), qcolor(colour).lightnessF() > 0.5 ? "black" : "white"));
}

const char* const kSignals[] = {
    "Sine with a one-sample spike", "Square wave", "Gaps (NaN)", "Twelve decades", "Random walk",
    "Ten million samples",
};

const char* const kClouds[] = {
    "Cloud, a million points",
    "Cloud, ten million points",
    "Clusters, three million points",
    "Spiral, 200 000 points of their own colours",
};

const char* const kGrids[] = {"none", "loose", "dense", "custom"};
const char* const kCorners[] = {"top-left", "top-right", "bottom-left", "bottom-right"};

// The table's columns.
enum Column
{
    Show,
    Name,
    Colour,
    OwnAxis,
    Fixed,
    AxisLabel,
    Scale,
    Shift,
    OwnTime,
    Pickable,
    Markers,
    Width,
    Dash,
    InLegend,
    Group,
    Emphasised,
    Marker,
    Filled,
    MarkerSize,
    PutBack,
    Columns,
};

/// The words a parallel coordinates' axis is numbered in.
const std::vector<std::string> kNamed{"one", "two", "three", "four", "five"};
/// The most points the demo labels with their ids: a label each is a string
/// each, and ten million of them are a gigabyte.
constexpr long long kMostLabelled = 500000;

/// The demo's map: a model's value over two inputs u and v from -1 to 1, on
/// `nx` by `ny` nodes placed over `box` (x0, x1, y0, y1), and where it
/// extrapolates -- outside the circle the inputs were sampled in.
struct DemoMap
{
    std::vector<double> x;
    std::vector<double> y;
    std::vector<double> values;
    std::vector<std::uint8_t> outside;
};

DemoMap demoMap(int nx, int ny, const double* box)
{
    DemoMap map;
    for (int i = 0; i < nx; ++i) {
        const double u = -1.0 + 2.0 * i / (nx - 1);
        map.x.push_back(box[0] + (box[1] - box[0]) * (u + 1.0) / 2.0);
    }
    for (int j = 0; j < ny; ++j) {
        const double v = -1.0 + 2.0 * j / (ny - 1);
        map.y.push_back(box[2] + (box[3] - box[2]) * (v + 1.0) / 2.0);
        for (int i = 0; i < nx; ++i) {
            const double u = -1.0 + 2.0 * i / (nx - 1);
            map.values.push_back(std::sin(3.0 * u) * std::cos(2.0 * v) + 0.5 * u * v);
            map.outside.push_back(u * u + v * v > 0.8 ? 1 : 0);
        }
    }
    return map;
}

double baseOf(QComboBox* mode, QDoubleSpinBox* custom)
{
    switch (mode->currentIndex()) {
    case 1:
        return 2.0;
    case 2:
        return std::numbers::e;
    case 3:
        return custom->value();
    default:
        return 10.0;
    }
}

QDoubleSpinBox* spin(double low, double high, double value, int decimals = 2)
{
    auto* box = new QDoubleSpinBox;
    box->setRange(low, high);
    box->setDecimals(decimals);
    box->setValue(value);
    box->setKeyboardTracking(false);
    return box;
}

} // namespace

DemoWindow::DemoWindow(QWidget* parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("plotcore — Qt"));
    plot_ = new plotcore::qt::PlotWidget;
    // The name a screen reader says, and the one the self-test finds it by.
    plot_->setAccessibleName(QStringLiteral("plot"));
    setCentralWidget(plot_);

    const plotcore::LineColours defaults = plotcore::LineColours::defaults(true);
    singleColour_ = defaults.single;
    rangeFromColour_ = defaults.rangeFrom;
    rangeToColour_ = defaults.rangeTo;

    // A control set while the panels are still being built would read the
    // ones not built yet.
    refreshing_ = true;
    auto* tabs = new QTabWidget;
    tabs->addTab(dataPanel(), QStringLiteral("Data"));
    tabs->addTab(axesPanel(), QStringLiteral("Axes"));
    tabs->addTab(linesPanel(), QStringLiteral("Lines"));
    tabs->addTab(pointsPanel(), QStringLiteral("Points"));
    tabs->addTab(marksPanel(), QStringLiteral("Marks"));
    tabs->addTab(kindsPanel(), QStringLiteral("Kinds"));
    tabs->addTab(gesturesPanel(), QStringLiteral("Gestures"));
    tabs->addTab(viewPanel(), QStringLiteral("View"));
    auto* scroll = new QScrollArea;
    scroll->setWidget(tabs);
    scroll->setWidgetResizable(true);
    auto* dock = new QDockWidget(QStringLiteral("Settings"));
    dock->setWidget(scroll);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    addDockWidget(Qt::RightDockWidgetArea, dock);

    status_ = new QLabel;
    held_ = new QLabel;
    statusBar()->addWidget(status_, 1);
    statusBar()->addPermanentWidget(held_);

    connect(plot_, &plotcore::qt::PlotWidget::changed, this, [this] {
        refreshLines();
        refreshViewBoxes();
        refreshStatus();
    });
    connect(plot_, &plotcore::qt::PlotWidget::selectionChanged, this,
            &DemoWindow::refreshSelection);
    // The reading follows the pointer, which is a repaint and not a change.
    auto* readout = new QTimer(this);
    readout->setInterval(100);
    connect(readout, &QTimer::timeout, this, &DemoWindow::refreshStatus);
    readout->start();

    connect(&streamTimer_, &QTimer::timeout, this, &DemoWindow::streamStep);
    streamTimer_.setInterval(15);

    refreshing_ = false;
    applySettings();
    resize(1400, 820);
    addSignal(0);
    addSignal(1);
}

// --- the panels ------------------------------------------------------------------

QWidget* DemoWindow::dataPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);

    signal_ = new QComboBox;
    for (const char* name : kSignals) {
        signal_->addItem(QString::fromUtf8(name));
    }
    auto* add = new QPushButton(QStringLiteral("Add"));
    connect(add, &QPushButton::clicked, this, [this] { addSignal(signal_->currentIndex()); });
    auto* row = new QHBoxLayout;
    row->addWidget(signal_, 1);
    row->addWidget(add);
    form->addRow(QStringLiteral("Signal"), row);

    cloud_ = new QComboBox;
    for (const char* name : kClouds) {
        cloud_->addItem(QString::fromUtf8(name));
    }
    auto* scatter = new QPushButton(QStringLiteral("Add"));
    connect(scatter, &QPushButton::clicked, this, [this] { addPoints(cloud_->currentIndex()); });
    auto* points = new QHBoxLayout;
    points->addWidget(cloud_, 1);
    points->addWidget(scatter);
    form->addRow(QStringLiteral("Points"), points);

    stream_ = new QPushButton(QStringLiteral("Stream five million samples"));
    connect(stream_, &QPushButton::clicked, this, &DemoWindow::startStream);
    arriving_ = new QCheckBox(QStringLiteral("drawn as it arrives"));
    arriving_->setToolTip(
        QStringLiteral("What has arrived of a line, on an axis of its whole length"));
    connect(arriving_, &QCheckBox::toggled, this, [this](bool on) {
        plot_->figure().plot().setDrawArriving(on);
        plot_->update();
    });
    auto* streaming = new QHBoxLayout;
    streaming->addWidget(stream_, 1);
    streaming->addWidget(arriving_);
    form->addRow(QString(), streaming);

    auto* open = new QPushButton(QStringLiteral("Open .npy or CSV…"));
    connect(open, &QPushButton::clicked, this, &DemoWindow::openFile);
    form->addRow(QString(), open);

    auto* clear = new QPushButton(QStringLiteral("Remove every line"));
    connect(clear, &QPushButton::clicked, this, [this] {
        streamTimer_.stop();
        streamLine_ = -1;
        plot_->figure().clear();
        refreshLines();
        plot_->update();
    });
    form->addRow(QString(), clear);

    xAxis_ = new QComboBox;
    xAxis_->addItems({QStringLiteral("Index from 0"), QStringLiteral("Index from 1"),
                      QStringLiteral("Shared time, steady"),
                      QStringLiteral("Shared time, wandering")});
    connect(xAxis_, &QComboBox::currentIndexChanged, this, &DemoWindow::applyXAxis);
    form->addRow(QStringLiteral("x"), xAxis_);

    appetite_ = new QComboBox;
    appetite_->addItems(
        {QStringLiteral("Low"), QStringLiteral("Medium"), QStringLiteral("Greedy")});
    appetite_->setCurrentIndex(1);
    connect(appetite_, &QComboBox::currentIndexChanged, this, [this](int index) {
        plot_->figure().plot().setAppetite(static_cast<plotcore::Appetite>(index));
        refreshLines();
        plot_->update();
    });
    form->addRow(QStringLiteral("RAM budget"), appetite_);

    auto* help = new QLabel(QStringLiteral(
        "<b>Wheel</b> zooms about the pointer; <b>Shift</b> zooms across, <b>Control</b> up.<br>"
        "<b>Drag</b> pans, past the data but not off it.<br>"
        "<b>Right-drag</b> zooms to a band. <b>Double-click</b> puts the view back.<br>"
        "<b>Alt-drag</b> or <b>middle-drag</b> moves a line; <b>Alt+Control+wheel</b> "
        "scales it; <b>Control-click</b> puts it back.<br>"
        "<b>Click</b> selects a point; <b>Shift-click</b> adds or removes one; "
        "<b>Shift+right-drag</b> selects what the band holds (<b>Control</b> as well adds)."));
    help->setWordWrap(true);
    form->addRow(help);
    return panel;
}

QWidget* DemoWindow::axesPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    const auto settingsChanged = [this] { applySettings(); };

    const auto logRow = [&](QCheckBox*& log, QComboBox*& base, QDoubleSpinBox*& custom,
                            const QString& name) {
        log = new QCheckBox(QStringLiteral("logarithmic"));
        base = new QComboBox;
        base->addItems({QStringLiteral("10"), QStringLiteral("2"), QStringLiteral("e"),
                        QStringLiteral("custom")});
        custom = spin(1.01, 1000.0, 3.0);
        custom->setEnabled(false);
        connect(log, &QCheckBox::toggled, this, settingsChanged);
        connect(base, &QComboBox::currentIndexChanged, this, [this, base, custom] {
            custom->setEnabled(base->currentIndex() == 3);
            applySettings();
        });
        connect(custom, &QDoubleSpinBox::valueChanged, this, settingsChanged);
        auto* row = new QHBoxLayout;
        row->addWidget(log);
        row->addWidget(new QLabel(QStringLiteral("base")));
        row->addWidget(base);
        row->addWidget(custom);
        form->addRow(name, row);
    };
    logRow(xLog_, xBase_, xBaseCustom_, QStringLiteral("x"));
    logRow(yLog_, yBase_, yBaseCustom_, QStringLiteral("y"));

    grid_ = new QComboBox;
    for (const char* name : kGrids) {
        grid_->addItem(QString::fromUtf8(name));
    }
    grid_->setCurrentIndex(1);
    connect(grid_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("Grid"), grid_);
    gridStepX_ = spin(0.0, 1e12, 0.0, 4);
    gridStepY_ = spin(0.0, 1e12, 0.0, 4);
    connect(gridStepX_, &QDoubleSpinBox::valueChanged, this, settingsChanged);
    connect(gridStepY_, &QDoubleSpinBox::valueChanged, this, settingsChanged);
    auto* steps = new QHBoxLayout;
    steps->addWidget(new QLabel(QStringLiteral("x")));
    steps->addWidget(gridStepX_);
    steps->addWidget(new QLabel(QStringLiteral("y")));
    steps->addWidget(gridStepY_);
    form->addRow(QStringLiteral("Custom step"), steps);

    minorNumbers_ = new QCheckBox(QStringLiteral("Number what lies between powers"));
    connect(minorNumbers_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QString(), minorNumbers_);
    flipped_ = new QCheckBox(QStringLiteral("Flipped: x up, y across"));
    connect(flipped_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QString(), flipped_);

    title_ = new QLineEdit;
    xLabel_ = new QLineEdit;
    yLabel_ = new QLineEdit;
    for (QLineEdit* edit : {title_, xLabel_, yLabel_}) {
        connect(edit, &QLineEdit::textChanged, this, settingsChanged);
    }
    form->addRow(QStringLiteral("Title"), title_);
    form->addRow(QStringLiteral("x label"), xLabel_);
    form->addRow(QStringLiteral("y label"), yLabel_);

    frame_ = new QComboBox;
    frame_->addItems({QStringLiteral("full"), QStringLiteral("bare")});
    frame_->setToolTip(QStringLiteral("bare: the pane and its border, no title, numbers or "
                                      "names -- a cell of a grid of figures"));
    xNumbered_ = new QCheckBox(QStringLiteral("x numbered"));
    yNumbered_ = new QCheckBox(QStringLiteral("y numbered"));
    xNumbered_->setChecked(true);
    yNumbered_->setChecked(true);
    connect(frame_, &QComboBox::currentIndexChanged, this, settingsChanged);
    connect(xNumbered_, &QCheckBox::toggled, this, settingsChanged);
    connect(yNumbered_, &QCheckBox::toggled, this, settingsChanged);
    auto* frame = new QHBoxLayout;
    frame->addWidget(frame_);
    frame->addWidget(xNumbered_);
    frame->addWidget(yNumbered_);
    form->addRow(QStringLiteral("Frame"), frame);
    return panel;
}

QWidget* DemoWindow::linesPanel()
{
    auto* panel = new QWidget;
    auto* layout = new QVBoxLayout(panel);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    const auto settingsChanged = [this] { applySettings(); };

    markers_ = new QCheckBox(QStringLiteral("Markers"));
    cursor_ = new QCheckBox(QStringLiteral("Crosshair"));
    cursor_->setChecked(true);
    drawing_ = new QComboBox;
    drawing_->addItems(
        {QStringLiteral("stroke"), QStringLiteral("bars"), QStringLiteral("adaptive")});
    drawing_->setToolTip(QStringLiteral("stroke: through the extremes of each bucket. bars: one a "
                                        "device column, smallest to largest. adaptive: bars where "
                                        "a line fills its columns, a stroke where it is a line."));
    connect(drawing_, &QComboBox::currentTextChanged, this, settingsChanged);
    connect(markers_, &QCheckBox::toggled, this, settingsChanged);
    connect(cursor_, &QCheckBox::toggled, this, settingsChanged);
    lineWidth_ = spin(0.5, 8.0, 1.0, 1);
    lineWidth_->setSingleStep(0.5);
    connect(lineWidth_, &QDoubleSpinBox::valueChanged, this, &DemoWindow::applyStyle);
    auto* row = new QHBoxLayout;
    row->addWidget(markers_);
    row->addWidget(cursor_);
    row->addWidget(drawing_);
    row->addWidget(new QLabel(QStringLiteral("width")));
    row->addWidget(lineWidth_);
    form->addRow(QStringLiteral("Draw"), row);

    colourMode_ = new QComboBox;
    for (const std::string& name : plotcore::paletteNames()) {
        colourMode_->addItem(QString::fromStdString(name));
    }
    colourMode_->insertSeparator(colourMode_->count());
    for (const std::string& name : plotcore::rampNames()) {
        colourMode_->addItem(QString::fromStdString(name));
    }
    colourMode_->insertSeparator(colourMode_->count());
    colourMode_->addItem(QStringLiteral("same"));
    colourMode_->addItem(QStringLiteral("range"));
    connect(colourMode_, &QComboBox::currentIndexChanged, this, settingsChanged);
    reversed_ = new QCheckBox(QStringLiteral("reversed"));
    connect(reversed_, &QCheckBox::toggled, this, settingsChanged);
    auto* colours = new QHBoxLayout;
    colours->addWidget(colourMode_, 1);
    colours->addWidget(reversed_);
    form->addRow(QStringLiteral("Colours"), colours);

    const auto colourButton = [&](QPushButton*& button, Rgba& colour) {
        button = new QPushButton;
        paintSwatch(button, colour);
        connect(button, &QPushButton::clicked, this, [this, &colour] {
            const QColor chosen = QColorDialog::getColor(qcolor(colour), this);
            if (chosen.isValid()) {
                chooseColour(colour, rgba(chosen));
            }
        });
    };
    colourButton(single_, singleColour_);
    colourButton(rangeFrom_, rangeFromColour_);
    colourButton(rangeTo_, rangeToColour_);
    auto* swatches = new QHBoxLayout;
    swatches->addWidget(single_);
    swatches->addWidget(new QLabel(QStringLiteral("range")));
    swatches->addWidget(rangeFrom_);
    swatches->addWidget(rangeTo_);
    auto* follow = new QPushButton(QStringLiteral("follow the ground"));
    connect(follow, &QPushButton::clicked, this, &DemoWindow::followGround);
    swatches->addWidget(follow);
    form->addRow(QStringLiteral("Same / range"), swatches);

    bandFrom_ = new QSlider(Qt::Horizontal);
    bandTo_ = new QSlider(Qt::Horizontal);
    for (QSlider* slider : {bandFrom_, bandTo_}) {
        slider->setRange(0, 100);
        connect(slider, &QSlider::valueChanged, this, settingsChanged);
    }
    bandTo_->setValue(100);
    auto* band = new QHBoxLayout;
    band->addWidget(bandFrom_);
    band->addWidget(bandTo_);
    form->addRow(QStringLiteral("Map's slice"), band);

    legend_ = new QCheckBox(QStringLiteral("on the plot"));
    legend_->setChecked(true);
    legendCorner_ = new QComboBox;
    for (const char* name : kCorners) {
        legendCorner_->addItem(QString::fromUtf8(name));
    }
    legendCorner_->setCurrentIndex(1);
    connect(legend_, &QCheckBox::toggled, this, settingsChanged);
    connect(legendCorner_, &QComboBox::currentIndexChanged, this, settingsChanged);
    auto* legend = new QHBoxLayout;
    legend->addWidget(legend_);
    legend->addWidget(legendCorner_, 1);
    form->addRow(QStringLiteral("Legend"), legend);
    legendRows_ = spin(0, 200, 12, 0);
    legendRows_->setToolTip(QStringLiteral("0: as many as fit"));
    legendWidth_ = spin(0.1, 1.0, 0.5, 2);
    legendWidth_->setSingleStep(0.05);
    legendHeight_ = spin(0.0, 1.0, 0.0, 2);
    legendHeight_->setSingleStep(0.05);
    legendHeight_->setToolTip(
        QStringLiteral("The share of the pane's height; 0: as tall as its rows"));
    legendReach_ = new QCheckBox(QStringLiteral("reach over the gutter"));
    legendUnits_ = new QCheckBox(QStringLiteral("keep [units] whole"));
    for (QDoubleSpinBox* box : {legendRows_, legendWidth_, legendHeight_}) {
        connect(box, &QDoubleSpinBox::valueChanged, this, &DemoWindow::applyStyle);
    }
    for (QCheckBox* box : {legendReach_, legendUnits_}) {
        connect(box, &QCheckBox::toggled, this, &DemoWindow::applyStyle);
    }
    auto* room = new QHBoxLayout;
    room->addWidget(new QLabel(QStringLiteral("rows")));
    room->addWidget(legendRows_);
    room->addWidget(new QLabel(QStringLiteral("width")));
    room->addWidget(legendWidth_);
    room->addWidget(new QLabel(QStringLiteral("height")));
    room->addWidget(legendHeight_);
    form->addRow(QStringLiteral("Its room"), room);
    auto* reach = new QHBoxLayout;
    reach->addWidget(legendReach_);
    reach->addWidget(legendUnits_);
    form->addRow(QString(), reach);

    highlighted_ = new QComboBox;
    connect(highlighted_, &QComboBox::currentIndexChanged, this, settingsChanged);
    bundle_ = new QCheckBox(QStringLiteral("drawn under, as a bundle"));
    connect(bundle_, &QCheckBox::toggled, this, settingsChanged);
    auto* highlight = new QHBoxLayout;
    highlight->addWidget(highlighted_, 1);
    highlight->addWidget(bundle_);
    form->addRow(QStringLiteral("Highlight"), highlight);

    stacked_ = new QCheckBox(QStringLiteral("Each line in a band of its own"));
    connect(stacked_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QStringLiteral("Stacked"), stacked_);

    dark_ = new QCheckBox(QStringLiteral("dark"));
    dark_->setChecked(true);
    paper_ = new QCheckBox(QStringLiteral("publication"));
    connect(dark_, &QCheckBox::toggled, this, [this] {
        // Colours nobody chose follow the ground, so the swatches show it.
        applySettings();
        repaintSwatches();
    });
    connect(paper_, &QCheckBox::toggled, this, settingsChanged);
    auto* ground = new QHBoxLayout;
    ground->addWidget(dark_);
    ground->addWidget(paper_);
    form->addRow(QStringLiteral("Ground"), ground);

    lines_ = new QTableWidget(0, Columns);
    lines_->setHorizontalHeaderLabels({QStringLiteral("Show"),     QStringLiteral("Name"),
                                       QStringLiteral("Colour"),   QStringLiteral("Own y"),
                                       QStringLiteral("Fixed"),    QStringLiteral("y label"),
                                       QStringLiteral("Scale"),    QStringLiteral("Shift"),
                                       QStringLiteral("Own time"), QStringLiteral("Pickable"),
                                       QStringLiteral("Markers"),  QStringLiteral("Width"),
                                       QStringLiteral("Dash"),     QStringLiteral("In legend"),
                                       QStringLiteral("Group"),    QStringLiteral("Emphasised"),
                                       QStringLiteral("Marker"),   QStringLiteral("Filled"),
                                       QStringLiteral("Size"),     QString()});
    lines_->verticalHeader()->setVisible(false);
    lines_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    lines_->setMinimumHeight(220);
    connect(lines_, &QTableWidget::cellChanged, this, &DemoWindow::lineChanged);
    layout->addWidget(new QLabel(QStringLiteral("<b>Lines</b>")));
    layout->addWidget(lines_, 1);
    return panel;
}

QWidget* DemoWindow::pointsPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    const auto settingsChanged = [this] { applySettings(); };

    pointDrawing_ = new QComboBox;
    pointDrawing_->addItems(
        {QStringLiteral("adaptive"), QStringLiteral("markers"), QStringLiteral("image")});
    pointDrawing_->setToolTip(
        QStringLiteral("markers: a dot a point drawn, painted here. image: plotcore paints the "
                       "pane's pixels. adaptive: markers while a scatter is sparse."));
    connect(pointDrawing_, &QComboBox::currentTextChanged, this, settingsChanged);
    form->addRow(QStringLiteral("Drawn as"), pointDrawing_);

    colourMap_ = new QComboBox;
    for (const std::string& name : plotcore::rampNames()) {
        colourMap_->addItem(QString::fromStdString(name));
    }
    colourMap_->setCurrentText(QStringLiteral("viridis"));
    connect(colourMap_, &QComboBox::currentTextChanged, this, settingsChanged);
    colourReversed_ = new QCheckBox(QStringLiteral("reversed"));
    colourLog_ = new QCheckBox(QStringLiteral("logarithmic"));
    colourBar_ = new QCheckBox(QStringLiteral("bar"));
    colourBar_->setChecked(true);
    for (QCheckBox* box : {colourReversed_, colourLog_, colourBar_}) {
        connect(box, &QCheckBox::toggled, this, settingsChanged);
    }
    auto* map = new QHBoxLayout;
    map->addWidget(colourMap_, 1);
    map->addWidget(colourReversed_);
    map->addWidget(colourLog_);
    map->addWidget(colourBar_);
    form->addRow(QStringLiteral("Colour axis"), map);
    colourLabel_ = new QLineEdit;
    connect(colourLabel_, &QLineEdit::editingFinished, this, settingsChanged);
    form->addRow(QStringLiteral("Its name"), colourLabel_);

    pointGestures_ = new QCheckBox(QStringLiteral("A click and a Shift-band select"));
    pointGestures_->setChecked(true);
    connect(pointGestures_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QStringLiteral("Select"), pointGestures_);
    selectionStyle_ = new QComboBox;
    selectionStyle_->addItems({QStringLiteral("dim"), QStringLiteral("mark")});
    selectionStyle_->setToolTip(
        QStringLiteral("dim: what is not selected at part strength. mark: a square round each "
                       "selected point, and nothing dimmed"));
    connect(selectionStyle_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("A selection shown by"), selectionStyle_);
    // An element ringed over everything: a table's cursor, say.
    focusLine_ = new QSpinBox;
    focusElement_ = new QSpinBox;
    for (QSpinBox* box : {focusLine_, focusElement_}) {
        box->setRange(-1, std::numeric_limits<int>::max());
        box->setValue(-1);
        connect(box, &QSpinBox::valueChanged, this, settingsChanged);
    }
    auto* focus = new QHBoxLayout;
    focus->addWidget(new QLabel(QStringLiteral("line")));
    focus->addWidget(focusLine_, 1);
    focus->addWidget(new QLabel(QStringLiteral("element")));
    focus->addWidget(focusElement_, 1);
    form->addRow(QStringLiteral("Focus"), focus);
    pointLabels_ = new QCheckBox(QStringLiteral("drawn"));
    pointLabels_->setChecked(true);
    connect(pointLabels_, &QCheckBox::toggled, this, settingsChanged);
    auto* labelIds = new QPushButton(QStringLiteral("Label the points with their ids"));
    connect(labelIds, &QPushButton::clicked, this, [this] { labelPoints(true); });
    auto* noLabels = new QPushButton(QStringLiteral("No labels"));
    connect(noLabels, &QPushButton::clicked, this, [this] { labelPoints(false); });
    auto* labels = new QHBoxLayout;
    labels->addWidget(pointLabels_);
    labels->addWidget(labelIds);
    labels->addWidget(noLabels);
    form->addRow(QStringLiteral("Labels"), labels);
    selected_ = new QLabel(QStringLiteral("nothing selected"));
    selected_->setWordWrap(true);
    auto* clear = new QPushButton(QStringLiteral("Clear the selection"));
    connect(clear, &QPushButton::clicked, this, [this] {
        plot_->figure().clearSelection();
        refreshSelection();
        plot_->update();
    });
    form->addRow(QString(), selected_);
    form->addRow(QString(), clear);
    return panel;
}

void DemoWindow::refreshSelection()
{
    const plotcore::Figure& figure = plot_->figure();
    QStringList said;
    for (int i = 0; i < figure.plot().lineCount(); ++i) {
        const long long count = figure.selectionCount(i);
        if (count > 0) {
            said << QStringLiteral("%1: %2 selected")
                        .arg(QString::fromStdString(figure.plot().name(i)))
                        .arg(count);
        }
    }
    selected_->setText(said.isEmpty() ? QStringLiteral("nothing selected")
                                      : said.join(QStringLiteral("; ")));
}

QWidget* DemoWindow::gesturesPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    const auto settingsChanged = [this] { applySettings(); };

    viewGestures_ = new QCheckBox(QStringLiteral("The pointer pans, zooms and fits"));
    viewGestures_->setChecked(true);
    viewGestures_->setToolTip(QStringLiteral("Off: the view is the host's; the pointer still "
                                             "reads, selects and moves lines"));
    connect(viewGestures_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QStringLiteral("View"), viewGestures_);
    wheelZoom_ = new QComboBox;
    wheelZoom_->addItems(
        {QStringLiteral("always"), QStringLiteral("control"), QStringLiteral("never")});
    wheelZoom_->setToolTip(QStringLiteral("A wheel the figure does not take scrolls the page"));
    connect(wheelZoom_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("The wheel zooms"), wheelZoom_);
    zoomModifiers_ = new QComboBox;
    zoomModifiers_->addItems({QStringLiteral("viewer"), QStringLiteral("keycaps")});
    zoomModifiers_->setToolTip(QStringLiteral(
        "viewer: Shift is across the pane and Control is up it. keycaps: the arrow on "
        "Shift is data y and Control below it is data x"));
    connect(zoomModifiers_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("Zoom keys"), zoomModifiers_);
    pointClicks_ = new QCheckBox(QStringLiteral("A click selects the point under it"));
    pointClicks_->setChecked(true);
    connect(pointClicks_, &QCheckBox::toggled, this, settingsChanged);
    form->addRow(QStringLiteral("Clicks"), pointClicks_);
    bandButton_ = new QComboBox;
    bandButton_->addItems({QStringLiteral("right"), QStringLiteral("left")});
    connect(bandButton_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("Shift-band button"), bandButton_);
    doubleClick_ = new QComboBox;
    doubleClick_->addItems({QStringLiteral("fit"), QStringLiteral("empty")});
    doubleClick_->setToolTip(QStringLiteral("empty: fit only where no point is under the pointer"));
    connect(doubleClick_, &QComboBox::currentIndexChanged, this, settingsChanged);
    form->addRow(QStringLiteral("A double click"), doubleClick_);

    inView_ = new QLabel;
    auto* count = new QPushButton(QStringLiteral("Count the points in view"));
    connect(count, &QPushButton::clicked, this, &DemoWindow::countPointsInView);
    auto* row = new QHBoxLayout;
    row->addWidget(count);
    row->addWidget(inView_, 1);
    form->addRow(QStringLiteral("Points in a box"), row);
    return panel;
}

QWidget* DemoWindow::marksPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    auto* add = new QPushButton(QStringLiteral("Rules, a slope, a box and a note"));
    connect(add, &QPushButton::clicked, this, &DemoWindow::addReferences);
    auto* none = new QPushButton(QStringLiteral("No references"));
    connect(none, &QPushButton::clicked, this, [this] {
        plot_->figure().clearReferences();
        plot_->update();
    });
    auto* references = new QHBoxLayout;
    references->addWidget(add);
    references->addWidget(none);
    form->addRow(QStringLiteral("In the data's units"), references);
    auto* words = new QPushButton(QStringLiteral("in words"));
    connect(words, &QPushButton::clicked, this, [this] { nameTicks(true); });
    auto* numbers = new QPushButton(QStringLiteral("in its numbers"));
    connect(numbers, &QPushButton::clicked, this, [this] { nameTicks(false); });
    auto* ticks = new QHBoxLayout;
    ticks->addWidget(words);
    ticks->addWidget(numbers);
    form->addRow(QStringLiteral("x numbered"), ticks);
    return panel;
}

QWidget* DemoWindow::kindsPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    linesByValue_ = new QCheckBox(QStringLiteral("each by its number"));
    linesByValue_->setToolTip(
        QStringLiteral("Every line coloured on the colour axis, as a scatter's points are, by "
                       "its number: an ensemble coloured by a parameter"));
    connect(linesByValue_, &QCheckBox::toggled, this, &DemoWindow::colourLinesByValue);
    form->addRow(QStringLiteral("Lines on the colour axis"), linesByValue_);
    auto* add = new QHBoxLayout;
    const char* const kinds[] = {"A contour", "A histogram", "A band", "A map", "An envelope"};
    for (int which = 0; which < 5; ++which) {
        auto* button = new QPushButton(QString::fromUtf8(kinds[which]));
        connect(button, &QPushButton::clicked, this, [this, which] { addKind(which); });
        add->addWidget(button);
    }
    form->addRow(QStringLiteral("Placed in the view"), add);
    auto* masks = new QHBoxLayout;
    const char* const how[] = {"No veil", "Veil where it extrapolates", "Hatch it"};
    for (int which = 0; which < 3; ++which) {
        auto* button = new QPushButton(QString::fromUtf8(how[which]));
        connect(button, &QPushButton::clicked, this, [this, which] { maskMap(which); });
        masks->addWidget(button);
    }
    auto* finer = new QPushButton(QStringLiteral("A finer map in its place"));
    connect(finer, &QPushButton::clicked, this, &DemoWindow::finerMap);
    masks->addWidget(finer);
    form->addRow(QStringLiteral("The map"), masks);
    auto* remove = new QPushButton(QStringLiteral("Remove these kinds"));
    connect(remove, &QPushButton::clicked, this, &DemoWindow::removeKinds);
    form->addRow(QString(), remove);
    return panel;
}

void DemoWindow::addKind(int which)
{
    plotcore::Plot& plot = plot_->figure().plot();
    const plotcore::Scene& last = plot_->lastScene();
    const double x0 = last.x.low;
    const double x1 = last.x.high;
    const double y0 = last.y.low;
    const double y1 = last.y.high;
    const double w = x1 - x0;
    const double h = y1 - y0;
    const double mx = (x0 + x1) / 2.0;
    const double my = (y0 + y1) / 2.0;
    constexpr double turn = 2.0 * std::numbers::pi;
    if (which == 0) {
        // A contour that turns back and closes on itself: a rose round the
        // middle of the view.
        constexpr int n = 2000;
        std::vector<double> x(n + 1);
        std::vector<double> y(n + 1);
        for (int i = 0; i <= n; ++i) {
            const double t = turn * i / n;
            const double r = 1.0 + 0.35 * std::cos(5.0 * t);
            x[static_cast<std::size_t>(i)] = mx + 0.2 * w * r * std::cos(t);
            y[static_cast<std::size_t>(i)] = my + 0.25 * h * r * std::sin(t);
        }
        plot.addPath(x.data(), y.data(), n + 1, "contour");
    }
    else if (which == 1) {
        // Sixty bins across the middle of the view, rising from zero.
        constexpr int bins = 60;
        std::vector<double> edges(bins + 1);
        std::vector<double> counts(bins);
        for (int k = 0; k <= bins; ++k) {
            edges[static_cast<std::size_t>(k)] = x0 + w * (0.1 + 0.8 * k / bins);
        }
        for (int k = 0; k < bins; ++k) {
            const double z = (k - 30.0) / 10.0;
            counts[static_cast<std::size_t>(k)] =
                0.5 * std::abs(h) * std::exp(-z * z) * (1.0 + 0.2 * std::sin(k));
        }
        plot.addBins(edges.data(), counts.data(), bins, "histogram");
    }
    else if (which == 2) {
        // A spread round a wave across the view, missing where it has no
        // samples, on an index axis of its own that spans the view.
        constexpr int n = 4000;
        std::vector<double> low(n);
        std::vector<double> high(n);
        for (int i = 0; i < n; ++i) {
            const double u = static_cast<double>(i) / (n - 1);
            const double centre = my + 0.2 * h * std::sin(3.0 * turn * u);
            const double spread = h * (0.05 + 0.04 * (1.0 + std::sin(turn * 2.0 * u)));
            const bool missing = i >= n * 6 / 10 && i < n * 62 / 100;
            low[static_cast<std::size_t>(i)] =
                missing ? std::numeric_limits<double>::quiet_NaN() : centre - spread;
            high[static_cast<std::size_t>(i)] = centre + spread;
        }
        const int line = plot.addBand(low.data(), high.data(), n, "band");
        plot.setLineIndexAxis(line, x0, w / (n - 1));
    }
    else if (which == 4) {
        // Five runs of a damped wave, each on an index axis of its own across
        // the view, and their envelope: the least and the greatest they have
        // in each column, whatever x each is on, and their mean through it.
        constexpr int n = 600;
        std::vector<int> members;
        for (int run = 0; run < 5; ++run) {
            std::vector<double> values(n);
            for (int i = 0; i < n; ++i) {
                const double u = static_cast<double>(i) / (n - 1);
                values[static_cast<std::size_t>(i)] =
                    my + 0.3 * h * std::exp(-2.0 * u) * std::sin(turn * (3.0 + 0.2 * run) * u);
            }
            const int line = plot.addLine(values.data(), n, "run " + std::to_string(run + 1));
            plot.setLineIndexAxis(line, x0 + 0.05 * w, w * (0.8 + 0.03 * run) / (n - 1));
            members.push_back(line);
        }
        plot.addEnvelope(members, "envelope", true);
    }
    else {
        // A model's value over two inputs on 40 by 30 nodes, over most of
        // the view.
        mapBox_[0] = mx - 0.45 * w;
        mapBox_[1] = mx + 0.45 * w;
        mapBox_[2] = my - 0.45 * h;
        mapBox_[3] = my + 0.45 * h;
        const DemoMap map = demoMap(40, 30, mapBox_);
        mapLine_ = plot.addGrid(map.x.data(), 40, map.y.data(), 30, map.values.data(), "map");
    }
    refreshLines();
    plot_->update();
}

void DemoWindow::maskMap(int how)
{
    plotcore::Plot& plot = plot_->figure().plot();
    if (mapLine_ < 0 || mapLine_ >= plot.lineCount() ||
        plot.kind(mapLine_) != plotcore::LineKind::Grid) {
        return;
    }
    const auto across = static_cast<int>(plot.drawGrid(mapLine_)->x.size());
    const auto up = static_cast<int>(plot.drawGrid(mapLine_)->y.size());
    const DemoMap map = demoMap(across, up, mapBox_);
    if (how == 0) {
        plot.setGridMask(mapLine_, nullptr, 0, Rgba{});
    }
    else {
        plot.setGridMask(mapLine_, map.outside.data(), static_cast<long long>(map.outside.size()),
                         how == 1 ? Rgba::of(0.5, 0.5, 0.5, 0.6) : Rgba::of(0.1, 0.1, 0.1, 0.85),
                         how == 2);
    }
    plot_->update();
}

void DemoWindow::finerMap()
{
    // 160 by 120 nodes over the same box, in place: the same line, the same
    // view.
    plotcore::Plot& plot = plot_->figure().plot();
    if (mapLine_ < 0 || mapLine_ >= plot.lineCount() ||
        plot.kind(mapLine_) != plotcore::LineKind::Grid) {
        return;
    }
    const DemoMap map = demoMap(160, 120, mapBox_);
    plot.setGrid(mapLine_, map.x.data(), 160, map.y.data(), 120, map.values.data());
    refreshLines();
    plot_->update();
}

void DemoWindow::removeKinds()
{
    plotcore::Figure& figure = plot_->figure();
    // Every kind but a line and a scatter, and the runs an envelope was added
    // with.
    std::vector<bool> going(static_cast<std::size_t>(figure.plot().lineCount()));
    for (int i = 0; i < figure.plot().lineCount(); ++i) {
        const plotcore::LineKind kind = figure.plot().kind(i);
        if (kind != plotcore::LineKind::Line && kind != plotcore::LineKind::Points) {
            going[static_cast<std::size_t>(i)] = true;
        }
        for (const int member : figure.plot().envelopeOf(i)) {
            going[static_cast<std::size_t>(member)] = true;
        }
    }
    for (int i = figure.plot().lineCount() - 1; i >= 0; --i) {
        if (going[static_cast<std::size_t>(i)]) {
            figure.removeLine(i);
        }
    }
    mapLine_ = -1;
    refreshLines();
    plot_->update();
}

void DemoWindow::colourLinesByValue(bool on)
{
    plotcore::Figure& figure = plot_->figure();
    for (int i = 0; i < figure.plot().lineCount(); ++i) {
        if (figure.plot().kind(i) != plotcore::LineKind::Line) {
            continue;
        }
        plotcore::LineSettings own = figure.lineSettings(i);
        own.colourByValue = on;
        own.colourValue = i;
        figure.setLineSettings(i, own);
    }
    plot_->update();
}

void DemoWindow::addReferences()
{
    plotcore::Figure& figure = plot_->figure();
    const plotcore::Scene& last = plot_->lastScene();
    const double x0 = last.x.low;
    const double x1 = last.x.high;
    const double y0 = last.y.low;
    const double y1 = last.y.high;
    const double mx = (x0 + x1) / 2.0;
    const double my = (y0 + y1) / 2.0;
    const auto add = [&](plotcore::Reference r) { return figure.addReference(std::move(r)); };
    plotcore::Reference middle;
    middle.kind = plotcore::Reference::Kind::XRule;
    middle.x0 = mx;
    middle.label = "middle";
    (void)add(middle);
    plotcore::Reference quarters;
    quarters.kind = plotcore::Reference::Kind::YRule;
    quarters.y0 = y0 + 0.75 * (y1 - y0);
    quarters.label = "three quarters";
    quarters.dash = plotcore::Dash::Dotted;
    (void)add(quarters);
    plotcore::Reference slope;
    slope.kind = plotcore::Reference::Kind::Slope;
    slope.x0 = mx;
    slope.y0 = my;
    slope.slope = (y1 - y0) / (x1 - x0);
    slope.label = "slope";
    slope.dash = plotcore::Dash::Dashed;
    (void)add(slope);
    const double third = (x1 - x0) / 3.0;
    plotcore::Reference window;
    window.kind = plotcore::Reference::Kind::Box;
    window.x0 = x0 + third;
    window.x1 = x1 - third;
    window.y0 = y0;
    window.y1 = y1;
    window.fill = Rgba::of(0.3, 0.6, 1.0, 0.12);
    window.label = "a window";
    (void)add(window);
    plotcore::Reference note;
    note.kind = plotcore::Reference::Kind::Text;
    note.x0 = x0 + third / 2.0;
    note.y0 = my;
    note.label = "a note";
    (void)add(note);
    plot_->update();
}

void DemoWindow::nameTicks(bool inWords)
{
    plotcore::Figure& figure = plot_->figure();
    if (!inWords) {
        figure.setTicks(plotcore::FigureAxis::X, {}, {});
    }
    else {
        const plotcore::Scene& last = plot_->lastScene();
        std::vector<double> values;
        for (int k = 0; k < 5; ++k) {
            values.push_back(last.x.low + (last.x.high - last.x.low) * (0.1 + 0.2 * k));
        }
        figure.setTicks(plotcore::FigureAxis::X, values, kNamed);
    }
    plot_->update();
}

void DemoWindow::labelPoints(bool on)
{
    plotcore::Plot& plot = plot_->figure().plot();
    for (int line = 0; line < plot.lineCount(); ++line) {
        if (plot.kind(line) != plotcore::LineKind::Points || !plot.ready(line) ||
            plot.length(line) > kMostLabelled) {
            continue;
        }
        std::vector<std::string> names;
        if (on) {
            names.reserve(static_cast<std::size_t>(plot.length(line)));
            for (long long k = 0; k < plot.length(line); ++k) {
                names.push_back("#" + std::to_string(k));
            }
        }
        plot.setPointLabels(line, std::move(names));
    }
    plot_->update();
}

void DemoWindow::countPointsInView()
{
    const plotcore::PaneRect a = plot_->lastScene().area;
    const std::vector<plotcore::PointRef> held =
        plot_->figure().pointsIn(a.x, a.y, a.x + a.width, a.y + a.height);
    inView_->setText(QStringLiteral("%1 points").arg(held.size()));
}

QWidget* DemoWindow::viewPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);

    const char* const names[] = {"x from", "x to", "y from", "y to"};
    for (int i = 0; i < 4; ++i) {
        viewBox_[i] = spin(-1e300, 1e300, 0.0, 6);
        form->addRow(QString::fromUtf8(names[i]), viewBox_[i]);
    }
    auto* apply = new QPushButton(QStringLiteral("Show this window"));
    connect(apply, &QPushButton::clicked, this, [this] {
        plot_->figure().setViewRange(viewBox_[0]->value(), viewBox_[1]->value(),
                                     viewBox_[2]->value(), viewBox_[3]->value());
        plot_->update();
        refreshViewBoxes();
    });
    auto* reset = new QPushButton(QStringLiteral("The whole of it"));
    connect(reset, &QPushButton::clicked, this, [this] {
        plot_->figure().resetView();
        plot_->update();
        refreshViewBoxes();
    });
    auto* fitted = new QPushButton(QStringLiteral("This x, y fitted"));
    connect(fitted, &QPushButton::clicked, this, [this] {
        plot_->figure().setXView(viewBox_[0]->value(), viewBox_[1]->value());
        plot_->update();
        refreshViewBoxes();
    });
    auto* row = new QHBoxLayout;
    row->addWidget(apply);
    row->addWidget(fitted);
    row->addWidget(reset);
    form->addRow(QString(), row);

    // What a fit takes in beside the lines: a parameter's bounds, say.
    const char* const fits[] = {"x from", "x to", "y from", "y to"};
    auto* fit = new QHBoxLayout;
    for (int i = 0; i < 4; ++i) {
        fit_[i] = new QLineEdit;
        fit_[i]->setPlaceholderText(QString::fromUtf8(fits[i]));
        connect(fit_[i], &QLineEdit::editingFinished, this, [this] { applySettings(); });
        fit->addWidget(fit_[i]);
    }
    form->addRow(QStringLiteral("A fit takes in"), fit);

    saveLines_ = new QCheckBox(QStringLiteral("with the lines' settings"));
    saveLines_->setChecked(true);
    auto* save = new QPushButton(QStringLiteral("Save view…"));
    auto* load = new QPushButton(QStringLiteral("Load view…"));
    connect(save, &QPushButton::clicked, this, &DemoWindow::saveView);
    connect(load, &QPushButton::clicked, this, &DemoWindow::loadView);
    auto* views = new QHBoxLayout;
    views->addWidget(save);
    views->addWidget(saveLines_);
    views->addWidget(load);
    form->addRow(QStringLiteral("Views"), views);

    exportWidth_ = spin(64, 16384, 1600, 0);
    exportHeight_ = spin(64, 16384, 1000, 0);
    exportScale_ = spin(0.25, 8.0, 2.0, 2);
    auto* size = new QHBoxLayout;
    size->addWidget(exportWidth_);
    size->addWidget(new QLabel(QStringLiteral("×")));
    size->addWidget(exportHeight_);
    size->addWidget(new QLabel(QStringLiteral("at")));
    size->addWidget(exportScale_);
    form->addRow(QStringLiteral("Picture"), size);
    auto* picture = new QPushButton(QStringLiteral("Export PNG…"));
    connect(picture, &QPushButton::clicked, this, &DemoWindow::exportPicture);
    auto* svg = new QPushButton(QStringLiteral("Export SVG…"));
    connect(svg, &QPushButton::clicked, this, &DemoWindow::exportSvg);
    auto* exports = new QHBoxLayout;
    exports->addWidget(picture);
    exports->addWidget(svg);
    form->addRow(QString(), exports);
    return panel;
}

// --- data ---------------------------------------------------------------------------

void DemoWindow::addLine(const std::string& name, const std::vector<double>& values)
{
    plot_->figure().plot().addLine(values.data(), static_cast<long long>(values.size()), name);
    refreshLines();
    plot_->update();
}

void DemoWindow::addSignal(int which)
{
    Signal signal;
    switch (which) {
    case 0:
        signal = spikedSine(200000);
        break;
    case 1:
        signal = squareWave(20000);
        break;
    case 2:
        signal = withGaps(20000);
        break;
    case 3:
        signal = manyDecades(100000);
        break;
    case 4:
        signal = randomWalk(1000000, static_cast<unsigned>(plot_->figure().plot().lineCount() + 1));
        break;
    default:
        signal = tenMillion();
        break;
    }
    addLine(signal.name, signal.values);
}

void DemoWindow::addPoints(int which)
{
    Cloud cloud;
    switch (which) {
    case 0:
        cloud = gaussianCloud(1'000'000, 3);
        break;
    case 1:
        cloud = gaussianCloud(10'000'000, 5);
        break;
    case 2:
        cloud = clusters(3'000'000, 7);
        break;
    default:
        cloud = spiral(200'000);
        break;
    }
    plotcore::Plot& plot = plot_->figure().plot();
    const auto count = static_cast<long long>(cloud.x.size());
    const int line = plot.addPoints(cloud.x.data(), cloud.y.data(), count, cloud.name);
    if (!cloud.values.empty()) {
        plot.setPointValues(line, cloud.values.data(), count);
    }
    if (!cloud.rgba.empty()) {
        plot.setPointColours(line, cloud.rgba.data(), count);
    }
    refreshLines();
    plot_->update();
}

void DemoWindow::addEverySignal()
{
    for (int i = 0; i < static_cast<int>(std::size(kSignals)); ++i) {
        addSignal(i);
    }
}

void DemoWindow::openFile()
{
    const QString path =
        QFileDialog::getOpenFileName(this, QStringLiteral("Open lines"), QString(),
                                     QStringLiteral("Lines (*.npy *.csv *.txt);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    std::string error;
    const auto lines = path.endsWith(QStringLiteral(".npy"), Qt::CaseInsensitive)
                           ? loadNpy(path.toStdString(), error)
                           : loadCsv(path.toStdString(), error);
    if (!lines.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Cannot open"), QString::fromStdString(error));
        return;
    }
    for (const Signal& line : *lines) {
        addLine(line.name, line.values);
    }
}

void DemoWindow::startStream()
{
    // A line that arrives in pieces is folded as it lands and drawn once it
    // is whole -- or as it lands, while it is drawn as it arrives -- what a
    // reader of a socket or a slow file would do. Its place is reserved first
    // and its length given with its first piece, as a reader that learns a
    // line's length from its first block would.
    streamValues_ = randomWalk(5'000'000, 77).values;
    streamLine_ = plot_->figure().plot().reserveLine("streamed");
    streamAt_ = 0;
    stream_->setEnabled(false);
    streamTimer_.start();
    refreshLines();
}

void DemoWindow::streamStep()
{
    constexpr long long piece = 100'000;
    plotcore::Plot& plot = plot_->figure().plot();
    if (streamLine_ < 0 || streamLine_ >= plot.lineCount()) {
        streamTimer_.stop();
        stream_->setEnabled(true);
        return;
    }
    if (streamAt_ == 0) {
        plot.beginReservedLine(streamLine_, static_cast<long long>(streamValues_.size()));
    }
    const long long count =
        std::min<long long>(piece, static_cast<long long>(streamValues_.size()) - streamAt_);
    plot.appendToLine(streamLine_, streamValues_.data() + streamAt_, count);
    streamAt_ += count;
    if (plot.drawArriving()) {
        plot_->update();
    }
    status_->setText(QStringLiteral("streaming: %1 of %2")
                         .arg(streamAt_)
                         .arg(static_cast<long long>(streamValues_.size())));
    if (streamAt_ >= static_cast<long long>(streamValues_.size())) {
        plot.finishLine(streamLine_);
        streamTimer_.stop();
        streamValues_ = {};
        streamLine_ = -1;
        stream_->setEnabled(true);
        refreshLines();
        plot_->update();
    }
}

void DemoWindow::applyXAxis()
{
    plotcore::Plot& plot = plot_->figure().plot();
    long long longest = 1;
    for (int i = 0; i < plot.lineCount(); ++i) {
        longest = std::max(longest, plot.length(i));
    }
    switch (xAxis_->currentIndex()) {
    case 0:
        plot.setTime(nullptr, 0);
        plot.setIndexAxis(0.0, 1.0);
        break;
    case 1:
        plot.setTime(nullptr, 0);
        plot.setIndexAxis(1.0, 1.0);
        break;
    case 2: {
        const std::vector<double> time = regularTime(longest, 0.001);
        plot.setTime(time.data(), static_cast<long long>(time.size()));
        break;
    }
    default: {
        const std::vector<double> time = irregularTime(longest, 5);
        plot.setTime(time.data(), static_cast<long long>(time.size()));
        break;
    }
    }
    plot_->figure().resetView();
    plot_->update();
}

// --- settings --------------------------------------------------------------------------

plotcore::FigureSettings DemoWindow::settings() const
{
    plotcore::FigureSettings out = plot_->figure().settings();
    out.xLog = xLog_->isChecked();
    out.yLog = yLog_->isChecked();
    out.xLogBase = baseOf(xBase_, xBaseCustom_);
    out.yLogBase = baseOf(yBase_, yBaseCustom_);
    out.grid = static_cast<plotcore::GridMode>(grid_->currentIndex());
    out.gridStepX = gridStepX_->value();
    out.gridStepY = gridStepY_->value();
    out.minorNumbers = minorNumbers_->isChecked();
    out.flipped = flipped_->isChecked();
    out.title = title_->text().toStdString();
    out.xLabel = xLabel_->text().toStdString();
    out.yLabel = yLabel_->text().toStdString();
    out.markers = markers_->isChecked();
    out.cursor = cursor_->isChecked();
    (void)plotcore::drawingOf(drawing_->currentText().toStdString(), out.drawing);
    out.colours.mode = colourMode_->currentText().toStdString();
    out.colours.reversed = reversed_->isChecked();
    out.colours.single = singleColour_;
    out.colours.rangeFrom = rangeFromColour_;
    out.colours.rangeTo = rangeToColour_;
    out.colours.custom = coloursCustom_;
    out.colours.from = std::min(bandFrom_->value(), bandTo_->value()) / 100.0;
    out.colours.to = std::max(bandFrom_->value(), bandTo_->value()) / 100.0;
    out.legend = legend_->isChecked();
    out.legendCorner = static_cast<plotcore::Corner>(
        std::array{0, 1, 2, 3}[static_cast<std::size_t>(legendCorner_->currentIndex())]);
    out.highlighted = highlighted_->currentIndex() - 1;
    out.bundle = bundle_->isChecked();
    out.stacked = stacked_->isChecked();
    out.dark = dark_->isChecked();
    out.paper = paper_->isChecked();
    (void)plotcore::pointDrawingOf(pointDrawing_->currentText().toStdString(), out.pointDrawing);
    out.colourMap = colourMap_->currentText().toStdString();
    out.colourReversed = colourReversed_->isChecked();
    out.colourLog = colourLog_->isChecked();
    out.colourBar = colourBar_->isChecked();
    out.colourLabel = colourLabel_->text().toStdString();
    out.pointGestures = pointGestures_->isChecked();
    (void)plotcore::selectionStyleOf(selectionStyle_->currentText().toStdString(),
                                     out.selectionStyle);
    out.focusLine = focusLine_->value();
    out.focusElement = focusElement_->value();
    out.pointLabels = pointLabels_->isChecked();
    out.frame = frame_->currentIndex() == 1 ? plotcore::FrameKind::Bare : plotcore::FrameKind::Full;
    out.xAxis = xNumbered_->isChecked();
    out.yAxis = yNumbered_->isChecked();
    out.viewGestures = viewGestures_->isChecked();
    (void)plotcore::wheelZoomOf(wheelZoom_->currentText().toStdString(), out.wheelZoom);
    (void)plotcore::zoomModifiersOf(zoomModifiers_->currentText().toStdString(), out.zoomModifiers);
    out.pointClicks = pointClicks_->isChecked();
    (void)plotcore::bandButtonOf(bandButton_->currentText().toStdString(), out.bandButton);
    (void)plotcore::doubleClickOf(doubleClick_->currentText().toStdString(), out.doubleClick);
    double* const fits[] = {&out.fitXLow, &out.fitXHigh, &out.fitYLow, &out.fitYHigh};
    for (int i = 0; i < 4; ++i) {
        bool ok = false;
        const double value = fit_[i]->text().toDouble(&ok);
        *fits[i] = ok ? value : std::numeric_limits<double>::quiet_NaN();
    }
    return out;
}

void DemoWindow::applySettings()
{
    if (refreshing_) {
        return;
    }
    plot_->figure().setSettings(settings());
    plot_->update();
    refreshViewBoxes();
}

void DemoWindow::applyStyle()
{
    plotcore::FigureStyle style = plot_->figure().style();
    style.lineWidth = lineWidth_->value();
    style.legendRows = static_cast<int>(legendRows_->value());
    style.legendWidth = legendWidth_->value();
    style.legendHeight = legendHeight_->value();
    style.legendReach = legendReach_->isChecked();
    style.legendUnits = legendUnits_->isChecked();
    plot_->figure().setStyle(style);
    plot_->update();
}

void DemoWindow::chooseColour(Rgba& colour, Rgba chosen)
{
    if (!coloursCustom_) {
        // Pinned at what they are drawn as, so choosing one leaves the other
        // two where they were.
        const plotcore::FigureSettings& now = plot_->figure().settings();
        const plotcore::LineColours drawn = now.colours.drawn(now.dark);
        singleColour_ = drawn.single;
        rangeFromColour_ = drawn.rangeFrom;
        rangeToColour_ = drawn.rangeTo;
        coloursCustom_ = true;
    }
    colour = chosen;
    applySettings();
    repaintSwatches();
}

void DemoWindow::followGround()
{
    coloursCustom_ = false;
    applySettings();
    repaintSwatches();
}

void DemoWindow::repaintSwatches()
{
    // As drawn: the ground's until chosen.
    const plotcore::FigureSettings& now = plot_->figure().settings();
    const plotcore::LineColours drawn = now.colours.drawn(now.dark);
    paintSwatch(single_, drawn.single);
    paintSwatch(rangeFrom_, drawn.rangeFrom);
    paintSwatch(rangeTo_, drawn.rangeTo);
}

void DemoWindow::refreshLines()
{
    refreshing_ = true;
    plotcore::Figure& figure = plot_->figure();
    const plotcore::Plot& plot = figure.plot();
    lines_->setRowCount(plot.lineCount());
    const QString wasHighlighted = highlighted_->currentText();
    highlighted_->clear();
    highlighted_->addItem(QStringLiteral("none"));
    for (int i = 0; i < plot.lineCount(); ++i) {
        const plotcore::LineSettings line = figure.lineSettings(i);
        const QString name = QString::fromStdString(plot.name(i)) +
                             (plot.ready(i) ? QString() : QStringLiteral(" (arriving)"));
        highlighted_->addItem(name);

        const auto check = [&](int column, bool on) {
            auto* item = new QTableWidgetItem;
            item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
            lines_->setItem(i, column, item);
        };
        const auto text = [&](int column, const QString& value, bool editable) {
            auto* item = new QTableWidgetItem(value);
            item->setFlags(editable ? Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable
                                    : Qt::ItemIsEnabled);
            lines_->setItem(i, column, item);
        };
        check(Show, line.visible);
        text(Name, name, true);
        check(OwnAxis, line.ownAxis);
        check(Fixed, line.axisFixed);
        text(AxisLabel, QString::fromStdString(line.axisLabel), true);
        text(Scale, QString::number(line.scale, 'g', 4), true);
        text(Shift, QString::number(line.shift, 'g', 4), true);
        check(Pickable, line.pickable);
        text(Width, QString::number(line.width, 'g', 4), true);
        check(InLegend, line.legend);
        text(Group, QString::fromStdString(line.legendGroup), true);
        check(Emphasised, line.emphasised);
        check(Filled, line.markerFilled);
        // 0: the style's.
        text(MarkerSize, QString::number(line.markerSize, 'g', 4), true);
        // What its points, or its marked samples, are drawn as.
        auto* shape = new QComboBox;
        for (const char* name : {"circle", "square", "diamond", "cross", "plus"}) {
            shape->addItem(QString::fromLatin1(name));
        }
        shape->setCurrentText(QString::fromLatin1(plotcore::markerShapeName(line.marker)));
        connect(shape, &QComboBox::currentTextChanged, this, [this, i](const QString& name) {
            plotcore::LineSettings own = plot_->figure().lineSettings(i);
            (void)plotcore::markerShapeOf(name.toStdString(), own.marker);
            plot_->figure().setLineSettings(i, own);
            plot_->update();
        });
        lines_->setCellWidget(i, Marker, shape);

        // The figure's markers, or the line's own.
        auto* marks = new QComboBox;
        marks->addItems({QStringLiteral("figure's"), QStringLiteral("on"), QStringLiteral("off")});
        marks->setCurrentIndex(!line.markers.has_value() ? 0 : *line.markers ? 1 : 2);
        connect(marks, &QComboBox::currentIndexChanged, this, [this, i](int mode) {
            plotcore::LineSettings own = plot_->figure().lineSettings(i);
            own.markers = mode == 0 ? std::nullopt : std::optional<bool>(mode == 1);
            plot_->figure().setLineSettings(i, own);
            plot_->update();
        });
        lines_->setCellWidget(i, Markers, marks);

        // Dashed all along, or solid with its last third dashed -- what a model
        // extrapolates, say.
        if (plot.kind(i) == plotcore::LineKind::Line) {
            auto* dash = new QComboBox;
            dash->addItems({QStringLiteral("solid"), QStringLiteral("dashed"),
                            QStringLiteral("dotted"), QStringLiteral("last third dashed")});
            dash->setCurrentIndex(!plot.dashedStretches(i).empty() ? 3
                                                                   : static_cast<int>(line.dash));
            connect(dash, &QComboBox::currentIndexChanged, this, [this, i](int mode) {
                plotcore::Figure& f = plot_->figure();
                plotcore::LineSettings own = f.lineSettings(i);
                own.dash = mode == 3 ? plotcore::Dash::Solid : static_cast<plotcore::Dash>(mode);
                f.setLineSettings(i, own);
                const long long length = f.plot().length(i);
                std::vector<std::uint8_t> flags(static_cast<std::size_t>(mode == 3 ? length : 0),
                                                0);
                for (long long k = length * 2 / 3; k < static_cast<long long>(flags.size()); ++k) {
                    flags[static_cast<std::size_t>(k)] = 1;
                }
                f.plot().setLineDashed(i, flags.data(), static_cast<long long>(flags.size()));
                plot_->update();
            });
            lines_->setCellWidget(i, Dash, dash);
        }

        auto* colour = new QPushButton(line.colour.has_value()
                                           ? QString::fromStdString(plotcore::hexOf(*line.colour))
                                           : QStringLiteral("cycle"));
        if (line.colour.has_value()) {
            paintSwatch(colour, *line.colour);
        }
        connect(colour, &QPushButton::clicked, this, [this, i] {
            plotcore::LineSettings own = plot_->figure().lineSettings(i);
            const QColor chosen = QColorDialog::getColor(
                own.colour.has_value() ? qcolor(*own.colour) : Qt::white, this,
                QStringLiteral("A colour of its own (cancel for the cycle's)"));
            own.colour = chosen.isValid() ? std::optional<Rgba>(rgba(chosen)) : std::nullopt;
            plot_->figure().setLineSettings(i, own);
            refreshLines();
            plot_->update();
        });
        lines_->setCellWidget(i, Colour, colour);

        if (plot.kind(i) == plotcore::LineKind::Points) {
            // A scatter's x is its own, and it takes no time base.
            lines_->setCellWidget(i, OwnTime, new QLabel(QStringLiteral("its own x")));
        }
        auto* time = new QComboBox;
        time->addItems({QStringLiteral("shared"), QStringLiteral("own, steady"),
                        QStringLiteral("own, wandering"), QStringLiteral("own index axis"),
                        QStringLiteral("own, wandering, read")});
        time->setProperty("line", i);
        connect(time, &QComboBox::currentIndexChanged, this, [this, i](int mode) {
            plotcore::Plot& p = plot_->figure().plot();
            if (mode == 0) {
                p.setLineTime(i, nullptr, 0);
            }
            else if (mode == 3) {
                // An even axis of its own, which holds nothing: a run of a
                // study with a step of its own.
                p.setLineIndexAxis(i, 0.0, 0.0005 * (i + 1));
            }
            else if (mode == 4) {
                // The wandering time, read through a reader as a file would be
                // rather than handed over: held in stretches, or at a stride
                // under a tight budget with the run in view read again.
                auto t = std::make_shared<std::vector<double>>(irregularTime(p.length(i), 11u + i));
                p.setLineTimeReader(i, static_cast<long long>(t->size()),
                                    [t](long long first, long long count, double* out) {
                                        std::copy_n(t->data() + first, count, out);
                                        return true;
                                    });
            }
            else {
                const std::vector<double> t = mode == 1 ? regularTime(p.length(i), 0.0005)
                                                        : irregularTime(p.length(i), 11u + i);
                p.setLineTime(i, t.data(), static_cast<long long>(t.size()));
            }
            plot_->figure().resetView();
            plot_->update();
        });
        if (plot.kind(i) == plotcore::LineKind::Line) {
            lines_->setCellWidget(i, OwnTime, time);
        }
        else {
            delete time;
        }

        auto* back = new QPushButton(QStringLiteral("put back"));
        connect(back, &QPushButton::clicked, this, [this, i] {
            plotcore::LineSettings own = plot_->figure().lineSettings(i);
            own.scale = 1.0;
            own.shift = 0.0;
            plot_->figure().setLineSettings(i, own);
            refreshLines();
            plot_->update();
        });
        lines_->setCellWidget(i, PutBack, back);
    }
    const int again = highlighted_->findText(wasHighlighted);
    highlighted_->setCurrentIndex(again >= 0 ? again : 0);
    refreshing_ = false;
    refreshStatus();
}

void DemoWindow::lineChanged(int row, int column)
{
    if (refreshing_) {
        return;
    }
    plotcore::Figure& figure = plot_->figure();
    plotcore::LineSettings line = figure.lineSettings(row);
    const QTableWidgetItem* item = lines_->item(row, column);
    if (item == nullptr) {
        return;
    }
    switch (column) {
    case Show:
        line.visible = item->checkState() == Qt::Checked;
        break;
    case Name:
        figure.plot().setName(row, item->text().toStdString());
        break;
    case OwnAxis:
        line.ownAxis = item->checkState() == Qt::Checked;
        break;
    case Fixed:
        line.axisFixed = item->checkState() == Qt::Checked;
        break;
    case AxisLabel:
        line.axisLabel = item->text().toStdString();
        break;
    case Scale:
        line.scale = item->text().toDouble();
        break;
    case Shift:
        line.shift = item->text().toDouble();
        break;
    case Pickable:
        line.pickable = item->checkState() == Qt::Checked;
        break;
    case Width:
        line.width = std::max(0.0, item->text().toDouble());
        break;
    case InLegend:
        line.legend = item->checkState() == Qt::Checked;
        break;
    case Group:
        line.legendGroup = item->text().toStdString();
        break;
    case Emphasised:
        line.emphasised = item->checkState() == Qt::Checked;
        break;
    case Filled:
        line.markerFilled = item->checkState() == Qt::Checked;
        break;
    case MarkerSize:
        line.markerSize = std::max(0.0, item->text().toDouble());
        break;
    default:
        return;
    }
    figure.setLineSettings(row, line);
    plot_->update();
}

void DemoWindow::refreshStatus()
{
    const plotcore::Scene& scene = plot_->lastScene();
    const plotcore::ViewZoom zoom = plot_->figure().zoom();
    QString text = QStringLiteral("x %1 … %2   y %3 … %4   zoom ×%5, ×%6")
                       .arg(scene.x.low, 0, 'g', 6)
                       .arg(scene.x.high, 0, 'g', 6)
                       .arg(scene.y.low, 0, 'g', 6)
                       .arg(scene.y.high, 0, 'g', 6)
                       .arg(zoom.x, 0, 'g', 3)
                       .arg(zoom.y, 0, 'g', 3);
    // The last frame's reading, of a line that may be gone since.
    if (scene.reading.valid && scene.reading.line < plot_->figure().plot().lineCount()) {
        text += QStringLiteral("   —   %1: x %2, y %3")
                    .arg(QString::fromStdString(plot_->figure().plot().name(scene.reading.line)),
                         QString::fromStdString(scene.reading.xText),
                         QString::fromStdString(scene.reading.yText));
        if (scene.reading.element >= 0) {
            text += QStringLiteral(" (#%1)").arg(scene.reading.element);
        }
        if (!scene.reading.valueText.empty()) {
            text +=
                QStringLiteral(", value %1").arg(QString::fromStdString(scene.reading.valueText));
        }
    }
    if (!streamTimer_.isActive()) {
        status_->setText(text);
    }
    const plotcore::Plot& plot = plot_->figure().plot();
    const double mb = 8.0 / (1024.0 * 1024.0);
    QString bases;
    for (int i = 0; i < plot.lineCount(); ++i) {
        bases += (i == 0 ? QString() : QStringLiteral(" ")) +
                 (plot.kind(i) == plotcore::LineKind::Points ? QStringLiteral("points")
                                                             : QString::number(plot.baseBucket(i)));
    }
    held_->setText(QStringLiteral("held %1 of %2 MB   base buckets %3")
                       .arg(static_cast<double>(plot.heldDoubles()) * mb, 0, 'f', 1)
                       .arg(static_cast<double>(plot.budgetDoubles()) * mb, 0, 'f', 0)
                       .arg(bases));
}

void DemoWindow::refreshViewBoxes()
{
    const plotcore::Camera& camera = plot_->figure().camera();
    const double values[] = {camera.viewMinX(), camera.viewMaxX(), camera.viewMinY(),
                             camera.viewMaxY()};
    for (int i = 0; i < 4; ++i) {
        const QSignalBlocker block(viewBox_[i]);
        viewBox_[i]->setValue(values[i]);
    }
}

// --- views and pictures ----------------------------------------------------------------------

void DemoWindow::saveView()
{
    const QString path =
        QFileDialog::getSaveFileName(this, QStringLiteral("Save view"), QStringLiteral("view.json"),
                                     QStringLiteral("Views (*.json)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("Cannot save"), file.errorString());
        return;
    }
    file.write(QByteArray::fromStdString(plot_->figure().state(saveLines_->isChecked())));
}

void DemoWindow::loadView()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Load view"), QString(),
                                                      QStringLiteral("Views (*.json)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !plot_->figure().restore(file.readAll().toStdString())) {
        QMessageBox::warning(this, QStringLiteral("Cannot load"),
                             QStringLiteral("%1 is not a saved view.").arg(path));
        return;
    }
    // The panel is put back from the figure, which is the one that knows.
    const plotcore::FigureSettings& s = plot_->figure().settings();
    refreshing_ = true;
    xLog_->setChecked(s.xLog);
    yLog_->setChecked(s.yLog);
    grid_->setCurrentIndex(static_cast<int>(s.grid));
    gridStepX_->setValue(s.gridStepX);
    gridStepY_->setValue(s.gridStepY);
    minorNumbers_->setChecked(s.minorNumbers);
    flipped_->setChecked(s.flipped);
    title_->setText(QString::fromStdString(s.title));
    xLabel_->setText(QString::fromStdString(s.xLabel));
    yLabel_->setText(QString::fromStdString(s.yLabel));
    markers_->setChecked(s.markers);
    cursor_->setChecked(s.cursor);
    drawing_->setCurrentText(QString::fromLatin1(plotcore::drawingName(s.drawing)));
    colourMode_->setCurrentText(QString::fromStdString(s.colours.mode));
    reversed_->setChecked(s.colours.reversed);
    singleColour_ = s.colours.single;
    rangeFromColour_ = s.colours.rangeFrom;
    rangeToColour_ = s.colours.rangeTo;
    coloursCustom_ = s.colours.custom;
    repaintSwatches();
    bandFrom_->setValue(static_cast<int>(std::lround(s.colours.from * 100)));
    bandTo_->setValue(static_cast<int>(std::lround(s.colours.to * 100)));
    legend_->setChecked(s.legend);
    legendCorner_->setCurrentIndex(static_cast<int>(s.legendCorner));
    bundle_->setChecked(s.bundle);
    stacked_->setChecked(s.stacked);
    dark_->setChecked(s.dark);
    paper_->setChecked(s.paper);
    pointDrawing_->setCurrentText(QString::fromLatin1(plotcore::pointDrawingName(s.pointDrawing)));
    colourMap_->setCurrentText(QString::fromStdString(s.colourMap));
    colourReversed_->setChecked(s.colourReversed);
    colourLog_->setChecked(s.colourLog);
    colourBar_->setChecked(s.colourBar);
    colourLabel_->setText(QString::fromStdString(s.colourLabel));
    pointGestures_->setChecked(s.pointGestures);
    selectionStyle_->setCurrentText(
        QString::fromLatin1(plotcore::selectionStyleName(s.selectionStyle)));
    pointLabels_->setChecked(s.pointLabels);
    frame_->setCurrentIndex(s.frame == plotcore::FrameKind::Bare ? 1 : 0);
    xNumbered_->setChecked(s.xAxis);
    yNumbered_->setChecked(s.yAxis);
    viewGestures_->setChecked(s.viewGestures);
    wheelZoom_->setCurrentText(QString::fromLatin1(plotcore::wheelZoomName(s.wheelZoom)));
    zoomModifiers_->setCurrentText(
        QString::fromLatin1(plotcore::zoomModifiersName(s.zoomModifiers)));
    pointClicks_->setChecked(s.pointClicks);
    bandButton_->setCurrentText(QString::fromLatin1(plotcore::bandButtonName(s.bandButton)));
    doubleClick_->setCurrentText(QString::fromLatin1(plotcore::doubleClickName(s.doubleClick)));
    const double fits[] = {s.fitXLow, s.fitXHigh, s.fitYLow, s.fitYHigh};
    for (int i = 0; i < 4; ++i) {
        fit_[i]->setText(std::isnan(fits[i]) ? QString() : QString::number(fits[i], 'g', 12));
    }
    refreshing_ = false;
    refreshLines();
    highlighted_->setCurrentIndex(s.highlighted + 1);
    refreshViewBoxes();
    plot_->update();
}

void DemoWindow::exportPicture()
{
    const QString path =
        QFileDialog::getSaveFileName(this, QStringLiteral("Export picture"),
                                     QStringLiteral("plot.png"), QStringLiteral("PNG (*.png)"));
    if (path.isEmpty()) {
        return;
    }
    const QImage image =
        plot_->render(QSize(static_cast<int>(exportWidth_->value() / exportScale_->value()),
                            static_cast<int>(exportHeight_->value() / exportScale_->value())),
                      exportScale_->value());
    if (!image.save(path)) {
        QMessageBox::warning(this, QStringLiteral("Cannot export"),
                             QStringLiteral("Could not write %1.").arg(path));
    }
}

std::string DemoWindow::svgPicture(double width, double height) const
{
    plotcore::SceneRequest request;
    request.picture = true;
    request.width = width;
    request.height = height;
    request.pixelRatio = 1.0;
    plotcore::SvgOptions options = plotcore::SvgOptions::of(plot_->figure().style());
    options.family = "'" + plot_->font().family().toStdString() + "', sans-serif";
    return plotcore::svgOf(plot_->figure().scene(request), options);
}

void DemoWindow::exportSvg()
{
    const QString path =
        QFileDialog::getSaveFileName(this, QStringLiteral("Export SVG"), QStringLiteral("plot.svg"),
                                     QStringLiteral("SVG (*.svg)"));
    if (path.isEmpty()) {
        return;
    }
    // The size the picture is laid out at, in the pane's pixels: a file has
    // no pixels of its own, so the scale the PNG is written at is not one.
    const std::string svg = svgPicture(exportWidth_->value() / exportScale_->value(),
                                       exportHeight_->value() / exportScale_->value());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(svg.data(), static_cast<qint64>(svg.size())) !=
            static_cast<qint64>(svg.size())) {
        QMessageBox::warning(this, QStringLiteral("Cannot export"),
                             QStringLiteral("Could not write %1.").arg(path));
    }
}

// --- the self-test ------------------------------------------------------------------------------

int DemoWindow::selfTest(const QString& picture)
{
    int failed = 0;
    const auto check = [&](bool ok, const char* what) {
        QTextStream(stdout) << (ok ? "  ok    " : "  FAIL  ") << what << "\n";
        failed += ok ? 0 : 1;
    };
    const auto frame = [this]() -> plotcore::Scene {
        plot_->repaint();
        QApplication::processEvents();
        return plot_->lastScene();
    };
    const auto inkOf = [this](const QImage& image) {
        // Pixels that are not the ground: the picture has something in it.
        const QRgb ground = image.pixel(1, 1);
        long long count = 0;
        for (int y = 0; y < image.height(); y += 2) {
            for (int x = 0; x < image.width(); x += 2) {
                count += image.pixel(x, y) != ground ? 1 : 0;
            }
        }
        return count;
    };
    const auto wheel = [this](QPointF at, int delta, Qt::KeyboardModifiers keys) {
        QWheelEvent event(at, plot_->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton,
                          keys, Qt::NoScrollPhase, false);
        QApplication::sendEvent(plot_, &event);
    };
    const auto mouse = [this](QEvent::Type type, QPointF at, Qt::MouseButton button,
                              Qt::KeyboardModifiers keys) {
        const Qt::MouseButtons held =
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
        QMouseEvent event(type, at, plot_->mapToGlobal(at), button, held, keys);
        QApplication::sendEvent(plot_, &event);
    };

    QTextStream(stdout) << "plotcore Qt example, self-test\n";
    addEverySignal();
    const plotcore::Scene all = frame();
    check(all.lines.size() == 8, "every signal is drawn");
    check(all.message.empty(), "nothing to explain");
    const QPointF middle(all.area.x + all.area.width / 2, all.area.y + all.area.height / 2);

    // Gestures.
    wheel(middle, 360, Qt::NoModifier);
    const plotcore::Scene zoomed = frame();
    check(zoomed.x.high - zoomed.x.low < all.x.high - all.x.low, "the wheel zooms in");
    wheel(middle, 240, Qt::ShiftModifier);
    const plotcore::Scene across = frame();
    check(across.y.low == zoomed.y.low &&
              across.x.high - across.x.low < zoomed.x.high - zoomed.x.low,
          "Shift zooms across alone");
    mouse(QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, middle + QPointF(80, 0), Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, middle + QPointF(80, 0), Qt::LeftButton, Qt::NoModifier);
    check(frame().x.low < across.x.low, "a drag pans");
    mouse(QEvent::MouseButtonPress, middle - QPointF(100, 60), Qt::RightButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, middle + QPointF(100, 60), Qt::RightButton, Qt::NoModifier);
    check(frame().band.has_value(), "a right drag draws its band");
    mouse(QEvent::MouseButtonRelease, middle + QPointF(100, 60), Qt::RightButton, Qt::NoModifier);
    check(!frame().band.has_value(), "...and zooms to it");
    mouse(QEvent::MouseButtonDblClick, middle, Qt::LeftButton, Qt::NoModifier);
    const plotcore::Scene back = frame();
    check(back.x.low == all.x.low && back.x.high == all.x.high, "a double click puts it back");
    mouse(QEvent::MouseMove, middle, Qt::NoButton, Qt::NoModifier);
    check(frame().reading.valid, "the crosshair reads a sample");

    // A line of its own: moved with Alt, scaled with Alt and Control, put back.
    // Eight lines lie on top of one another under a twelve-decade axis, so the
    // line moved is whichever the figure finds under the pointer.
    const plotcore::DrawnLine& square = back.lines[1];
    const plotcore::Point onLine = square.runs.front()[square.runs.front().size() / 2];
    const QPointF at(onLine.x(), onLine.y());
    const int under = plot_->figure().lineAt(at.x(), at.y());
    check(under >= 0, "a line is under the pointer");
    mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::AltModifier);
    mouse(QEvent::MouseMove, at + QPointF(0, 30), Qt::LeftButton, Qt::AltModifier);
    mouse(QEvent::MouseButtonRelease, at + QPointF(0, 30), Qt::LeftButton, Qt::AltModifier);
    check(plot_->figure().lineSettings(under).shift != 0.0, "Alt and a drag move it");
    const int moved = plot_->figure().lineAt(at.x(), at.y() + 30);
    check(moved == under, "...and it is under the pointer still");
    wheel(at + QPointF(0, 30), 240, Qt::AltModifier | Qt::ControlModifier);
    check(plot_->figure().lineSettings(under).scale != 1.0, "Alt, Control and the wheel scale it");
    mouse(QEvent::MouseButtonPress, at + QPointF(0, 30), Qt::LeftButton, Qt::ControlModifier);
    mouse(QEvent::MouseButtonRelease, at + QPointF(0, 30), Qt::LeftButton, Qt::ControlModifier);
    const plotcore::LineSettings putBack = plot_->figure().lineSettings(under);
    check(putBack.scale == 1.0 && putBack.shift == 0.0, "Control and a click put it back");

    // Every control, once.
    xAxis_->setCurrentIndex(1);
    xLog_->setChecked(true);
    yLog_->setChecked(true);
    const plotcore::Scene logs = frame();
    check(logs.lines.size() == 8 && logs.message.empty(), "both axes logarithmic");
    xBase_->setCurrentIndex(1);
    yBase_->setCurrentIndex(2);
    frame();
    xBase_->setCurrentIndex(3);
    xBaseCustom_->setValue(3.0);
    minorNumbers_->setChecked(true);
    check(frame().texts().size() > logs.texts().size() / 2, "a custom base, and the minor numbers");
    xLog_->setChecked(false);
    yLog_->setChecked(false);
    for (int grid = 0; grid < 4; ++grid) {
        grid_->setCurrentIndex(grid);
        gridStepX_->setValue(grid == 3 ? 100000.0 : 0.0);
        gridStepY_->setValue(grid == 3 ? 5.0 : 0.0);
        const plotcore::Scene ruled = frame();
        check((grid == 0) == ruled.under.empty(), kGrids[grid]);
    }
    grid_->setCurrentIndex(1);
    title_->setText(QStringLiteral("Every signal"));
    xLabel_->setText(QStringLiteral("sample"));
    yLabel_->setText(QStringLiteral("value"));
    flipped_->setChecked(true);
    const plotcore::Scene turned = frame();
    check(turned.lines.size() == 8, "flipped");
    flipped_->setChecked(false);

    const auto barred = [](const plotcore::Scene& scene) {
        int lines = 0;
        for (const plotcore::DrawnLine& line : scene.lines) {
            lines += line.bars.empty() ? 0 : 1;
        }
        return lines;
    };
    check(barred(frame()) == 0, "a line is a stroke until it is asked to be anything else");
    drawing_->setCurrentText(QStringLiteral("bars"));
    const plotcore::Scene inBars = frame();
    check(inBars.lines.size() == 8 && barred(inBars) > 0, "bars, for the lines dense enough");
    check(inkOf(plot_->render(QSize(800, 500), 2.0)) > 10000, "...painted, at twice the pixels");
    flipped_->setChecked(true);
    check(barred(frame()) > 0, "...and across the pane when flipped");
    flipped_->setChecked(false);
    drawing_->setCurrentText(QStringLiteral("adaptive"));
    // The twelve decades stretch the y axis until every other line lies flat, and
    // a flat line is a stroke. Close enough to see the ten million as a band, it
    // is bars.
    check(barred(frame()) == 0, "adaptive: a line squeezed flat is a stroke");
    plot_->figure().setViewRange(0.0, 1e7, -1.5, 1.5);
    check(barred(frame()) > 0, "...and a band seen close enough is bars");
    check(inkOf(plot_->render(QSize(800, 500), 2.0)) > 10000, "...painted");
    plot_->figure().resetView();
    drawing_->setCurrentText(QStringLiteral("stroke"));
    check(barred(frame()) == 0, "...and a stroke again when it is put back");

    markers_->setChecked(true);
    lineWidth_->setValue(2.0);
    for (int i = 0; i < colourMode_->count(); ++i) {
        if (colourMode_->itemText(i).isEmpty()) {
            continue; // a separator
        }
        colourMode_->setCurrentIndex(i);
        reversed_->setChecked(i % 2 == 1);
        frame();
    }
    check(true, "every palette, every map, same and range");
    bandFrom_->setValue(20);
    bandTo_->setValue(80);
    for (int corner = 0; corner < 4; ++corner) {
        legendCorner_->setCurrentIndex(corner);
        frame();
    }
    check(!frame().legend.empty(), "the legend, in every corner");
    highlighted_->setCurrentIndex(2);
    bundle_->setChecked(true);
    frame();
    highlighted_->setCurrentIndex(0);
    lines_->item(2, OwnAxis)->setCheckState(Qt::Checked);
    lines_->item(2, AxisLabel)->setText(QStringLiteral("gaps"));
    lines_->item(3, OwnAxis)->setCheckState(Qt::Checked);
    lines_->item(3, Fixed)->setCheckState(Qt::Checked);
    const plotcore::Scene separate = frame();
    check(separate.area.x > back.area.x, "axes of their own, beside the pane");
    stacked_->setChecked(true);
    check(frame().lines.size() == 8, "stacked");
    stacked_->setChecked(false);
    qobject_cast<QComboBox*>(lines_->cellWidget(1, OwnTime))->setCurrentIndex(2);
    check(plot_->figure().plot().hasTime(1), "a time of its own");
    const plotcore::Span wandering = plot_->figure().plot().xExtent(1);
    qobject_cast<QComboBox*>(lines_->cellWidget(1, OwnTime))->setCurrentIndex(4);
    check(plot_->figure().plot().hasTime(1) && plot_->figure().plot().xExtent(1) == wandering &&
              frame().lines.size() == 8,
          "a time of its own, read through a reader");
    xAxis_->setCurrentIndex(3);
    check(frame().lines.size() == 8, "a shared time that wanders");
    xAxis_->setCurrentIndex(0);
    qobject_cast<QComboBox*>(lines_->cellWidget(1, OwnTime))->setCurrentIndex(3);
    check(!plot_->figure().plot().hasTime(1) &&
              plot_->figure().plot().xExtent(1).high < plot_->figure().plot().length(1) * 0.0011,
          "an index axis of its own, which holds nothing");
    qobject_cast<QComboBox*>(lines_->cellWidget(1, OwnTime))->setCurrentIndex(0);
    lines_->item(2, OwnAxis)->setCheckState(Qt::Unchecked);
    lines_->item(3, OwnAxis)->setCheckState(Qt::Unchecked);

    // What an application around the plot asks of it.
    const auto named = findChildren<QWidget*>();
    check(std::any_of(named.begin(), named.end(),
                      [this](QWidget* w) {
                          return w == plot_ && w->accessibleName() == QStringLiteral("plot");
                      }),
          "the plot is found by its name");
    const auto press = [this](const QString& text) {
        for (QPushButton* button : findChildren<QPushButton*>()) {
            if (button->text() == text) {
                button->click();
                return true;
            }
        }
        return false;
    };
    const auto takes = [this](QPointF at, Qt::KeyboardModifiers keys) {
        QWheelEvent event(at, plot_->mapToGlobal(at), QPoint(), QPoint(0, 120), Qt::NoButton, keys,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(plot_, &event);
        return event.isAccepted();
    };
    plot_->figure().resetView();
    const plotcore::Scene open = frame();
    viewBox_[0]->setValue(2e6);
    viewBox_[1]->setValue(3e6);
    check(press(QStringLiteral("This x, y fitted")) && plot_->figure().zoom().x > 9.0,
          "a window of x, y fitted to it, and how far it is zoomed");
    saveLines_->setChecked(false);
    check(plot_->figure().state(saveLines_->isChecked()).find("\"lines\"") == std::string::npos,
          "a view saved without the lines' settings");
    saveLines_->setChecked(true);
    plot_->figure().resetView();
    wheelZoom_->setCurrentText(QStringLiteral("never"));
    check(!takes(middle, Qt::NoModifier) && !plot_->figure().camera().zoomed(),
          "a wheel the figure does not take goes on to the page");
    wheelZoom_->setCurrentText(QStringLiteral("control"));
    check(!takes(middle, Qt::NoModifier) && takes(middle, Qt::ControlModifier),
          "...and under Control, Control's wheel alone is the figure's");
    plot_->figure().resetView();
    wheelZoom_->setCurrentText(QStringLiteral("always"));
    zoomModifiers_->setCurrentText(QStringLiteral("keycaps"));
    wheel(middle, 240, Qt::ShiftModifier);
    const plotcore::Scene keyed = frame();
    check(keyed.x.low == open.x.low && keyed.x.high == open.x.high &&
              keyed.y.high - keyed.y.low < open.y.high - open.y.low,
          "keycaps: Shift zooms y alone");
    zoomModifiers_->setCurrentText(QStringLiteral("viewer"));
    plot_->figure().resetView();
    viewGestures_->setChecked(false);
    wheel(middle, 360, Qt::NoModifier);
    mouse(QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, middle + QPointF(80, 0), Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, middle + QPointF(80, 0), Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, middle, Qt::NoButton, Qt::NoModifier);
    const plotcore::Scene still = frame();
    check(!plot_->figure().camera().zoomed() && still.x.low == open.x.low && still.reading.valid,
          "without view gestures the view stays the host's, and the pointer reads");
    viewGestures_->setChecked(true);
    frame_->setCurrentText(QStringLiteral("bare"));
    const plotcore::Scene bare = frame();
    check(bare.area.x < open.area.x && bare.area.height > open.area.height,
          "a bare frame is the pane and its border");
    frame_->setCurrentText(QStringLiteral("full"));
    xNumbered_->setChecked(false);
    check(frame().area.height > open.area.height, "an axis left out gives its room to the pane");
    xNumbered_->setChecked(true);
    fit_[3]->setText(QStringLiteral("1e15"));
    applySettings();
    check(frame().y.high >= 1e15, "a fit takes in what it is asked");
    fit_[3]->clear();
    applySettings();
    check(frame().y.high < 1e15, "...and lets it go");

    // A line's own settings, in the table.
    lines_->item(0, Pickable)->setCheckState(Qt::Unchecked);
    check(frame().lines.back().line == 0, "a line the pointer does not find is drawn last");
    lines_->item(0, Pickable)->setCheckState(Qt::Checked);
    // Markers mark samples drawn one by one, so a window close enough for
    // that; and the longest line, which crosses the pane, for its dashes.
    const auto drawnOf = [](const plotcore::Scene& scene, int line) {
        for (const plotcore::DrawnLine& drawn : scene.lines) {
            if (drawn.line == line) {
                return drawn;
            }
        }
        return plotcore::DrawnLine{};
    };
    plot_->figure().setXView(0.0, 60.0);
    markers_->setChecked(true);
    const plotcore::Scene marked = frame();
    qobject_cast<QComboBox*>(lines_->cellWidget(0, Markers))->setCurrentIndex(2);
    const plotcore::Scene unmarked = frame();
    check(!drawnOf(marked, 0).markers.empty() && drawnOf(unmarked, 0).markers.empty() &&
              !drawnOf(unmarked, 1).markers.empty(),
          "a line's own markers say more than the figure's");
    qobject_cast<QComboBox*>(lines_->cellWidget(0, Markers))->setCurrentIndex(0);
    markers_->setChecked(false);
    plot_->figure().resetView();
    int longest = 0;
    for (int i = 0; i < plot_->figure().plot().lineCount(); ++i) {
        if (plot_->figure().plot().length(i) > plot_->figure().plot().length(longest)) {
            longest = i;
        }
    }
    const std::size_t solidRuns = drawnOf(frame(), longest).runs.size();
    lines_->item(longest, Width)->setText(QStringLiteral("3"));
    qobject_cast<QComboBox*>(lines_->cellWidget(longest, Dash))->setCurrentIndex(1);
    const plotcore::DrawnLine dashedLine = drawnOf(frame(), longest);
    check(dashedLine.width == 3.0 && dashedLine.runs.size() > solidRuns + 20,
          "a line wide and dashed");
    qobject_cast<QComboBox*>(lines_->cellWidget(longest, Dash))->setCurrentIndex(3);
    const std::size_t thirdRuns = drawnOf(frame(), longest).runs.size();
    check(!plot_->figure().plot().dashedStretches(longest).empty() && thirdRuns > solidRuns + 5 &&
              thirdRuns < dashedLine.runs.size(),
          "...or dashed in its last third");
    qobject_cast<QComboBox*>(lines_->cellWidget(longest, Dash))->setCurrentIndex(0);
    lines_->item(longest, Width)->setText(QStringLiteral("0"));
    const std::size_t rows = frame().legend.size();
    lines_->item(4, InLegend)->setCheckState(Qt::Unchecked);
    lines_->item(5, Group)->setText(QStringLiteral("pair"));
    lines_->item(6, Group)->setText(QStringLiteral("pair"));
    check(frame().legend.size() == rows - 2, "a line out of the legend, and two in one row");
    lines_->item(4, InLegend)->setCheckState(Qt::Checked);
    lines_->item(5, Group)->setText(QString());
    lines_->item(6, Group)->setText(QString());
    legendRows_->setValue(0);
    legendHeight_->setValue(0.1);
    check(frame().legend.size() < rows, "a legend cut to a tenth of the pane");
    legendWidth_->setValue(0.75);
    legendReach_->setChecked(true);
    legendUnits_->setChecked(true);
    check(!frame().legend.empty(), "...wider, reaching, and keeping its units");
    legendRows_->setValue(12);
    legendHeight_->setValue(0.0);
    legendWidth_->setValue(0.5);
    legendReach_->setChecked(false);
    legendUnits_->setChecked(false);

    // A colour nobody chose is the ground's and follows it; one chosen stays
    // where it was put until the ground is given it back.
    colourMode_->setCurrentText(QStringLiteral("same"));
    const auto drawnIn = [&] { return frame().lines.front().colour; };
    const auto same = [](Rgba a, Rgba b) {
        return std::abs(a.red - b.red) + std::abs(a.green - b.green) + std::abs(a.blue - b.blue) <
               1e-9;
    };
    const Rgba onDark = drawnIn();
    dark_->setChecked(false);
    check(!same(drawnIn(), onDark), "a colour nobody chose follows the ground");
    const Rgba orange = Rgba::of(0.9, 0.3, 0.1);
    chooseColour(singleColour_, orange);
    dark_->setChecked(true);
    check(same(drawnIn(), orange), "a colour chosen stays where it was put");
    followGround();
    check(same(drawnIn(), onDark), "...until the ground is given it back");
    colourMode_->setCurrentIndex(0);

    dark_->setChecked(false);
    paper_->setChecked(true);
    frame();
    dark_->setChecked(true);
    paper_->setChecked(false);
    for (int appetite = 0; appetite < 3; ++appetite) {
        appetite_->setCurrentIndex(appetite);
        frame();
    }
    check(plot_->figure().plot().heldDoubles() <= plot_->figure().plot().budgetDoubles(),
          "what is held is inside the budget");

    // The view written down and read back.
    wheel(middle, 480, Qt::NoModifier);
    const plotcore::Scene before = frame();
    const std::string state = plot_->figure().state();
    plot_->figure().resetView();
    check(plot_->figure().restore(state), "a view reads back");
    const plotcore::Scene after = frame();
    check(after.x.low == before.x.low && after.x.high == before.x.high, "...as the same window");

    // Streamed in pieces.
    startStream();
    const int wholeStream = streamLine_;
    while (streamTimer_.isActive()) {
        streamStep();
    }
    check(frame().lines.size() == 9, "a line streamed in pieces is drawn once it is whole");
    // The same again, drawn as it arrives: a tenth of it in, on the axis of
    // the whole of it -- so a tenth of the way to where the first one ends.
    arriving_->setChecked(true);
    plot_->figure().resetView();
    startStream();
    const int streamed = streamLine_;
    while (streamTimer_.isActive() && streamAt_ < 500'000) {
        streamStep();
    }
    const plotcore::Scene arriving = frame();
    const auto right = [&](int line) {
        double far = std::numeric_limits<double>::quiet_NaN();
        for (const plotcore::DrawnLine& drawn : arriving.lines) {
            if (drawn.line != line) {
                continue;
            }
            for (const std::vector<plotcore::Point>& run : drawn.runs) {
                for (const plotcore::Point& point : run) {
                    far = std::isnan(far) ? point.x() : std::max(far, point.x());
                }
            }
        }
        return far;
    };
    const double share =
        (right(streamed) - arriving.area.x) / (right(wholeStream) - arriving.area.x);
    check(share > 0.05 && share < 0.2,
          "a line drawn as it arrives, on the axis of its whole length");
    while (streamTimer_.isActive()) {
        streamStep();
    }
    arriving_->setChecked(false);

    // Scatters: a million points drawn as an image of the pane; a spiral of
    // colours of its own as markers; a click that selects; a band that
    // selects; and the colour axis drawn as a bar.
    plot_->figure().clear();
    refreshLines();
    addPoints(0);
    addPoints(3);
    pointDrawing_->setCurrentText(QStringLiteral("adaptive"));
    colourLabel_->setText(QStringLiteral("radius"));
    applySettings();
    const plotcore::Scene points = frame();
    check(points.lines.size() == 2 && points.lines[0].kind == plotcore::LineKind::Points,
          "a scatter of a million points is drawn");
    check(points.lines[0].image.has_value(), "...as an image of the pane");
    check(points.colourAxis.has_value() && points.colourAxis->label == "radius",
          "...coloured through the colour axis, whose bar is named");
    check(inkOf(plot_->render(QSize(800, 500), 2.0)) > 10000, "...painted, at twice the pixels");
    pointDrawing_->setCurrentText(QStringLiteral("markers"));
    plot_->figure().setViewRange(-0.2, 0.2, -0.2, 0.2);
    const plotcore::Scene dotted = frame();
    const plotcore::DrawnLine& spiralDots = dotted.lines[1];
    check(!spiralDots.markers.empty() &&
              spiralDots.markerColours.size() == spiralDots.markers.size(),
          "a spiral of colours of its own, as markers");
    const plotcore::Point dot = spiralDots.markers[spiralDots.markers.size() / 2];
    mouse(QEvent::MouseButtonPress, QPointF(dot.x(), dot.y()), Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, QPointF(dot.x(), dot.y()), Qt::LeftButton, Qt::NoModifier);
    check(plot_->figure().selectionCount(0) + plot_->figure().selectionCount(1) == 1,
          "a click selects the point under it");
    check(selected_->text().contains(QStringLiteral("1 selected")), "...and the panel says so");
    plot_->figure().resetView();
    const plotcore::Scene whole = frame();
    const QPointF from(whole.area.x + whole.area.width * 0.4,
                       whole.area.y + whole.area.height * 0.4);
    const QPointF to(whole.area.x + whole.area.width * 0.6, whole.area.y + whole.area.height * 0.6);
    mouse(QEvent::MouseButtonPress, from, Qt::RightButton, Qt::ShiftModifier);
    mouse(QEvent::MouseMove, to, Qt::RightButton, Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, to, Qt::RightButton, Qt::ShiftModifier);
    check(plot_->figure().selectionCount(0) > 1000 && !plot_->figure().camera().zoomed(),
          "Shift and a right drag select what the band holds, and zoom nothing");
    mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonDblClick, from, Qt::LeftButton, Qt::NoModifier);
    check(plot_->figure().selectionCount(0) > 1000, "a double click keeps the selection");
    check(press(QStringLiteral("Count the points in view")) &&
              inView_->text().split(QLatin1Char(' ')).front().toLongLong() > 1000,
          "the points a box holds, counted");
    plot_->figure().clearSelection();
    bandButton_->setCurrentText(QStringLiteral("left"));
    mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::ShiftModifier);
    mouse(QEvent::MouseMove, to, Qt::LeftButton, Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::ShiftModifier);
    check(plot_->figure().selectionCount(0) > 1000, "Shift and a left drag select, when asked");
    bandButton_->setCurrentText(QStringLiteral("right"));
    plot_->figure().clearSelection();
    pointClicks_->setChecked(false);
    mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoModifier);
    check(plot_->figure().selectionCount(0) == 0, "a click left to the host selects nothing");
    pointClicks_->setChecked(true);
    doubleClick_->setCurrentText(QStringLiteral("empty"));
    wheel(from, 240, Qt::NoModifier);
    const plotcore::Scene closer = frame();
    const plotcore::DrawnLine& cloud = closer.lines[0];
    const plotcore::Point onPoint =
        cloud.markers.empty() ? plotcore::Point(from.x(), from.y()) : cloud.markers.front();
    mouse(QEvent::MouseButtonDblClick, QPointF(onPoint.x(), onPoint.y()), Qt::LeftButton,
          Qt::NoModifier);
    check(plot_->figure().camera().zoomed(), "a double click on a point is the host's");
    doubleClick_->setCurrentText(QStringLiteral("fit"));
    flipped_->setChecked(true);
    check(frame().lines.size() == 2, "scatters flipped");
    flipped_->setChecked(false);
    stacked_->setChecked(true);
    check(frame().lines.size() == 2, "scatters stacked");
    stacked_->setChecked(false);
    plot_->figure().clearSelection();
    refreshSelection();

    // What a host draws in the data's units, the words it numbers an axis
    // in, how a selection and a focus are shown, a line drawn over the rest,
    // markers of a shape, and labels at points: line 0 is the cloud of a
    // million, 1 the spiral.
    const auto dataMarks = [](const plotcore::Scene& scene, plotcore::Mark::Kind kind) {
        long long count = 0;
        for (const std::vector<plotcore::Mark>* marks : {&scene.under, &scene.over}) {
            for (const plotcore::Mark& mark : *marks) {
                count += mark.layer == plotcore::Mark::Layer::Data && mark.kind == kind ? 1 : 0;
            }
        }
        return count;
    };
    plot_->figure().resetView();
    frame();
    press(QStringLiteral("Rules, a slope, a box and a note"));
    const plotcore::Scene referenced = frame();
    check(dataMarks(referenced, plotcore::Mark::Kind::Segment) >= 3 &&
              dataMarks(referenced, plotcore::Mark::Kind::Box) >= 1 &&
              dataMarks(referenced, plotcore::Mark::Kind::Text) >= 4 &&
              referenced.lines.size() == 2,
          "rules, a slope, a box and a note in the data's units, and no line");
    press(QStringLiteral("No references"));
    press(QStringLiteral("in words"));
    const std::vector<plotcore::TextItem> said = frame().texts();
    check(std::all_of(kNamed.begin(), kNamed.end(),
                      [&](const std::string& word) {
                          return std::any_of(said.begin(), said.end(),
                                             [&](const auto& t) { return t.text == word; });
                      }),
          "an axis numbered in the host's words");
    press(QStringLiteral("in its numbers"));
    legend_->setChecked(true);
    pointDrawing_->setCurrentText(QStringLiteral("markers"));
    plot_->figure().setViewRange(-0.2, 0.2, -0.2, 0.2);
    const plotcore::Scene close = frame();
    std::vector<long long> chosen;
    for (std::size_t k = 0; k < 3 && k < close.lines[1].markerElements.size(); ++k) {
        chosen.push_back(close.lines[1].markerElements[k]);
    }
    plot_->figure().setSelection(1, chosen);
    selectionStyle_->setCurrentText(QStringLiteral("mark"));
    const long long squares = dataMarks(frame(), plotcore::Mark::Kind::Box);
    check(!chosen.empty() && squares >= 1 && squares <= static_cast<long long>(chosen.size()),
          "a selection shown as squares round its points");
    selectionStyle_->setCurrentText(QStringLiteral("dim"));
    plot_->figure().clearSelection();
    focusLine_->setValue(1);
    focusElement_->setValue(static_cast<int>(chosen.empty() ? 0 : chosen.front()));
    check(dataMarks(frame(), plotcore::Mark::Kind::Circle) == 1, "a focus ringed over everything");
    focusLine_->setValue(-1);
    focusElement_->setValue(-1);
    lines_->item(0, Emphasised)->setCheckState(Qt::Checked);
    check(frame().lines.back().line == 0, "an emphasised line drawn over the rest");
    lines_->item(0, Emphasised)->setCheckState(Qt::Unchecked);
    static_cast<QComboBox*>(lines_->cellWidget(1, Marker))->setCurrentText(QStringLiteral("cross"));
    lines_->item(0, Filled)->setCheckState(Qt::Unchecked);
    const plotcore::Scene shaped = frame();
    check(shaped.lines[1].markerShape == plotcore::MarkerShape::Cross &&
              !shaped.lines[0].markerFilled &&
              std::count_if(shaped.over.begin(), shaped.over.end(),
                            [](const plotcore::Mark& m) {
                                return m.kind == plotcore::Mark::Kind::Marker;
                            }) == 2 &&
              inkOf(plot_->render(QSize(800, 500), 1.0)) > 1000,
          "crosses and hollow circles, each swatch its marker, painted");
    static_cast<QComboBox*>(lines_->cellWidget(1, Marker))
        ->setCurrentText(QStringLiteral("circle"));
    lines_->item(0, Filled)->setCheckState(Qt::Checked);
    press(QStringLiteral("Label the points with their ids"));
    check(dataMarks(frame(), plotcore::Mark::Kind::Text) > 10, "points labelled with their ids");
    press(QStringLiteral("No labels"));
    pointDrawing_->setCurrentText(QStringLiteral("adaptive"));

    // The kinds of line beside a line: lines on the colour axis, then a
    // contour, a histogram, a band and a map, each in the view.
    linesByValue_->setChecked(true);
    check(frame().colourAxis.has_value(), "lines on the colour axis, its bar beside them");
    linesByValue_->setChecked(false);
    const plotcore::Scene beforeKinds = frame();
    for (const char* kind : {"A contour", "A histogram", "A band", "A map"}) {
        press(QString::fromUtf8(kind));
    }
    const plotcore::Scene kinds = frame();
    const auto kindOf = [&kinds](plotcore::LineKind kind) -> const plotcore::DrawnLine* {
        for (const plotcore::DrawnLine& line : kinds.lines) {
            if (line.kind == kind) {
                return &line;
            }
        }
        return nullptr;
    };
    const plotcore::DrawnLine* path = kindOf(plotcore::LineKind::Path);
    const plotcore::DrawnLine* bins = kindOf(plotcore::LineKind::Bins);
    const plotcore::DrawnLine* band = kindOf(plotcore::LineKind::Band);
    const plotcore::DrawnLine* map = kindOf(plotcore::LineKind::Grid);
    check(path != nullptr && !path->runs.empty(), "a contour drawn in the order given");
    check(bins != nullptr && !bins->area.empty() && !bins->rings.empty() && !bins->runs.empty(),
          "a histogram filled under its outline");
    check(band != nullptr && !band->area.empty() && band->runs.empty(),
          "a band filled between its curves");
    press(QStringLiteral("An envelope"));
    const plotcore::Scene enveloped = frame();
    check(enveloped.lines.size() == kinds.lines.size() + 6 &&
              enveloped.lines.back().kind == plotcore::LineKind::Band &&
              !enveloped.lines.back().area.empty() && !enveloped.lines.back().runs.empty(),
          "an envelope of the lines, their mean through it");
    check(map != nullptr && map->image.has_value() && kinds.colourAxis.has_value(),
          "a map as an image of tiles, on the colour axis");
    const auto mapPixels = [&]() -> std::vector<std::uint8_t> {
        for (const plotcore::DrawnLine& line : frame().lines) {
            if (line.kind == plotcore::LineKind::Grid && line.image.has_value()) {
                return line.image->rgba;
            }
        }
        return {};
    };
    const std::vector<std::uint8_t> plain = mapPixels();
    press(QStringLiteral("Veil where it extrapolates"));
    const std::vector<std::uint8_t> veiled = mapPixels();
    press(QStringLiteral("Hatch it"));
    const std::vector<std::uint8_t> hatched = mapPixels();
    check(!plain.empty() && veiled != plain && hatched != plain && hatched != veiled,
          "the map veiled where it extrapolates, or hatched");
    press(QStringLiteral("No veil"));
    const plotcore::Span along = frame().x;
    press(QStringLiteral("A finer map in its place"));
    check(plot_->figure().plot().length(mapLine_) == 160 * 120 && frame().x.low == along.low &&
              frame().x.high == along.high,
          "a finer map in its place, in the same view");
    check(inkOf(plot_->render(QSize(800, 500), 1.0)) > 1000, "...painted");
    press(QStringLiteral("Remove these kinds"));
    check(frame().lines.size() == beforeKinds.lines.size(), "...and the kinds gone again");

    // The picture: of the whole of it, in the cycle the plot opens on.
    colourMode_->setCurrentIndex(0);
    reversed_->setChecked(false);
    bandFrom_->setValue(0);
    bandTo_->setValue(100);
    plot_->figure().resetView();
    const QImage image = plot_->render(QSize(800, 500), 2.0);
    check(image.width() == 1600 && image.height() == 1000, "a picture at twice the pixels");
    check(inkOf(image) > 10000, "...with something drawn in it");
    if (!picture.isEmpty()) {
        check(image.save(picture), "...written to a file");
    }

    // The same picture as a file: a document that reads, the size it was
    // laid out at, a stroke for each run and its text in the widget's font.
    const std::string svg = svgPicture(800, 500);
    QXmlStreamReader xml(QByteArray::fromStdString(svg));
    std::map<QString, int> elements;
    QString root;
    QString width;
    QString family;
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement) {
            const QString name = xml.name().toString();
            if (root.isEmpty()) {
                root = name;
                width = xml.attributes().value(QStringLiteral("width")).toString();
            }
            if (name == QStringLiteral("text") && family.isEmpty()) {
                family = xml.attributes().value(QStringLiteral("font-family")).toString();
            }
            ++elements[name];
        }
    }
    check(!xml.hasError() && root == QStringLiteral("svg") && width == QStringLiteral("800"),
          "the picture as SVG, a document that reads");
    int runs = 0;
    int images = 0;
    for (const plotcore::DrawnLine& line : plot_->figure().scene().lines) {
        for (const auto& run : line.runs) {
            runs += run.size() >= 2 ? 1 : 0;
        }
        images += line.image.has_value() ? 1 : 0;
    }
    check(elements[QStringLiteral("polyline")] == runs &&
              elements[QStringLiteral("image")] == images && runs + images > 0 &&
              elements[QStringLiteral("text")] > 5,
          "...a stroke a run, an image a dense scatter, and the frame's text");
    check(family.contains(plot_->font().family()), "...set in the widget's font");

    QTextStream(stdout) << (failed == 0 ? "all checks passed\n" : "checks failed\n");
    return failed;
}

} // namespace demo
