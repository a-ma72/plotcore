# SPDX-FileCopyrightText: 2026 Jonas Sattler
# SPDX-FileCopyrightText: 2026 Andreas Martin
# SPDX-License-Identifier: BSD-3-Clause

"""The Python surface over the C interface: what goes in is copied, what is
named is set, what fails says so, and what is lent comes back."""

import gc
import math

import numpy as np
import pytest

import plotcore
from plotcore import Figure, Modifiers
from plotcore.figure import _readers


def figure_of(*lines, width=800, height=500):
    figure = Figure()
    for i, values in enumerate(lines):
        figure.add_line(values, f"line {i}")
    figure.set_size(width, height)
    figure.settings["legend"] = False
    return figure


def test_the_library_is_the_one_this_package_speaks_to():
    assert plotcore.abi_version() == 7
    assert plotcore.version() == "0.4.0"
    assert plotcore.palette_names() == ["okabe-ito", "tol bright", "tol muted", "spectrum", "safe"]
    assert plotcore.ramp_names()[1] == "viridis"
    okabe = plotcore.palette("okabe-ito")
    assert len(okabe) == 8 and okabe[0][:3] == pytest.approx((230 / 255, 159 / 255, 0.0))
    # The achromatic entry is last, and white on the dark ground.
    assert okabe[-1][:3] == (1.0, 1.0, 1.0)
    assert plotcore.palette("okabe-ito", on_dark=False)[-1][:3] == (0.0, 0.0, 0.0)
    assert plotcore.palette("plaid") is None


def test_values_are_copied_in_and_the_caller_may_reuse_them():
    values = np.arange(1000, dtype=np.float64) % 100
    figure = figure_of(values)
    values[:] = -1.0
    assert figure.line(0).extent == (0.0, 99.0)
    assert figure.line(0).length == 1000
    assert figure.line(0).name == "line 0"
    # Not a float64 array at all: converted, then copied.
    figure.add_line([1, 2, 3])
    assert figure.line(1).extent == (1.0, 3.0)


def test_a_line_streamed_in_is_drawn_once_it_is_whole():
    figure = figure_of(np.zeros(10))
    line = figure.begin_line(300_000, "streamed")
    assert not figure.line(line).ready
    for start in range(0, 300_000, 70_000):
        figure.append_line(line, np.arange(start, min(start + 70_000, 300_000)))
    assert len(figure.scene().lines) == 1
    figure.finish_line(line)
    assert figure.line(line).ready
    assert len(figure.scene().lines) == 2
    with pytest.raises(plotcore.Error) as refused:
        figure.append_line(line, [1.0])
    assert refused.value.status == 3


def test_a_line_reserved_is_numbered_first_and_drawn_as_it_arrives():
    figure = plotcore.Figure()
    figure.set_size(600, 300)
    first = figure.reserve_line("first")
    second = figure.add_line(np.arange(1000.0), "second")
    assert (first, second) == (0, 1)
    assert not figure.line(first).ready
    with pytest.raises(plotcore.Error):
        figure.append_line(first, [1.0])
    figure.begin_reserved_line(first, 300_000)
    figure.append_line(first, np.arange(30_000.0))
    assert [line.line for line in figure.scene().lines] == [second]
    figure.settings["drawArriving"] = True
    assert figure.settings["drawArriving"] is True
    scene = figure.scene()
    assert [line.line for line in scene.lines] == [first, second]
    # On an x axis of the whole line, a tenth of the way along it.
    assert scene.view[1] >= 299_999
    figure.append_line(first, np.arange(30_000.0, 300_000.0))
    figure.finish_line(first)
    assert figure.line(first).length == 300_000


def test_a_scene_leaves_out_the_lines_a_host_holds_until_they_change():
    figure = figure_of(np.sin(np.arange(5000.0) / 100.0))
    first = figure.scene()
    assert not first.lines_left_out and len(first.lines) == 1
    generation = figure.generation
    assert figure.generation == generation
    figure.hover(300.0, 200.0)
    assert figure.generation != generation
    assert figure.lines_generation == first.lines_generation
    held = figure.scene(lines_held=first.lines_generation)
    assert held.lines_left_out and held.lines == []
    assert held.reading.valid
    assert figure.lines_drawn == 1
    figure.settings["markers"] = False
    again = figure.scene(lines_held=first.lines_generation)
    assert not again.lines_left_out and len(again.lines) == 1
    assert figure.lines_drawn == 2


def test_a_figure_written_as_svg_parses_and_its_image_is_its_pixels():
    import base64
    import struct
    import xml.etree.ElementTree as ElementTree
    import zlib

    t = np.arange(20000) * 0.01
    figure = Figure()
    figure.add_points(np.cos(t) * (1 + 0.1 * np.sin(7 * t)), np.sin(t), "cloud & co")
    figure.set_size(800, 500)
    figure.settings["pointDrawing"] = "image"
    figure.settings["title"] = "A <file>"
    image = figure.scene().lines[0].image
    svg = figure.svg(family="monospace")

    root = ElementTree.fromstring(svg)
    svg_ns = "{http://www.w3.org/2000/svg}"
    assert root.tag == svg_ns + "svg"
    assert (root.get("width"), root.get("height")) == ("800", "500")
    texts = ["".join(text.itertext()) for text in root.iter(svg_ns + "text")]
    assert "A <file>" in texts and "cloud & co" in texts
    assert {text.get("font-family") for text in root.iter(svg_ns + "text")} == {"monospace"}

    (element,) = root.iter(svg_ns + "image")
    href = element.get("{http://www.w3.org/1999/xlink}href")
    assert href.startswith("data:image/png;base64,")
    png = base64.b64decode(href.split(",", 1)[1])
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    at, stream, size = 8, b"", None
    while at < len(png):
        (length,) = struct.unpack(">I", png[at:at + 4])
        kind, body = png[at + 4:at + 8], png[at + 8:at + 8 + length]
        (crc,) = struct.unpack(">I", png[at + 8 + length:at + 12 + length])
        assert crc == zlib.crc32(kind + body)
        if kind == b"IHDR":
            size = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            stream += body
        at += 12 + length
    height, width = image.pixels.shape[:2]
    assert size == (width, height)
    rows = np.frombuffer(zlib.decompress(stream), dtype=np.uint8).reshape(height, 1 + 4 * width)
    assert (rows[:, 0] == 1).all()
    # Undo the Sub filter: each byte is itself plus the pixel to its left.
    straight = np.cumsum(rows[:, 1:].reshape(height, width, 4).astype(np.uint32), axis=1) % 256
    alpha = straight[:, :, 3:4]
    premultiplied = (straight[:, :, :3] * alpha + 127) // 255
    assert (alpha[:, :, 0] == image.pixels[:, :, 3]).all()
    assert (premultiplied == image.pixels[:, :, :3]).all()
    assert len(png) * 10 < image.pixels.size


