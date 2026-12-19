# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""matplotlib draws the folds plotcore made, on its own axes, and its events
are the figure's gestures."""

import numpy as np
import pytest

matplotlib = pytest.importorskip("matplotlib")
matplotlib.use("Agg")

from matplotlib.backend_bases import MouseEvent  # noqa: E402
from matplotlib.figure import Figure as MplFigure  # noqa: E402

import plotcore  # noqa: E402
from plotcore import mpl  # noqa: E402


def spiked(count=1_000_000, at=777_777):
    values = np.sin(np.arange(count) / 1000.0)
    values[at] = 50.0
    return values


def test_a_spike_one_sample_wide_survives_into_matplotlib():
    figure = plotcore.Figure()
    figure.add_line(spiked(), "spiked")
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    drawn = ax.get_lines()[0]
    assert np.nanmax(drawn.get_ydata()) == 50.0
    assert len(drawn.get_xdata()) < 10_000, "the fold, not the million samples"
    x0, x1, y0, y1 = figure.view
    assert ax.get_xlim() == pytest.approx((x0, x1))
    assert ax.get_ylim() == pytest.approx((y0, y1))


def test_bars_are_filled_on_matplotlib_s_axes_in_the_data_s_units():
    values = np.sin(np.arange(200_000) * 0.01)
    with plotcore.Figure() as figure:
        figure.add_line(values, "line")
        figure.settings["drawing"] = "bars"
        fig = MplFigure(figsize=(8, 5), dpi=100)
        ax = fig.add_subplot(111)
        mpl.draw(figure, ax)
        assert len(ax.collections) == 1
        bars = ax.collections[0].get_paths()
        assert len(bars) > 100
        tops = [path.vertices[:, 1].max() for path in bars]
        bottoms = [path.vertices[:, 1].min() for path in bars]
        assert max(tops) == pytest.approx(1.0, abs=0.05)
        assert min(bottoms) == pytest.approx(-1.0, abs=0.05)

        figure.settings["drawing"] = "stroke"
        fig = MplFigure(figsize=(8, 5), dpi=100)
        ax = fig.add_subplot(111)
        mpl.draw(figure, ax)
        assert len(ax.collections) == 0


def test_bins_are_filled_under_their_outline_and_named_by_a_bar():
    with plotcore.Figure() as figure:
        figure.add_bins([0.0, 1.0, 2.0, 3.0], [2.0, 5.0, 3.0], "counts")
        fig = MplFigure(figsize=(8, 5), dpi=100)
        ax = fig.add_subplot(111)
        mpl.draw(figure, ax)
        assert len(ax.collections) == 1
        ring = ax.collections[0].get_paths()[0].vertices
        assert ring[:, 1].max() == pytest.approx(5.0)
        assert ring[:, 1].min() == pytest.approx(0.0)
        outline = ax.get_lines()[0]
        assert np.nanmax(outline.get_ydata()) == pytest.approx(5.0)
        handles = ax.get_legend().legend_handles
        assert isinstance(handles[0], matplotlib.patches.Patch)


def test_a_map_is_its_image_on_matplotlib_s_axes_and_named_by_a_tile():
    with plotcore.Figure() as figure:
        figure.add_grid(np.arange(40.0), np.arange(30.0), np.arange(1200.0).reshape(30, 40),
                        "map")
        fig = MplFigure(figsize=(8, 5), dpi=100)
        ax = fig.add_subplot(111)
        mpl.draw(figure, ax)
        assert len(ax.images) == 1
        assert ax.images[0].get_array().shape[2] == 4
        handles = ax.get_legend().legend_handles
        assert isinstance(handles[0], matplotlib.patches.Patch)


def test_matplotlib_takes_the_scales_the_figure_has():
    figure = plotcore.Figure()
    figure.add_line(10.0 ** np.linspace(-3, 3, 10_000), "decades")
    figure.set_index_axis(1.0, 1.0)
    figure.settings["xLog"] = True
    figure.settings["yLog"] = True
    figure.settings["yLogBase"] = 2.0
    figure.settings["title"] = "both logarithmic"
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    assert ax.get_xscale() == "log" and ax.get_yscale() == "log"
    assert ax.get_title() == "both logarithmic"


def test_an_axis_left_out_and_a_bare_frame_keep_the_grid_and_number_nothing():
    figure = plotcore.Figure()
    figure.add_line(np.arange(1000.0), "ramp")
    figure.settings["title"] = "a cell"
    figure.settings["xLabel"] = "the x"
    figure.settings["yLabel"] = "the y"
    figure.settings["xAxis"] = False
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    ax.figure.canvas.draw()
    assert ax.get_xlabel() == "" and ax.get_ylabel() == "the y"
    assert not any(label.get_visible() for label in ax.xaxis.get_ticklabels())
    assert any(label.get_visible() and label.get_text() for label in ax.yaxis.get_ticklabels())
    assert any(line.get_visible() for line in ax.xaxis.get_gridlines())

    figure.settings["xAxis"] = True
    figure.settings["frame"] = "bare"
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    ax.figure.canvas.draw()
    assert ax.get_title() == "" and ax.get_xlabel() == "" and ax.get_ylabel() == ""
    for axis in (ax.xaxis, ax.yaxis):
        assert not any(label.get_visible() for label in axis.get_ticklabels())
        assert any(line.get_visible() for line in axis.get_gridlines())


