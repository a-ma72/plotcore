// SPDX-FileCopyrightText: 2026 Jonas Sattler
// SPDX-License-Identifier: BSD-3-Clause

#pragma once

// The whole of plotcore on one window: the plot in the middle, and beside it a
// control for every setting a figure has, a row for every line, and the view
// written down, read back and exported. Every control writes the figure and
// reads it back after a gesture, so what is on the panel is what is drawn.

#include "plotcore/qt/PlotWidget.hpp"

#include <QMainWindow>
#include <QTimer>

#include <functional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QTableWidget;

namespace demo {

class DemoWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit DemoWindow(QWidget* parent = nullptr);

    [[nodiscard]] plotcore::qt::PlotWidget* plot() const { return plot_; }

    /// Add every signal the Data panel offers, as a reader clicking down the
    /// list would.
    void addEverySignal();
    /// Walk every control and every gesture once, offscreen, and check that
    /// each one moved the picture it says it moves. What CI runs; prints what
    /// it checked and returns the number of checks that failed.
    int selfTest(const QString& picture);

private:
    QWidget* dataPanel();
    QWidget* axesPanel();
    QWidget* linesPanel();
    QWidget* viewPanel();
    QWidget* pointsPanel();
    QWidget* gesturesPanel();
    QWidget* marksPanel();
    QWidget* kindsPanel();
    /// Rules across the middle of the view, a slope through it, a box over its
    /// middle third and a note: what a host draws in the data's units.
    void addReferences();
    /// A contour, a histogram, a band or a map, placed in the view.
    void addKind(int which);
    /// The map veiled (1) or hatched (2) where it extrapolates, or neither.
    void maskMap(int how);
    void finerMap();
    void removeKinds();
    void colourLinesByValue(bool on);
    /// The x axis numbered in words at five places across the view, or in its
    /// own numbers again.
    void nameTicks(bool inWords);
    /// Every scatter of at most kMostLabelled points labelled with its ids,
    /// or none.
    void labelPoints(bool on);
    /// How many points the pane holds, as a host asks for a band of its own.
    void countPointsInView();

    void addSignal(int which);
    void addPoints(int which);
    void addLine(const std::string& name, const std::vector<double>& values);
    void refreshSelection();
    void openFile();
    void startStream();
    void streamStep();
    void applyXAxis();
    void applySettings();
    void applyStyle();
    void refreshLines();
    void refreshStatus();
    void refreshViewBoxes();
    void lineChanged(int row, int column);
    void saveView();
    void loadView();
    void exportPicture();
    void exportSvg();
    /// The plot laid out at `width` by `height` as an SVG document, its text
    /// in the widget's font.
    [[nodiscard]] std::string svgPicture(double width, double height) const;
    /// Choose one of the three colours, pinning the other two at what they
    /// are drawn as -- the swatch's click without its dialog.
    void chooseColour(plotcore::Rgba& colour, plotcore::Rgba chosen);
    /// Give the three colours back to the ground.
    void followGround();
    void repaintSwatches();

    plotcore::FigureSettings settings() const;

    plotcore::qt::PlotWidget* plot_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* held_ = nullptr;
    bool refreshing_ = false;

    // Data.
    QComboBox* signal_ = nullptr;
    QComboBox* cloud_ = nullptr;
    QComboBox* xAxis_ = nullptr;
    QComboBox* appetite_ = nullptr;
    QPushButton* stream_ = nullptr;
    QCheckBox* arriving_ = nullptr;
    QTimer streamTimer_;
    int streamLine_ = -1;
    long long streamAt_ = 0;
    std::vector<double> streamValues_;