def test_settings_are_named_and_read_back_as_written():
    figure = figure_of(np.arange(10.0))
    figure.settings["xLog"] = True
    figure.settings["xLogBase"] = 2.0
    figure.settings["title"] = "a title"
    figure.settings["grid"] = "dense"
    figure.settings["colours.single"] = (0.1, 0.2, 0.3)
    assert figure.settings["xLog"] is True
    assert figure.settings["xLogBase"] == 2.0
    assert figure.settings["title"] == "a title"
    assert figure.settings["grid"] == "dense"
    assert figure.settings["colours.single"] == pytest.approx((0.1, 0.2, 0.3, 1.0))
    figure.style["tickPixels"] = 12
    assert figure.style["tickPixels"] == 12
    line = figure.line(0)
    line.settings["ownAxis"] = True
    line.settings["axisLabel"] = "volts"
    line.settings["scale"] = 2.0
    assert line.settings["ownAxis"] is True
    assert line.settings["axisLabel"] == "volts"
    assert line.settings["ownXAxis"] is False
    line.settings["xAxisLabel"] = "seconds"
    assert line.settings["xAxisLabel"] == "seconds"
    assert line.settings["scale"] == 2.0
    line.colour = (1.0, 0.0, 0.0)
    assert line.colour == (1.0, 0.0, 0.0, 1.0)
    line.colour = None
    assert line.colour is None


def test_what_cannot_be_done_is_an_error_that_says_why():
    figure = figure_of(np.arange(10.0))
    with pytest.raises(plotcore.Error, match="no such setting"):
        figure.settings["noSuchThing"] = 1
    with pytest.raises(plotcore.Error, match="grid"):
        figure.settings["grid"] = "tartan"
    with pytest.raises(plotcore.Error, match="base"):
        figure.settings["xLogBase"] = 1.0
    with pytest.raises(IndexError):
        figure.line(5)
    with pytest.raises(KeyError):
        _ = figure.settings["noSuchThing"]
    with pytest.raises(TypeError):
        figure.settings["title"] = object()
    with pytest.raises(ValueError):
        figure.set_appetite("ravenous")


def test_a_reader_is_asked_below_the_base_and_let_go_exactly_once():
    values = np.arange(1 << 20, dtype=np.float64)
    figure = figure_of(values)
    figure.budget_bytes = 1 << 20
    figure.remove_line(0)
    figure.add_line(values, "tight")
    assert figure.line(0).base_bucket > 1
    asked = []

    def reader(first, count):
        asked.append((first, count))
        return values[first:first + count]

    figure.line(0).set_reader(reader)
    assert len(_readers) == 1
    figure.set_view(4000, 4100, 0, 1 << 20)
    scene = figure.scene()
    assert asked, "a window under the base is read"
    assert scene.lines[0].values[0][:, 1] == pytest.approx(scene.lines[0].values[0][:, 0], abs=1e-6)
    figure.remove_line(0)
    assert len(_readers) == 0, "removing the line lets its reader go"

    figure.add_line(values, "again")
    figure.line(0).set_reader(reader)
    figure.close()
    gc.collect()
    assert len(_readers) == 0, "closing the figure lets its readers go"


def test_a_reader_that_fails_is_a_closer_look_not_taken():
    values = np.arange(1 << 20, dtype=np.float64)
    figure = figure_of()
    figure.budget_bytes = 1 << 20
    figure.add_line(values, "tight")

    def broken(first, count):
        raise RuntimeError("the file went away")

    figure.line(0).set_reader(broken)
    figure.set_view(4000, 4100, 0, 1 << 20)
    scene = figure.scene()
    assert scene.lines and scene.lines[0].runs


def test_a_time_base_read_through_a_reader_is_drawn_as_the_whole_one():
    # Steps of their own, so that it is no stretch, under a budget too small
    # to hold it whole: held at a stride, and read again under a narrow view.
    count = 400_000
    rng = np.random.default_rng(3)
    times = 2.0 + np.cumsum(1e-3 * (1.0 + rng.integers(0, 256, count) / 256.0))
    values = np.arange(count, dtype=np.float64) % 211
    asked = []

    def reader(first, n):
        asked.append((first, n))
        return times[first:first + n]

    figures = []
    held = len(_readers)
    for read in (False, True):
        figure = figure_of()
        figure.budget_bytes = 1 << 20
        figure.add_line(values, "a")
        if read:
            figure.line(0).set_time_reader(count, reader)
        else:
            figure.line(0).set_time(times)
        figures.append(figure)
    assert asked == [(0, count)], "read once, whole"
    assert len(_readers) == held + 1
    figures[1].scene()
    x0, x1, _, _ = figures[1].view
    assert x0 <= times[0] and x1 >= times[-1]

    for figure in figures:
        figure.set_x_view(times[300_000], times[303_000])
    whole, read = (np.concatenate(figure.scene().lines[0].values) for figure in figures)
    assert len(whole) > 100
    np.testing.assert_array_equal(whole, read)
    assert len(asked) > 1, "the run drawn is read"

    figures[1].line(0).set_time(None)
    assert len(_readers) == held, "setting the time again lets the reader go"
    with pytest.raises(plotcore.Error):
        figures[1].line(0).set_time_reader(count, lambda first, n: [])
    assert len(_readers) == held, "a reader that fails is let go"