def test_the_legend_names_the_rows_plotcore_had_room_for():
    figure = plotcore.Figure()
    for i in range(30):
        figure.add_line(np.arange(20.0) + i, f"run_{i:04d}")
    figure.settings["legend"] = True
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    labels = [text.get_text() for text in ax.get_legend().get_texts()]
    assert labels == [f"run_{i:04d}" for i in range(12)]
    figure.style["legendHeight"] = 0.25
    figure.style["legendRows"] = 0
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    assert 1 < len(ax.get_legend().get_texts()) < 12


def test_a_dashed_line_is_its_dashes_and_its_swatch_says_so():
    figure = plotcore.Figure()
    figure.add_line(np.arange(200.0), "model")
    flags = np.zeros(200, dtype=bool)
    flags[120:] = True
    figure.set_line_dashed(0, flags)
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    drawn = ax.get_lines()[0]
    assert np.isnan(drawn.get_xdata()).sum() > 5, "the dashes are breaks in the data"
    swatch = ax.get_legend().legend_handles[0]
    assert swatch.get_linestyle() == "--"


def test_a_reference_is_painted_under_the_lines_and_its_label_with_it():
    figure = plotcore.Figure()
    figure.add_line(np.arange(200.0), "data")
    figure.add_rule("y", 100.0, "nominal")
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    rules = [line for line in ax.get_lines() if line.get_zorder() < 2]
    assert len(rules) == 1, "one segment, painted before the lines"
    assert [t.get_text() for t in ax.texts] == ["nominal"]


def test_an_axis_the_host_names_is_numbered_with_its_words():
    figure = plotcore.Figure()
    figure.add_line(np.array([0.2, 0.9, 0.4, 0.6]), "run")
    figure.set_ticks("x", [0, 1, 2, 3], ["mass", "speed", "drag", "cost"])
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    assert [t.get_text() for t in ax.get_xticklabels()] == ["mass", "speed", "drag", "cost"]
    figure.set_ticks("x")
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    assert "mass" not in [t.get_text() for t in ax.get_xticklabels()]


def test_an_axis_of_its_own_is_a_twin_with_that_window():
    figure = plotcore.Figure()
    figure.add_line(np.arange(1000.0), "common")
    figure.add_line(1e6 + np.arange(1000.0), "own")
    figure.line(1).settings["ownAxis"] = True
    figure.line(1).settings["axisLabel"] = "big"
    fig = MplFigure()
    ax = mpl.draw(figure, fig.add_subplot(111), size=(640, 400))
    twins = [a for a in fig.axes if a is not ax]
    assert len(twins) == 1
    low, high = twins[0].get_ylim()
    assert low < 1e6 < 1e6 + 999 < high
    assert twins[0].get_ylabel() == "big"
    assert np.nanmax(twins[0].get_lines()[0].get_ydata()) == pytest.approx(1e6 + 999)