    // Axes.
    QCheckBox* xLog_ = nullptr;
    QCheckBox* yLog_ = nullptr;
    QComboBox* xBase_ = nullptr;
    QComboBox* yBase_ = nullptr;
    QDoubleSpinBox* xBaseCustom_ = nullptr;
    QDoubleSpinBox* yBaseCustom_ = nullptr;
    QComboBox* grid_ = nullptr;
    QDoubleSpinBox* gridStepX_ = nullptr;
    QDoubleSpinBox* gridStepY_ = nullptr;
    QCheckBox* minorNumbers_ = nullptr;
    QCheckBox* flipped_ = nullptr;
    QLineEdit* title_ = nullptr;
    QLineEdit* xLabel_ = nullptr;
    QLineEdit* yLabel_ = nullptr;
    QComboBox* frame_ = nullptr;
    QCheckBox* xNumbered_ = nullptr;
    QCheckBox* yNumbered_ = nullptr;

    // Lines.
    QCheckBox* markers_ = nullptr;
    QComboBox* drawing_ = nullptr;
    QCheckBox* cursor_ = nullptr;
    QDoubleSpinBox* lineWidth_ = nullptr;
    QComboBox* colourMode_ = nullptr;
    QPushButton* single_ = nullptr;
    QPushButton* rangeFrom_ = nullptr;
    QPushButton* rangeTo_ = nullptr;
    QCheckBox* reversed_ = nullptr;
    QSlider* bandFrom_ = nullptr;
    QSlider* bandTo_ = nullptr;
    QCheckBox* legend_ = nullptr;
    QComboBox* legendCorner_ = nullptr;
    QDoubleSpinBox* legendRows_ = nullptr;
    QDoubleSpinBox* legendWidth_ = nullptr;
    QDoubleSpinBox* legendHeight_ = nullptr;
    QCheckBox* legendReach_ = nullptr;
    QCheckBox* legendUnits_ = nullptr;
    QComboBox* highlighted_ = nullptr;
    QCheckBox* bundle_ = nullptr;
    QCheckBox* stacked_ = nullptr;
    QCheckBox* dark_ = nullptr;
    QCheckBox* paper_ = nullptr;
    QTableWidget* lines_ = nullptr;

    // Points.
    QComboBox* pointDrawing_ = nullptr;
    QComboBox* colourMap_ = nullptr;
    QCheckBox* colourReversed_ = nullptr;
    QCheckBox* colourLog_ = nullptr;
    QCheckBox* colourBar_ = nullptr;
    QLineEdit* colourLabel_ = nullptr;
    QCheckBox* pointGestures_ = nullptr;
    QComboBox* selectionStyle_ = nullptr;
    QSpinBox* focusLine_ = nullptr;
    QSpinBox* focusElement_ = nullptr;
    QCheckBox* pointLabels_ = nullptr;
    QLabel* selected_ = nullptr;

    // Kinds.
    QCheckBox* linesByValue_ = nullptr;
    /// The map's line, and the box its nodes span, which a finer map spans
    /// too.
    int mapLine_ = -1;
    double mapBox_[4] = {0.0, 1.0, 0.0, 1.0};

    // Gestures.
    QCheckBox* viewGestures_ = nullptr;
    QComboBox* wheelZoom_ = nullptr;
    QComboBox* zoomModifiers_ = nullptr;
    QCheckBox* pointClicks_ = nullptr;
    QComboBox* bandButton_ = nullptr;
    QComboBox* doubleClick_ = nullptr;
    QLabel* inView_ = nullptr;

    // View.
    QDoubleSpinBox* viewBox_[4] = {};
    /// What a fit takes in beside the lines: x from, x to, y from, y to,
    /// each empty for none.
    QLineEdit* fit_[4] = {};
    QCheckBox* saveLines_ = nullptr;
    QDoubleSpinBox* exportWidth_ = nullptr;
    QDoubleSpinBox* exportHeight_ = nullptr;
    QDoubleSpinBox* exportScale_ = nullptr;

    /// Whether the three colours below were chosen; until they are, the
    /// ground's are drawn (LineColours::custom).
    bool coloursCustom_ = false;
    plotcore::Rgba singleColour_;
    plotcore::Rgba rangeFromColour_;
    plotcore::Rgba rangeToColour_;
};

} // namespace demo