def test_an_envelope_is_a_band_of_its_lines_with_their_mean_through_it():
    figure = figure_of(np.arange(300.0) % 17, (np.arange(200.0) % 23) - 5.0)
    figure.set_line_index_axis(1, 50.0, 0.5)
    envelope = figure.add_envelope([0, 1], "spread", mean=True)
    assert figure.line(envelope).kind == plotcore.LineKind.BAND
    drawn = figure.scene().lines[envelope]
    assert drawn.area.size and len(drawn.rings) > 0
    assert len(drawn.runs) == 1, "its mean"
    assert list(figure.envelope_of(envelope)) == [0, 1]
    assert len(figure.envelope_of(0)) == 0
    bare = figure.add_envelope([0, 1], "bare")
    assert len(figure.scene().lines[bare].runs) == 0
    with pytest.raises(plotcore.Error):
        figure.add_envelope([0, 9])


def test_the_host_s_measure_lays_the_frame_out():
    figure = figure_of(np.arange(1000.0))
    measured = []

    def width(text, role):
        measured.append((text, role))
        return 30.0 * len(text)

    figure.set_text_measure(width, lambda role: 20.0)
    wide = figure.scene()
    figure.set_text_measure(None)
    narrow = figure.scene()
    assert measured and isinstance(measured[0][1], plotcore.TextRole)
    assert wide.area.x > narrow.area.x, "wider numbers take a wider gutter"


def test_the_numbers_up_a_plot_are_as_close_as_its_digits_are_low():
    figure = figure_of(np.arange(1000.0))
    figure.set_size(800, 120)

    def numbers(digit):
        figure.set_text_measure(lambda text, role: 6.0 * len(text), lambda role: 30.0,
                                lambda role: digit)
        return len(figure.ticks_between("y", 0, 999, 60))

    assert numbers(4.0) > numbers(12.0) >= 2


def test_a_view_written_down_reads_back():
    figure = figure_of(np.sin(np.arange(20_000) / 100.0), np.arange(20_000.0))
    figure.settings["title"] = "kept"
    figure.line(1).settings["ownAxis"] = True
    figure.wheel(400, 250, 360)
    state = figure.state()
    view = figure.view
    figure.reset_view()
    figure.settings["title"] = "changed"
    figure.restore(state)
    assert figure.view == view
    assert figure.settings["title"] == "kept"
    assert figure.line(1).settings["ownAxis"] is True
    with pytest.raises(ValueError):
        figure.restore("not a view")


def test_a_view_without_its_lines_a_zoom_and_a_window_of_x_with_y_fitted():
    figure = figure_of(np.arange(1000.0), np.arange(1000.0) + 1e6)
    figure.line(1).settings["ownAxis"] = True
    assert figure.zoom == (1.0, 1.0)
    figure.set_x_view(100, 200)
    x0, x1, y0, y1 = figure.view
    assert (x0, x1) == pytest.approx((100, 200))
    assert 90 < y0 < 100 and 200 < y1 < 210
    assert figure.zoom[0] > 1 and figure.zoom[1] > 1
    view = figure.state(lines=False)
    assert '"lines"' not in view and '"lines"' in figure.state()
    figure.reset_view()
    figure.line(1).settings["ownAxis"] = False
    figure.restore(view)
    assert figure.view[0] == pytest.approx(100)
    assert figure.line(1).settings["ownAxis"] is False


def test_a_pixel_s_value_and_a_value_s_pixel_and_the_wheel_left_to_the_page():
    figure = figure_of(np.arange(1000.0), np.arange(1000.0) + 1e6)
    figure.line(1).settings["ownAxis"] = True
    area = figure.scene().area
    x, y = figure.data_at(area.x, area.y + area.height)
    assert x == pytest.approx(figure.view[0]) and y == pytest.approx(figure.view[2])
    assert figure.pixel_at(x, y) == pytest.approx((area.x, area.y + area.height))
    assert figure.data_at(area.x, area.y + area.height, line=1)[1] > 1e6 - 100
    assert figure.line_view(0) == pytest.approx(tuple(figure.view))
    figure.line(1).settings["ownXAxis"] = True
    seen = figure.line_view(1)
    assert seen[2] > 1e6 - 100 and seen[:2] == pytest.approx(tuple(figure.view)[:2])
    assert figure.line_view(9) is None
    assert [line.own_x for line in figure.scene().lines] == [False, True]
    assert figure.data_at(0, 0, line=5) is None
    assert figure.takes_wheel()
    figure.settings["wheelZoom"] = "control"
    assert not figure.takes_wheel() and figure.takes_wheel(Modifiers.CONTROL)
    with pytest.raises(plotcore.Error):
        figure.settings["wheelZoom"] = "sometimes"


def test_a_line_on_an_index_axis_of_its_own():
    figure = figure_of(np.arange(100.0))
    figure.add_line(np.arange(50.0), "b")
    figure.set_line_index_axis(1, 10.0, 2.0)
    figure.scene()
    assert figure.view[1] == pytest.approx(108.0)
    with pytest.raises(plotcore.Error):
        figure.set_line_index_axis(1, 0.0, 0.0)


def test_a_fit_takes_in_what_it_is_asked_and_nan_is_nothing():
    figure = figure_of(np.linspace(0.0, 1.0, 101))
    assert math.isnan(figure.settings["fitYHigh"])
    figure.settings["fitYHigh"] = 5.0
    figure.scene()
    assert figure.view[3] >= 5.0
    figure.settings["fitYHigh"] = float("nan")
    figure.scene()
    assert figure.view[3] < 1.2