def test_the_live_view_is_moved_by_the_figure_s_gestures():
    figure = plotcore.Figure()
    figure.add_line(spiked(100_000, 77_777), "spiked")
    fig = MplFigure(figsize=(8, 5), dpi=100)
    from matplotlib.backends.backend_agg import FigureCanvasAgg

    FigureCanvasAgg(fig)
    view = mpl.View(figure, fig)
    view.redraw()
    before = figure.view
    box = view.ax.get_window_extent()
    middle = ((box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2)
    scroll = MouseEvent("scroll_event", fig.canvas, *middle, step=2)
    fig.canvas.callbacks.process("scroll_event", scroll)
    zoomed = figure.view
    assert zoomed[1] - zoomed[0] < before[1] - before[0]
    assert view.ax.get_xlim() == pytest.approx(zoomed[:2])
    for name, x, button in (("button_press_event", middle[0], 1),
                            ("motion_notify_event", middle[0] + 50, 1),
                            ("button_release_event", middle[0] + 50, 1)):
        fig.canvas.callbacks.process(name, MouseEvent(name, fig.canvas, x, middle[1],
                                                      button=button))
    assert figure.view[0] < zoomed[0], "a drag to the right shows what is to the left"
    figure.settings["wheelZoom"] = "never"
    moved = figure.view
    fig.canvas.callbacks.process("scroll_event", scroll)
    assert figure.view == moved, "a wheel left to the page zooms nothing"


def test_a_scatter_s_marker_is_its_shape_hollow_or_filled_and_so_is_its_swatch():
    rng = np.random.default_rng(4)
    x, y = rng.normal(size=300), rng.normal(size=300)
    with plotcore.Figure() as figure:
        figure.add_points(x, y, "failed")
        figure.add_points(x + 1, y, "pending")
        figure.settings["pointDrawing"] = "markers"
        figure.line(0).settings["marker"] = "cross"
        figure.line(1).settings["markerFilled"] = False
        ax = MplFigure(figsize=(8, 5), dpi=100).add_subplot(111)
        mpl.draw(figure, ax)
        crosses, rings = ax.collections[0], ax.collections[1]
        # A cross is its bars, and a hollow circle its band: edges, no faces.
        assert len(crosses.get_facecolors()) == 0 and len(crosses.get_edgecolors()) > 0
        assert len(rings.get_facecolors()) == 0 and rings.get_linewidths()[0] > 0
        swatches = ax.get_legend().legend_handles
        assert len(swatches) == 2 and len(swatches[0].get_facecolors()) == 0


def test_a_scatter_is_dots_at_its_values_or_its_image_and_a_bar_beside():
    rng = np.random.default_rng(3)
    x, y = rng.normal(size=600), rng.normal(size=600)
    with plotcore.Figure() as figure:
        figure.add_points(x, y, "cloud")
        figure.set_point_values(0, x)
        figure.settings["pointDrawing"] = "markers"
        fig = MplFigure(figsize=(8, 5), dpi=100)
        ax = fig.add_subplot(111)
        mpl.draw(figure, ax)
        dots = ax.collections[0]
        offsets = dots.get_offsets()
        assert len(offsets) > 500
        assert np.isin(offsets[:, 0], x).all()  # each a point, at its value
        assert len(dots.get_facecolors()) == len(offsets)
        assert len(ax.child_axes) == 1, "the colour bar, on an inset beside the axes"
        # Dense, it is the figure's image, drawn in the axes' box.
        figure.settings["pointDrawing"] = "image"
        ax2 = MplFigure(figsize=(8, 5), dpi=100).add_subplot(111)
        mpl.draw(figure, ax2)
        assert len(ax2.images) == 1
        assert ax2.images[0].get_array().shape[2] == 4
        # ...or every dot, for a picture that is vector all the way.
        ax3 = MplFigure(figsize=(8, 5), dpi=100).add_subplot(111)
        mpl.draw(figure, ax3, images=False)
        assert len(ax3.images) == 0 and len(ax3.collections[0].get_offsets()) > 500

@pytest.mark.parametrize("flipped", [False, True])
def test_a_line_coloured_by_its_values_is_pieces_in_the_colour_of_each(flipped):
    blue, red = (0.0, 0.0, 1.0, 1.0), (1.0, 0.0, 0.0, 1.0)
    figure = plotcore.Figure()
    figure.add_line(np.array([0.0, 100.0, 0.0]), "ramp")
    figure.settings["flipped"] = flipped
    line = figure.line(0)
    line.value_colours = [(25.0, blue), (75.0, red)]
    line.settings["casingWidth"] = 0.5
    line.casing = (0.0, 1.0, 0.0, 1.0)
    ax = mpl.draw(figure, MplFigure().add_subplot(111), size=(640, 400))
    edge, = ax.get_lines()
    assert edge.get_color() == pytest.approx((0.0, 1.0, 0.0))
    drawn, = ax.collections
    pieces = np.array(drawn.get_segments())[:, :, 0 if flipped else 1]
    inks = drawn.get_colors()
    assert len(pieces) == len(inks) > 100
    assert np.allclose(inks[pieces.max(axis=1) < 24.0], blue)
    assert np.allclose(inks[pieces.min(axis=1) > 76.0], red)
    middle = np.abs(pieces.mean(axis=1) - 50.0) < 1.0
    assert middle.any() and np.allclose(inks[middle], (0.5, 0.0, 0.5, 1.0), atol=0.05)


def test_bars_coloured_by_value_are_filled_in_the_colour_of_each_height():
    with plotcore.Figure() as figure:
        figure.add_line(np.sin(np.arange(200_000) * 0.7), "line")
        figure.settings["drawing"] = "bars"
        figure.line(0).value_colours = [(-0.5, (0.0, 0.0, 1.0)), (0.5, (1.0, 0.0, 0.0))]
        ax = mpl.draw(figure, MplFigure(figsize=(8, 5), dpi=100).add_subplot(111))
        bars = ax.collections[-1]
        middles = np.array([path.vertices[:4, 1].mean() for path in bars.get_paths()])
        inks = bars.get_facecolors()
        assert np.allclose(inks[middles > 0.55], (1.0, 0.0, 0.0, 1.0))
        assert np.allclose(inks[middles < -0.55], (0.0, 0.0, 1.0, 1.0))