def test_a_line_s_width_and_dash_and_stretches_of_it_dashed():
    figure = figure_of(np.arange(100.0))
    line = figure.line(0)
    line.settings["width"] = 2.5
    line.settings["dash"] = "dashed"
    drawn = figure.scene().lines[0]
    assert drawn.width == 2.5 and len(drawn.runs) > 10
    line.settings["dash"] = "solid"
    assert len(figure.scene().lines[0].runs) == 1
    flags = np.zeros(100, dtype=bool)
    flags[60:] = True
    figure.set_line_dashed(0, flags)
    assert line.has_dashes and len(figure.scene().lines[0].runs) > 3
    figure.set_line_dashed(0, None)
    assert not line.has_dashes
    with pytest.raises(plotcore.Error):
        figure.set_line_dashed(0, flags[:50])


def test_a_dense_line_can_be_drawn_as_a_bar_a_column():
    with plotcore.Figure() as figure:
        figure.add_line(np.arange(200_000) % 977, "dense")
        assert figure.scene().lines[0].bars.shape == (0, 2)
        assert figure.settings["drawing"] == "stroke"
        figure.settings["drawing"] = "bars"
        assert figure.settings["drawing"] == "bars"
        scene = figure.scene()
        line = scene.lines[0]
        assert line.runs == [] and len(line.triangles) == 0
        assert len(line.bars) == 2 * int(np.ceil(scene.area.width))
        assert line.bar_values.shape == line.bars.shape
        # Against each other, a pixel wide, so nothing is blended twice.
        np.testing.assert_array_equal(line.bars[1::2, 0] - line.bars[0::2, 0], 1.0)
        np.testing.assert_array_equal(line.bars[2::2, 0], line.bars[1:-1:2, 0])
        # A host that does not paint them is handed the stroke.
        plain = figure.scene(forms=plotcore.FORM_RUNS | plotcore.FORM_VALUES).lines[0]
        assert len(plain.bars) == 0 and len(plain.runs) > 0


def test_a_line_can_be_a_stroke_and_bars_in_one():
    values = np.sin(np.arange(400_000) * 2e-5)
    values[150_000:250_000] = np.where(np.arange(100_000) % 2 == 0, -1.0, 1.0)
    with plotcore.Figure() as figure:
        figure.add_line(values, "burst")
        figure.settings["drawing"] = "adaptive"
        line = figure.scene().lines[0]
        assert len(line.bars) > 0
        assert len(line.runs) == 2
        # The stroke runs up to the bars, and on into them.
        tops, bottoms = line.bars[0::2], line.bars[1::2]
        for end in (line.runs[0][-1], line.runs[1][0]):
            inside = (tops[:, 0] <= end[0]) & (end[0] <= bottoms[:, 0]) \
                & (tops[:, 1] <= end[1]) & (end[1] <= bottoms[:, 1])
            assert inside.any()
        with pytest.raises(plotcore.Error):
            figure.settings["drawing"] = "plaid"


def test_a_scene_outlives_its_figure_and_holds_numpy():
    figure = figure_of(np.arange(5000.0))
    scene = figure.scene()
    figure.close()
    gc.collect()
    line = scene.lines[0]
    assert line.runs[0].shape[1] == 2 and line.runs[0].dtype == np.float64
    assert line.triangles.shape[0] % 3 == 0
    assert scene.rules and all(rule.layer == plotcore.Layer.GRID for rule in scene.rules)
    assert any(text.text == "0" for text in scene.texts)
    assert scene.chrome.ink[:3] == (1.0, 1.0, 1.0)


# --- points ---------------------------------------------------------------------


def cloud(n, seed=7):
    """About a bell in each coordinate, from 0 to 1."""
    rng = np.random.default_rng(seed)
    return rng.random((n, 4)).mean(axis=1), rng.random((n, 4)).mean(axis=1)


def scatter_of(x, y, drawing="markers"):
    figure = Figure()
    figure.add_points(x, y, "cloud")
    figure.set_size(800, 500)
    figure.settings["legend"] = False
    figure.settings["pointDrawing"] = drawing
    return figure


def test_points_are_copied_in_and_drawn_as_dots_that_say_which_point_each_is():
    x, y = cloud(2000)
    figure = scatter_of(x, y)
    x[:] = -1.0  # copied: the caller may reuse its arrays
    line = figure.line(0)
    assert line.kind == plotcore.LineKind.POINTS
    assert line.length == 2000
    drawn = figure.scene().lines[0]
    assert drawn.kind == plotcore.LineKind.POINTS
    assert drawn.runs == [] and len(drawn.triangles) == 0
    assert len(drawn.markers) == len(drawn.marker_elements) > 1000
    assert drawn.image is None
    # Where each marker is in the data's own units is the point it names.
    x2, y2 = cloud(2000)
    elements = drawn.marker_elements
    assert np.allclose(drawn.marker_values[:, 0], x2[elements])
    assert np.allclose(drawn.marker_values[:, 1], y2[elements])
    with pytest.raises(plotcore.Error):
        figure.set_line_time(0, np.arange(2000.0))
    with pytest.raises(ValueError):
        figure.add_points([1.0, 2.0], [1.0])


def test_a_dense_scatter_is_an_image_unless_the_host_paints_none():
    x, y = cloud(200_000)
    figure = scatter_of(x, y, drawing="adaptive")
    drawn = figure.scene().lines[0]
    assert drawn.image is not None and len(drawn.markers) == 0
    pixels = drawn.image.pixels
    assert pixels.dtype == np.uint8 and pixels.shape[2] == 4
    assert (pixels[:, :, 3] > 0).sum() > 1000
    every = figure.scene(forms=plotcore.FORM_ALL & ~plotcore.FORM_IMAGE).lines[0]
    assert every.image is None and len(every.markers) > 20_000


def test_values_colour_the_points_through_a_bar_and_colours_of_their_own_beat_them():
    x, y = cloud(500)
    figure = scatter_of(x, y)
    figure.set_point_values(0, np.arange(500.0))
    figure.settings["colourMap"] = "inferno"
    figure.settings["colourLabel"] = "rank"
    scene = figure.scene()
    assert scene.colour_axis is not None
    assert (scene.colour_axis.low, scene.colour_axis.high) == (0.0, 499.0)
    assert scene.colour_axis.bar.x > scene.area.x + scene.area.width
    drawn = scene.lines[0]
    assert drawn.marker_colours.shape == (len(drawn.markers), 4)
    assert any(m.kind == plotcore.MarkKind.BOX and m.fill_to[3] > 0 for m in scene.over)
    figure.set_point_colours(0, np.tile([1.0, 0.0, 0.0], (500, 1)))
    scene = figure.scene()
    assert scene.colour_axis is None
    assert np.allclose(scene.lines[0].marker_colours[:, :3], [1.0, 0.0, 0.0])


def test_a_scene_names_the_y_axes_it_numbered():
    one = figure_of(np.arange(20.0))
    scene = one.scene()
    assert [axis.line for axis in scene.y_axes] == [-1]
    common = scene.y_axes[0].rect
    assert common.width > 0 and common.x + common.width <= scene.area.x + 0.5

    two = figure_of(np.arange(20.0), np.arange(20.0) + 10.0)
    two.line(0).settings["ownAxis"] = True
    two.line(1).settings["ownAxis"] = True
    scene = two.scene()
    assert len(scene.y_axes) == 2 and all(axis.line >= 0 for axis in scene.y_axes)
    first, second = (axis.rect for axis in scene.y_axes)
    assert first.x + first.width <= second.x + 0.5
    assert second.x + second.width <= scene.area.x + 0.5


def test_a_front_line_is_drawn_last_and_a_side_axis_stands_where_its_order_puts_it():
    figure = figure_of(np.arange(20.0), np.arange(20.0) + 10.0, np.arange(20.0) * 0.5 - 4.0)
    assert figure.line(0).settings["front"] is False
    assert figure.scene().lines[-1].line == 2
    figure.line(0).settings["front"] = True
    assert figure.line(0).settings["front"] is True
    assert figure.scene().lines[-1].line == 0
    assert '"front":true' in figure.state()
    figure.line(0).settings["front"] = False
    assert "front" not in figure.state()

    figure.line(1).settings["ownAxis"] = True
    figure.line(2).settings["ownAxis"] = True

    def standing():
        # Line 0 is on the common axis, which stands nearest the pane.
        axes = sorted(figure.scene().y_axes, key=lambda a: a.rect.x)
        assert axes[-1].line == -1
        return [axis.line for axis in axes[:-1]]

    assert standing() == [1, 2]
    figure.line(2).settings["axisOrder"] = 1
    assert figure.line(2).settings["axisOrder"] == 1
    assert standing() == [2, 1]
    assert '"axisOrder":1' in figure.state()


def test_a_line_keeps_its_stamp_while_another_is_highlighted():
    figure = figure_of(np.arange(200.0), np.arange(200.0) * 2.0)
    before = {line.line: line.stamp for line in figure.scene().lines}
    assert all(stamp != 0 for stamp in before.values())
    figure.line(1).settings["emphasised"] = True
    after = {line.line: line.stamp for line in figure.scene().lines}
    assert after[0] == before[0]
    assert after[1] != before[1]


def test_lines_on_the_colour_axis_take_their_values_colour_and_a_missing_one_its_own():
    figure = Figure()
    for k in range(3):
        figure.add_line(np.arange(40.0) + k, f"run {k}")
    for k, value in enumerate((1.0, 4.0, math.nan)):
        figure.line(k).settings["colourByValue"] = True
        figure.line(k).settings["colourValue"] = value
    figure.set_size(600, 400)
    scene = figure.scene()
    assert scene.colour_axis is not None
    assert (scene.colour_axis.low, scene.colour_axis.high) == (1.0, 4.0)
    first, last = plotcore.ramp_colour("viridis", 0.0), plotcore.ramp_colour("viridis", 1.0)
    assert np.allclose(scene.lines[0].colour[:3], first[:3])
    assert np.allclose(scene.lines[1].colour[:3], last[:3])
    assert plotcore.ramp_colour("viridis", 0.0, reversed=True) == last
    assert figure.settings["colourMissing"] is None
    figure.settings["colourMissing"] = (1.0, 0.0, 0.0)
    assert figure.settings["colourMissing"] == (1.0, 0.0, 0.0, 1.0)
    assert np.allclose(figure.scene().lines[2].colour[:3], (1.0, 0.0, 0.0))
    figure.settings["colourMissing"] = None
    assert figure.settings["colourMissing"] is None
    assert math.isnan(figure.line(2).settings["colourValue"])
    with pytest.raises(plotcore.Error):
        plotcore.ramp_colour("rainbow", 0.5)


def test_a_path_turns_back_on_itself_and_is_picked_by_its_segments():
    figure = Figure()
    x = [0.0, 4.0, 4.0, 0.0, 0.0, 2.0]
    y = [0.0, 0.0, 4.0, 4.0, 0.0, 2.0]
    line = figure.add_path(x, y, "contour")
    assert figure.line(line).kind == plotcore.LineKind.PATH
    figure.settings["legend"] = False
    figure.set_size(800, 500)
    scene = figure.scene()
    drawn = scene.lines[0]
    assert drawn.kind == plotcore.LineKind.PATH
    assert len(drawn.runs) == 1 and len(drawn.runs[0]) == len(x)
    assert np.allclose(drawn.values[0][:, 0], x) and np.allclose(drawn.values[0][:, 1], y)
    assert len(drawn.triangles) > 0
    # Two thirds along the first side, off it a little: the side's far end.
    (ax, ay), (bx, by) = drawn.runs[0][0], drawn.runs[0][1]
    picked = figure.point_at(ax + (bx - ax) * 0.66, ay - 3.0)
    assert picked is not None and picked[:2] == (0, 1)
    with pytest.raises(plotcore.Error):
        figure.set_line_time(line, np.arange(6.0))
    with pytest.raises(ValueError):
        figure.add_path([0.0, 1.0], [0.0], "short")


def test_bins_are_an_area_under_every_line_and_read_as_their_edges():
    figure = Figure()
    line = figure.add_bins([0.0, 1.0, 2.0, 3.0, 4.0], [2.0, 5.0, math.nan, 1.0], "counts")
    figure.add_line(np.linspace(0.0, 6.0, 5), "over")
    assert figure.line(line).kind == plotcore.LineKind.BINS
    figure.set_size(800, 500)
    scene = figure.scene()
    bins = scene.lines[0]
    assert bins.kind == plotcore.LineKind.BINS
    assert len(bins.area) == 18 and len(bins.rings) == 2 and len(bins.ring_values) == 2
    assert np.allclose(bins.ring_values[0][0], (0.0, 2.0))
    assert math.isclose(bins.fill[3], bins.colour[3] * 0.35)
    # Asked for no areas, the edge alone.
    bare = figure.scene(forms=plotcore.FORM_ALL & ~plotcore.FORM_AREAS).lines[0]
    assert len(bare.area) == 0 and not bare.rings and len(bare.runs) == 2
    with pytest.raises(ValueError):
        figure.add_bins([0.0, 1.0], [1.0, 2.0])
    with pytest.raises(plotcore.Error):
        figure.add_bins([0.0, 2.0, 1.0], [1.0, 2.0])


def test_a_band_is_an_area_between_two_curves_read_as_both():
    figure = Figure()
    low = np.arange(101.0) / 10.0
    line = figure.add_band(low, low + 2.0, "spread")
    assert figure.line(line).kind == plotcore.LineKind.BAND
    figure.settings["legend"] = False
    figure.set_size(800, 500)
    band = figure.scene().lines[0]
    assert band.kind == plotcore.LineKind.BAND
    assert len(band.rings) == 1 and len(band.area) > 0 and not band.runs
    assert math.isclose(band.fill[3], band.colour[3] * 0.25)
    x, y = figure.pixel_at(40.0, 5.0)
    figure.hover(x, y)
    reading = figure.scene().reading
    assert reading.element == 40 and reading.y_text == "4\u2013" "6"
    with pytest.raises(ValueError):
        figure.add_band([0.0, 1.0], [1.0])


def test_a_map_is_an_image_of_tiles_read_as_the_value_under_the_pointer():
    figure = Figure()
    values = np.arange(6.0).reshape(2, 3)
    line = figure.add_grid([0.0, 1.0, 2.0], [0.0, 10.0], values, "map")
    assert figure.line(line).kind == plotcore.LineKind.GRID
    figure.settings["legend"] = False
    figure.set_size(800, 500)
    figure.set_grid_mask(line, values == 0.0, (0.5, 0.5, 0.5, 1.0), hatch=True)
    drawn = figure.scene().lines[0]
    assert drawn.kind == plotcore.LineKind.GRID
    assert drawn.image is not None and not drawn.runs
    x, y = figure.pixel_at(1.2, 9.0)
    figure.hover(x, y)
    reading = figure.scene().reading
    assert reading.element == 4 and reading.value == 4.0 and reading.value_text
    figure.set_grid(line, [0.0, 2.0], [0.0, 10.0], [[1.0, 2.0], [3.0, 4.0]])
    figure.set_grid_mask(line, None)
    assert figure.line(line).length == 4
    with pytest.raises(ValueError):
        figure.add_grid([0.0, 1.0], [0.0], np.zeros((2, 1)))
    with pytest.raises(plotcore.Error):
        figure.add_grid([1.0, 0.0], [0.0], [1.0, 2.0])


def test_a_click_selects_the_point_under_it_and_the_selection_reads_back():
    x, y = cloud(400)
    figure = scatter_of(x, y)
    drawn = figure.scene().lines[0]
    px, py = drawn.markers[17]
    picked = figure.point_at(px, py, points_only=True)
    assert picked is not None and picked[0] == 0 and picked[1] == drawn.marker_elements[17]
    version = figure.selection_version
    figure.press(px, py)
    figure.release(px, py)
    assert list(figure.selection(0)) == [drawn.marker_elements[17]]
    assert figure.selection_version > version
    figure.line(0).selection = [3, 1, 2]
    assert list(figure.line(0).selection) == [1, 2, 3]
    figure.clear_selection()
    assert len(figure.selection(0)) == 0
    # The points a box holds, which selects nothing; and a click left to the host.
    held = figure.points_in(px - 40, py - 40, px + 40, py + 40)
    assert held.shape[1] == 2 and len(held) > 0 and set(held[:, 0]) == {0}
    assert list(held[:, 1]) == sorted(held[:, 1]) and len(figure.selection(0)) == 0
    figure.settings["pointClicks"] = False
    figure.press(px, py)
    figure.release(px, py)
    assert len(figure.selection(0)) == 0
    figure.settings["pointClicks"] = True
    # The crosshair reads the point and says which it is.
    figure.hover(px, py)
    reading = figure.scene().reading
    assert reading.valid and reading.element == drawn.marker_elements[17]


def test_a_reference_is_drawn_in_the_data_s_units_and_is_no_line():
    figure = plotcore.Figure()
    figure.add_line(np.linspace(0.0, 1.0, 101), "data")
    figure.set_size(800, 500)
    upper = figure.add_rule("y", 0.5, "upper", dash="dashed", inFit=True)
    bounds = figure.add_box(-math.inf, 50.0, 0.25, 0.75, fill=(0.5, 0.5, 0.5, 0.25))
    assert isinstance(upper, plotcore.Reference) and (upper.id, bounds.id) == (0, 1)
    scene = figure.scene()
    data = [m for m in scene.under if m.layer == plotcore.Layer.DATA]
    assert sum(m.kind == plotcore.MarkKind.SEGMENT for m in data) > 30
    assert [m.text for m in data if m.kind == plotcore.MarkKind.TEXT] == ["upper"]
    assert len(scene.legend) == 1
    # Set by name, as a line's settings are; a colour of None is the faint ink.
    upper["over"] = True
    upper["colour"] = (0.9, 0.3, 0.1)
    upper["colour"] = None
    with pytest.raises(plotcore.Error):
        upper["dash"] = "wavy"
    over = figure.scene().over
    assert over[0].layer == plotcore.Layer.DATA
    figure.add_slope(0.0, 0.0, 0.01, "parity")
    figure.add_text(50.0, 0.1, "a note", across="middle")
    upper.remove()
    with pytest.raises(plotcore.Error):
        upper.remove()
    texts = [m.text for m in figure.scene().under if m.kind == plotcore.MarkKind.TEXT
             and m.layer == plotcore.Layer.DATA]
    assert texts == ["parity", "a note"]
    figure.clear_references()
    assert not [m for m in figure.scene().under if m.layer == plotcore.Layer.DATA]


def test_an_axis_the_host_names_is_numbered_and_ruled_with_its_words():
    figure = plotcore.Figure()
    figure.add_line(np.array([0.2, 0.9, 0.4, 0.6]), "run")
    figure.set_size(640, 400)
    figure.set_ticks("x", [0, 1, 2, 3], ["mass", "speed", "drag", "cost"])

    def written():
        return {m.text for m in figure.scene().over if m.kind == plotcore.MarkKind.TEXT}

    assert {"mass", "speed", "drag", "cost"} <= written()
    with pytest.raises(ValueError):
        figure.set_ticks("y", [1, 2], ["one"])
    with pytest.raises(plotcore.Error):
        figure.set_ticks("y", [math.nan], ["nan"])
    figure.set_ticks("x")
    assert "mass" not in written()


def test_a_selection_marked_squares_its_points_and_a_focus_rings_one():
    x, y = cloud(400)
    figure = scatter_of(x, y)
    figure.add_line(np.linspace(0.0, 1.0, 20), "trend")
    figure.line(0).selection = [3, 30, 300]
    figure.settings["selectionStyle"] = "mark"
    scene = figure.scene()

    def over(kind):
        return [m for m in figure.scene().over
                if m.layer == plotcore.Layer.DATA and m.kind == kind]

    # Nothing dimmed: the points in the scatter's one colour, at its strength.
    assert len(scene.lines[0].marker_colours) == 0 and scene.lines[0].colour[3] == 1.0
    assert len(over(plotcore.MarkKind.BOX)) == 3
    figure.settings["focusLine"] = 0
    figure.settings["focusElement"] = 30
    rings = over(plotcore.MarkKind.CIRCLE)
    px, py = figure.pixel_at(x[30], y[30])
    assert len(rings) == 1 and rings[0].x0 == pytest.approx(px) and rings[0].y0 == pytest.approx(py)
    figure.line(1).settings["emphasised"] = True
    assert figure.scene().lines[-1].line == 1
    assert '"emphasised":true' in figure.state()
    figure.settings["selectionStyle"] = "dim"
    assert not over(plotcore.MarkKind.BOX)


def test_a_scatter_s_points_are_labelled_beside_them_and_a_crowd_keeps_the_top_ones():
    x, y = cloud(2000)
    figure = scatter_of(x, y)
    figure.set_point_labels(0, [f"#{k}" for k in range(len(x))])
    figure.set_selection(0, [42])

    def labels():
        return [m for m in figure.scene().over
                if m.layer == plotcore.Layer.DATA and m.kind == plotcore.MarkKind.TEXT]

    drawn = labels()
    assert 0 < len(drawn) < len(x) and drawn[0].text == "#42"
    figure.settings["pointLabels"] = False
    assert not labels()
    figure.settings["pointLabels"] = True
    with pytest.raises(plotcore.Error):
        figure.set_point_labels(0, ["one"])
    figure.set_point_labels(0, None)
    assert not labels()


def test_a_scatter_s_marker_is_its_shape_and_its_swatch_is_that_marker():
    x, y = cloud(300)
    figure = scatter_of(x, y)
    figure.settings["legend"] = True
    figure.line(0).settings["marker"] = "square"
    figure.line(0).settings["markerFilled"] = False
    figure.line(0).settings["markerSize"] = 8.0
    scene = figure.scene()
    line = scene.lines[0]
    assert line.marker_shape == plotcore.MarkerShape.SQUARE and not line.marker_filled
    assert line.marker_radius == pytest.approx(4.0) and line.marker_edge > 0
    assert scene.legend[0].marker == plotcore.MarkerShape.SQUARE
    swatches = [m for m in scene.over if m.kind == plotcore.MarkKind.MARKER]
    assert len(swatches) == 1 and swatches[0].shape == plotcore.MarkerShape.SQUARE
    assert swatches[0].fill[3] == 0 and swatches[0].stroke[3] > 0
    with pytest.raises(plotcore.Error):
        figure.line(0).settings["marker"] = "star"


def test_an_overview_is_numbered_as_the_axis_it_is_of():
    figure = plotcore.Figure()
    figure.settings["xClock"] = True
    ticks = figure.ticks_between("x", 0.0, 7200.0, 800.0)
    assert [text for _, text in ticks[:3]] == ["0 s", "15:00", "30:00"]
    assert ticks[4] == (3600.0, "1:00:00")
    assert figure.axis_text("x", 65.25, 0.0, 4.0) == "1:05.250"
    assert figure.ticks_between("x", 1.0, 1.0, 800.0) == []
    figure.settings["decimalComma"] = True
    assert figure.axis_text("x", 65.25, 0.0, 4.0) == "1:05,250"


def test_steps_the_stated_view_and_a_host_s_ground():
    figure = figure_of([1.0, 3.0, 2.0], height=400)
    line = next(iter(figure.lines()))
    line.settings["steps"] = True
    assert line.settings["steps"] is True
    figure.settings["viewAsStated"] = True
    assert figure.settings["paneColour"] is None
    figure.settings["paneColour"] = (0.2, 0.2, 0.2, 1.0)
    assert figure.settings["paneColour"] == pytest.approx((0.2, 0.2, 0.2, 1.0))
    figure.settings["paneColour"] = None
    assert figure.settings["paneColour"] is None


@pytest.mark.parametrize("name", ["bandFillColour", "bandEdgeColour", "readoutGroundColour",
                                  "readoutInkColour"])
def test_the_band_and_the_readout_take_a_host_s_colours(name):
    figure = figure_of([1.0, 3.0, 2.0], height=400)
    assert figure.settings[name] is None
    figure.settings[name] = (0.2, 0.4, 0.6, 0.5)
    assert figure.settings[name] == pytest.approx((0.2, 0.4, 0.6, 0.5))
    figure.settings[name] = None
    assert figure.settings[name] is None

BLUE, RED = (0.0, 0.0, 1.0, 1.0), (1.0, 0.0, 0.0, 1.0)


def test_a_map_is_coloured_in_colours_of_one_s_own():
    figure = plotcore.Figure()
    figure.add_grid([0.0, 1.0], [0.0, 1.0], [0.0, 1.0, 2.0, 3.0])
    assert figure.colour_stops == []
    figure.colour_stops = [BLUE, RED]
    assert figure.colour_stops == [BLUE, RED]
    figure.colour_stops = None
    assert figure.colour_stops == []


def test_a_line_is_coloured_by_what_it_is_at():
    figure = figure_of([0.0, 100.0, 0.0])
    line = figure.line(0)
    assert line.value_colours == [] and line.casing[3] == 0.0
    left = figure.scene().area.x
    line.value_colours = [(25.0, BLUE), (75.0, RED)]
    line.settings["valueBar"] = True
    line.settings["casingWidth"] = 0.5
    line.casing = (1.0, 1.0, 1.0, 1.0)
    assert line.value_colours == [(25.0, BLUE), (75.0, RED)]
    scene = figure.scene()
    edge, drawn = scene.lines
    assert edge.casing and not drawn.casing and edge.line == drawn.line
    assert scene.area.x > left, "the bar has its room"
    assert len(drawn.shades) == 2 and not drawn.shades_across
    assert drawn.colours_at([drawn.shades[0] - 1.0])[0] == pytest.approx(RED)
    assert drawn.colours_at([drawn.shades.mean()])[0] == pytest.approx((0.5, 0.0, 0.5, 1.0))
    assert edge.colours_at([0.0])[0] == pytest.approx(edge.colour)
    with pytest.raises(plotcore.Error):
        line.value_colours = [(2.0, BLUE), (1.0, RED)]
    line.value_colours = None
    line.casing = None
    assert len(figure.scene().lines[0].shades) == 0


def test_a_point_has_a_tag_and_is_found_under_the_pointer():
    figure = Figure()
    figure.set_size(800, 500)
    figure.add_line([i / 100 for i in range(101)], "ramp")
    peak = figure.add_point(50, 0.5, "peak", tag=True, note="the highest", marker="diamond",
                            line=0, ground=(0.0, 0.36, 0.36, 1.0))
    with pytest.raises(plotcore.Error):
        peak["line"] = 7
    figure.scene()
    x, y = figure.pixel_at(50, 0.5)
    found, part = figure.reference_at(x, y)
    assert (found.id, part) == (peak.id, "mark")
    assert figure.reference_at(-9, -9) is None


def test_a_reader_may_ask_its_figure_and_not_change_it():
    # It closed the figure that was reading it, and took the interpreter along.
    values = np.sin(np.arange(400_000) * 0.01)
    figure = figure_of()
    figure.budget_bytes = 200_000
    line = figure.add_line(values, "waves")
    assert figure.line(line).base_bucket > 1
    asked = []

    def reader(first, count):
        asked.append(figure.line(line).length)
        for change in (figure.clear, figure.scene, lambda: figure.remove_line(line)):
            with pytest.raises(plotcore.Error) as refused:
                change()
            assert refused.value.status in (3, 4)
        return values[first:first + count]

    figure.set_line_reader(line, reader)
    figure.set_view(1000, 1200, -1, 1)
    scene = figure.scene()
    assert asked and set(asked) == {400_000}
    assert len(scene.lines) == 1 and len(figure) == 1

    figure.set_line_reader(line, lambda first, count: figure.close())
    figure.set_view(2000, 2200, -1, 1)
    figure.scene()
    with pytest.raises(plotcore.Error):
        figure.scene()


@pytest.mark.parametrize("index", [2**32, -(2**32), 2**64])
def test_a_line_past_every_line_is_not_line_0(index):
    figure = figure_of([1.0, 2.0])
    with pytest.raises(Exception, match="no number|no line"):
        figure.set_line_time(index, [5.0, 6.0])
    assert not figure.line(0).has_time


def test_a_name_that_is_no_text_names_a_line():
    # As os.fsdecode gives the name of a file that is not UTF-8.
    figure = figure_of()
    figure.add_line([1.0, 2.0], b"run\xff.mf4".decode("utf-8", "surrogateescape"))
    assert figure.line(0).name == "run?.mf4"
    view = figure.state().replace('"title":""', '"title":"a\\ud800b"')
    figure.restore(view)
    assert figure.settings["title"] == "a\ufffdb"
    assert figure.scene().width == 800 and "a\\ud800b" not in figure.state()


def test_a_measure_that_is_refused_leaves_the_one_before():
    figure = figure_of([1.0, 2.0])
    figure.set_text_measure(lambda text, role: 6.0 * len(text), lambda role: 12.0)
    held = figure._measure
    handle, figure._handle = figure._handle, None
    with pytest.raises(plotcore.Error):
        figure.set_text_measure(lambda text, role: 9.0, lambda role: 9.0)
    with pytest.raises(plotcore.Error):
        figure.set_text_measure(None)
    figure._handle = handle
    assert figure._measure is held, "the C side still calls these"
    figure.scene()
