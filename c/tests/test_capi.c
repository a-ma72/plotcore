/* SPDX-FileCopyrightText: 2026 Jonas Sattler
 * SPDX-License-Identifier: BSD-3-Clause */

/* plotcore.h, from C.
 *
 * Compiled as C on purpose: a header that only a C++ compiler accepts is not a
 * C interface, and Python's ctypes and Rust's FFI both read it as one. Two
 * halves. The first holds the interface to its own rules -- a status for every
 * failure, nothing borrowed, a context let go exactly once. The second runs
 * golden/script.txt and writes down every scene it asks for, which is
 * the digest the Python and Rust bindings are held to.
 *
 *     test_capi                              the contract
 *     test_capi SCRIPT EXPECTED              ...and the golden script
 *     test_capi SCRIPT EXPECTED --write      ...rewriting EXPECTED */

#include "plotcore.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#define strtok_r strtok_s
#endif

static int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: CHECK(%s) failed: %s\n", __FILE__, __LINE__, #condition,       \
                    plotcore_last_error());                                                        \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

/* --- the contract ------------------------------------------------------------ */

static int reads = 0;
static int released = 0;

static int readRamp(void* context, int64_t first, int64_t count, double* out)
{
    (void)context;
    ++reads;
    for (int64_t i = 0; i < count; ++i) {
        out[i] = (double)(first + i);
    }
    return 1;
}

static void releaseContext(void* context)
{
    (void)context;
    ++released;
}

static int widths = 0;

static double measureWidth(void* context, const char* text, int32_t role)
{
    (void)context;
    (void)role;
    ++widths;
    return 7.0 * (double)strlen(text);
}

static double measureHeight(void* context, int32_t role)
{
    (void)context;
    return role == PLOTCORE_TEXT_TITLE ? 18.0 : 13.0;
}

static int digits = 0;

static double measureDigits(void* context, int32_t role)
{
    (void)context;
    (void)role;
    ++digits;
    return 8.0;
}

static void contract(void)
{
    CHECK(plotcore_abi_version() == PLOTCORE_ABI_VERSION);
    CHECK(strlen(plotcore_version()) > 0);

    /* A null figure is a status, not a crash. */
    CHECK(plotcore_add_line(NULL, NULL, 0, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(strlen(plotcore_last_error()) > 0);
    CHECK(plotcore_scene_new(NULL) == NULL);

    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    CHECK(plotcore_set_size(figure, 640, 400, 1) == PLOTCORE_OK);
    CHECK(strlen(plotcore_last_error()) == 0);

    /* Values are copied in: the caller's buffer may go at once. */
    double* values = malloc(1000 * sizeof(double));
    for (int i = 0; i < 1000; ++i) {
        values[i] = (double)(i % 100);
    }
    int32_t line = -1;
    CHECK(plotcore_add_line(figure, values, 1000, "teeth", &line) == PLOTCORE_OK);
    CHECK(line == 0);
    memset(values, 0, 1000 * sizeof(double));
    free(values);
    double minimum = 0;
    double maximum = 0;
    CHECK(plotcore_line_extent(figure, 0, &minimum, &maximum) == PLOTCORE_OK);
    CHECK(minimum == 0.0 && maximum == 99.0);
    CHECK(plotcore_line_length(figure, 0) == 1000);
    char name[16];
    int64_t named = 0;
    CHECK(plotcore_get_line_name(figure, 0, name, sizeof name, &named) == PLOTCORE_OK);
    CHECK(named == 5 && strcmp(name, "teeth") == 0);
    CHECK(plotcore_line_ready(figure, 0) == 1 && plotcore_line_ready(figure, 9) == -1);
    CHECK(plotcore_line_has_time(figure, 0) == 0);
    CHECK(plotcore_set_line_text(figure, 0, "axisLabel", "volts") == PLOTCORE_OK);
    CHECK(plotcore_get_line_text(figure, 0, "axisLabel", name, sizeof name, NULL) == PLOTCORE_OK);
    CHECK(strcmp(name, "volts") == 0);
    int32_t pickable = 0;
    CHECK(plotcore_get_line_bool(figure, 0, "pickable", &pickable) == PLOTCORE_OK && pickable == 1);
    CHECK(plotcore_set_line_bool(figure, 0, "pickable", 0) == PLOTCORE_OK);
    CHECK(plotcore_get_line_bool(figure, 0, "pickable", &pickable) == PLOTCORE_OK && pickable == 0);
    CHECK(plotcore_set_line_bool(figure, 0, "pickable", 1) == PLOTCORE_OK);
    int emphasised = 1;
    CHECK(plotcore_get_line_bool(figure, 0, "emphasised", &emphasised) == PLOTCORE_OK &&
          emphasised == 0);
    /* A marker by name, filled or not, at a size of its own. */
    {
        char shape[16];
        int64_t written = 0;
        CHECK(plotcore_get_line_text(figure, 0, "marker", shape, sizeof shape, &written) ==
                  PLOTCORE_OK &&
              strcmp(shape, "circle") == 0);
        CHECK(plotcore_set_line_text(figure, 0, "marker", "star") == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_line_text(figure, 0, "marker", "diamond") == PLOTCORE_OK);
        CHECK(plotcore_get_line_text(figure, 0, "marker", shape, sizeof shape, &written) ==
                  PLOTCORE_OK &&
              strcmp(shape, "diamond") == 0);
        CHECK(plotcore_set_line_number(figure, 0, "markerSize", -1) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_line_bool(figure, 0, "markerFilled", 0) == PLOTCORE_OK);
        CHECK(plotcore_set_line_text(figure, 0, "marker", "circle") == PLOTCORE_OK);
        CHECK(plotcore_set_line_bool(figure, 0, "markerFilled", 1) == PLOTCORE_OK);
    }
    /* On the colour axis: a value, NaN for none, and what none is drawn in. */
    {
        double value = 0.0;
        CHECK(plotcore_get_line_number(figure, 0, "colourValue", &value) == PLOTCORE_OK &&
              isnan(value));
        CHECK(plotcore_set_line_number(figure, 0, "colourValue", INFINITY) ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_line_number(figure, 0, "colourValue", 4.0) == PLOTCORE_OK);
        CHECK(plotcore_set_line_bool(figure, 0, "colourByValue", 1) == PLOTCORE_OK);
        CHECK(plotcore_set_line_number(figure, 0, "colourValue", NAN) == PLOTCORE_OK);
        CHECK(plotcore_set_line_bool(figure, 0, "colourByValue", 0) == PLOTCORE_OK);
        plotcore_rgba missing = {1.0, 1.0, 1.0, 1.0};
        CHECK(plotcore_get_colour(figure, "colourMissing", &missing) == PLOTCORE_OK &&
              missing.alpha < 0.0);
        const plotcore_rgba red = {1.0, 0.0, 0.0, 1.0};
        CHECK(plotcore_set_colour(figure, "colourMissing", red) == PLOTCORE_OK);
        CHECK(plotcore_get_colour(figure, "colourMissing", &missing) == PLOTCORE_OK &&
              missing.red == 1.0 && missing.alpha == 1.0);
        const plotcore_rgba none = {0.0, 0.0, 0.0, -1.0};
        CHECK(plotcore_set_colour(figure, "colourMissing", none) == PLOTCORE_OK);
        CHECK(plotcore_get_colour(figure, "colourMissing", &missing) == PLOTCORE_OK &&
              missing.alpha < 0.0);
        plotcore_rgba first = {0};
        plotcore_rgba last = {0};
        plotcore_rgba turned = {0};
        CHECK(plotcore_ramp_colour("viridis", 0.0, 0, &first) == PLOTCORE_OK);
        CHECK(plotcore_ramp_colour("viridis", 1.0, 0, &last) == PLOTCORE_OK);
        CHECK(plotcore_ramp_colour("viridis", 0.0, 1, &turned) == PLOTCORE_OK &&
              turned.red == last.red && turned.blue == last.blue && first.red != last.red);
        CHECK(plotcore_ramp_colour("rainbow", 0.5, 0, &first) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_ramp_colour("viridis", NAN, 0, &first) == PLOTCORE_ERROR_ARGUMENT);
    }
    CHECK(plotcore_set_line_bool(figure, 0, "noSuchThing", 1) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_number(figure, 0, "scale", 0.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_number(figure, 0, "xFactor", 0.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_transform(figure, 0, 0.0, 0.0, 1.0, 0.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_transform(figure, 0, 1.0, 2.0, 1.0, 3.0) == PLOTCORE_OK);
    {
        double xFactor = 0;
        double xOffset = 0;
        double yOffset = 0;
        CHECK(plotcore_get_line_number(figure, 0, "xFactor", &xFactor) == PLOTCORE_OK &&
              xFactor == 1.0);
        CHECK(plotcore_get_line_number(figure, 0, "xOffset", &xOffset) == PLOTCORE_OK &&
              xOffset == 2.0);
        CHECK(plotcore_get_line_number(figure, 0, "yOffset", &yOffset) == PLOTCORE_OK &&
              yOffset == 3.0);
        CHECK(plotcore_set_line_transform(figure, 0, 1.0, 0.0, 1.0, 0.0) == PLOTCORE_OK);
    }
    CHECK(plotcore_set_line_text(figure, 0, "noSuchThing", "x") == PLOTCORE_ERROR_ARGUMENT);
    /* A width and a dash of its own, and stretches of it dashed. */
    CHECK(plotcore_set_line_number(figure, 0, "width", -1.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_text(figure, 0, "dash", "wavy") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_text(figure, 0, "dash", "dotted") == PLOTCORE_OK);
    CHECK(plotcore_get_line_text(figure, 0, "dash", name, sizeof name, NULL) == PLOTCORE_OK &&
          strcmp(name, "dotted") == 0);
    CHECK(plotcore_set_line_text(figure, 0, "dash", "solid") == PLOTCORE_OK);
    uint8_t flags[1000];
    memset(flags, 0, sizeof flags);
    flags[500] = flags[501] = 1;
    CHECK(plotcore_set_line_dashed(figure, 0, flags, 999) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_line_has_dashes(figure, 0) == 0);
    CHECK(plotcore_set_line_dashed(figure, 0, flags, 1000) == PLOTCORE_OK);
    CHECK(plotcore_line_has_dashes(figure, 0) == 1);
    CHECK(plotcore_set_line_dashed(figure, 0, NULL, 0) == PLOTCORE_OK);
    CHECK(plotcore_line_has_dashes(figure, 0) == 0);
    /* An index axis of its own, refused without a step. */
    CHECK(plotcore_set_line_index_axis(figure, 0, 0.0, 0.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_index_axis(figure, 0, NAN, 1.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_index_axis(figure, 9, 0.0, 1.0) == PLOTCORE_ERROR_RANGE);
    CHECK(plotcore_set_line_index_axis(figure, 0, 3.0, 0.5) == PLOTCORE_OK);
    CHECK(plotcore_line_has_time(figure, 0) == 0);
    CHECK(plotcore_set_line_time(figure, 0, NULL, 0) == PLOTCORE_OK);

    /* References are numbered from 0, keep their numbers, and are drawn on the
     * data layer. */
    {
        int32_t rule = -1;
        int32_t box = -1;
        CHECK(plotcore_add_rule(figure, 2, 1.0, NULL, &rule) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_rule(figure, 1, 50.0, "nominal", &rule) == PLOTCORE_OK);
        CHECK(plotcore_add_box(figure, -INFINITY, 500.0, 10.0, 90.0, NULL, &box) == PLOTCORE_OK);
        CHECK(rule == 0 && box == 1);
        CHECK(plotcore_set_reference_text(figure, rule, "dash", "dashed") == PLOTCORE_OK);
        CHECK(plotcore_set_reference_text(figure, rule, "dash", "wavy") == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_reference_text(figure, rule, "across", "middle") == PLOTCORE_OK);
        CHECK(plotcore_set_reference_number(figure, rule, "width", -1.0) ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_reference_bool(figure, rule, "inFit", 1) == PLOTCORE_OK);
        CHECK(plotcore_set_reference_bool(figure, rule, "nothing", 1) == PLOTCORE_ERROR_ARGUMENT);
        const plotcore_rgba none = {0, 0, 0, -1};
        CHECK(plotcore_set_reference_colour(figure, rule, "colour", none) == PLOTCORE_OK);
        CHECK(plotcore_set_reference_bool(figure, 9, "over", 1) == PLOTCORE_ERROR_RANGE);
        plotcore_scene* drawn = plotcore_scene_new(figure);
        int64_t data = 0;
        plotcore_mark mark;
        for (int64_t i = 0; i < plotcore_scene_under_count(drawn); ++i) {
            plotcore_scene_under(drawn, i, &mark);
            data += mark.layer == PLOTCORE_LAYER_DATA;
        }
        CHECK(data > 10);
        plotcore_scene_free(drawn);
        /* A point on a line's axes, its label a tag; and what is under the
         * pointer. */
        int32_t point = -1;
        int32_t under = -1;
        int32_t part = -1;
        CHECK(plotcore_add_point(figure, 500.0, 50.0, "peak", &point) == PLOTCORE_OK);
        CHECK(point == 2);
        CHECK(plotcore_set_reference_bool(figure, point, "tag", 1) == PLOTCORE_OK);
        CHECK(plotcore_set_reference_text(figure, point, "note", "the highest") == PLOTCORE_OK);
        CHECK(plotcore_set_reference_text(figure, point, "marker", "diamond") == PLOTCORE_OK);
        CHECK(plotcore_set_reference_text(figure, point, "marker", "star") ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_reference_number(figure, point, "markerSize", 9.0) == PLOTCORE_OK);
        CHECK(plotcore_set_reference_number(figure, point, "line", 0.0) == PLOTCORE_OK);
        CHECK(plotcore_set_reference_number(figure, point, "line", 99.0) == PLOTCORE_ERROR_RANGE);
        CHECK(plotcore_set_reference_colour(figure, point, "ground", none) == PLOTCORE_OK);
        CHECK(plotcore_reference_at(figure, -5.0, -5.0, 4.0, &under, &part) == PLOTCORE_OK);
        CHECK(under == -1);
        CHECK(plotcore_reference_at(figure, 0.0, 0.0, 4.0, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_remove_reference(figure, rule) == PLOTCORE_OK);
        CHECK(plotcore_remove_reference(figure, rule) == PLOTCORE_ERROR_RANGE);
        CHECK(plotcore_clear_references(figure) == PLOTCORE_OK);
        CHECK(plotcore_remove_reference(figure, box) == PLOTCORE_ERROR_RANGE);
    }
    /* A line coloured by its values, with an edge. */
    {
        const double at[] = {100.0, 400.0, 900.0};
        const double falling[] = {100.0, 50.0, 900.0};
        const plotcore_rgba inks[] = {{0, 0, 1, 1}, {0, 1, 0, 1}, {1, 0, 0, 1}};
        const plotcore_rgba white = {1, 1, 1, 1};
        double values[3] = {0};
        plotcore_rgba colours[3];
        CHECK(plotcore_set_line_value_colours(figure, 0, falling, inks, 3) ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_line_value_colours(figure, 0, at, NULL, 3) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_line_value_colours(figure, 99, at, inks, 3) == PLOTCORE_ERROR_RANGE);
        CHECK(plotcore_line_value_colours(figure, 0, NULL, NULL, 0) == 0);
        CHECK(plotcore_set_line_value_colours(figure, 0, at, inks, 3) == PLOTCORE_OK);
        CHECK(plotcore_line_value_colours(figure, 0, values, colours, 3) == 3);
        CHECK(values[1] == 400.0 && colours[1].green == 1.0 && colours[2].red == 1.0);
        CHECK(plotcore_set_line_bool(figure, 0, "valueBar", 1) == PLOTCORE_OK);
        CHECK(plotcore_set_line_casing(figure, 0, white) == PLOTCORE_OK);
        CHECK(plotcore_set_line_number(figure, 0, "casingWidth", 1.0) == PLOTCORE_OK);
        plotcore_scene* drawn = plotcore_scene_new(figure);
        CHECK(plotcore_scene_line_casing(drawn, 0) == 1);
        CHECK(plotcore_scene_line_casing(drawn, 1) == 0);
        CHECK(plotcore_scene_line_shade_count(drawn, 0) == 0);
        const int64_t shades = plotcore_scene_line_shade_count(drawn, 1);
        CHECK(shades >= 2);
        CHECK(plotcore_scene_line_shades(drawn, 1)[0] < plotcore_scene_line_shades(drawn, 1)[1]);
        CHECK(plotcore_scene_line_shade_colours(drawn, 1)[3] == 1.0);
        CHECK(plotcore_scene_line_shades_across(drawn, 1) == 0);
        CHECK(plotcore_scene_line_shade_count(drawn, 99) == 0);
        plotcore_scene_free(drawn);
        CHECK(plotcore_set_line_value_colours(figure, 0, NULL, NULL, 0) == PLOTCORE_OK);
        CHECK(plotcore_colour_stops(figure, NULL, 0) == 0);
        CHECK(plotcore_set_colour_stops(figure, NULL, 3) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_colour_stops(figure, inks, 3) == PLOTCORE_OK);
        CHECK(plotcore_colour_stops(figure, colours, 3) == 3 && colours[0].blue == 1.0);
        CHECK(plotcore_set_colour_stops(figure, NULL, 0) == PLOTCORE_OK);
        CHECK(plotcore_set_line_number(figure, 0, "casingWidth", 0.0) == PLOTCORE_OK);
        CHECK(plotcore_set_line_bool(figure, 0, "valueBar", 0) == PLOTCORE_OK);
    }
    /* An axis the host names, and its own again. */
    {
        const double at[] = {0.0, 500.0, 999.0};
        const char* said[] = {"first", "middle", "last"};
        const double nowhere[] = {NAN};
        CHECK(plotcore_set_ticks(figure, 2, at, said, 3) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_ticks(figure, 0, NULL, said, 3) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_ticks(figure, 0, nowhere, said, 1) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_ticks(figure, 0, at, said, 3) == PLOTCORE_OK);
        CHECK(plotcore_set_ticks(figure, 0, NULL, NULL, 0) == PLOTCORE_OK);
    }

    /* A line that does not exist is a range, a setting that does not exist an
     * argument, and a call out of order a state. */
    CHECK(plotcore_set_line_bool(figure, 7, "visible", 1) == PLOTCORE_ERROR_RANGE);
    CHECK(plotcore_set_bool(figure, "noSuchThing", 1) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "grid", "tartan") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_number(figure, "xLogBase", 1.0) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_append_line(figure, 0, &minimum, 1) == PLOTCORE_ERROR_STATE);
    /* What a fit takes in is none as NaN, which no other number may be. */
    {
        double fit = 0.0;
        CHECK(plotcore_get_number(figure, "fitYLow", &fit) == PLOTCORE_OK && isnan(fit));
        CHECK(plotcore_set_number(figure, "fitYLow", -3.0) == PLOTCORE_OK);
        CHECK(plotcore_get_number(figure, "fitYLow", &fit) == PLOTCORE_OK && fit == -3.0);
        CHECK(plotcore_set_number(figure, "fitYLow", NAN) == PLOTCORE_OK);
        CHECK(plotcore_get_number(figure, "fitYLow", &fit) == PLOTCORE_OK && isnan(fit));
        CHECK(plotcore_set_number(figure, "fitYLow", INFINITY) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_number(figure, "gridStepX", NAN) == PLOTCORE_ERROR_ARGUMENT);
    }

    /* Settings read back as they were written. */
    CHECK(plotcore_set_bool(figure, "xLog", 1) == PLOTCORE_OK);
    int32_t on = 0;
    CHECK(plotcore_get_bool(figure, "xLog", &on) == PLOTCORE_OK && on == 1);
    CHECK(plotcore_set_bool(figure, "xLog", 0) == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "title", "a title") == PLOTCORE_OK);
    char small[4];
    int64_t length = 0;
    CHECK(plotcore_get_text(figure, "title", small, sizeof small, &length) == PLOTCORE_OK);
    CHECK(length == 7 && strcmp(small, "a t") == 0);
    CHECK(plotcore_set_text(figure, "colours.mode", "viridis") == PLOTCORE_OK);
    plotcore_rgba blue = {0.1, 0.2, 0.9, 1.0};
    CHECK(plotcore_set_line_colour(figure, 0, blue) == PLOTCORE_OK);
    int32_t has = 0;
    plotcore_rgba back = {0, 0, 0, 0};
    CHECK(plotcore_get_line_colour(figure, 0, &has, &back) == PLOTCORE_OK);
    CHECK(has == 1 && back.blue == 0.9);
    CHECK(plotcore_clear_line_colour(figure, 0) == PLOTCORE_OK);
    CHECK(plotcore_get_line_colour(figure, 0, &has, &back) == PLOTCORE_OK && has == 0);

    /* The palettes are named and listed. */
    CHECK(plotcore_palette_count() == 5);
    CHECK(strcmp(plotcore_palette_name(0), "okabe-ito") == 0);
    CHECK(plotcore_palette_name(99) == NULL);
    plotcore_rgba stops[32];
    CHECK(plotcore_palette("okabe-ito", 1, stops, 32) == 8);
    CHECK(plotcore_palette("viridis", 1, stops, 32) == 5);
    CHECK(plotcore_palette("plaid", 1, stops, 32) == -1);

    /* A streamed line is not drawn until it is finished. */
    CHECK(plotcore_begin_line(figure, 300, "streamed", &line) == PLOTCORE_OK && line == 1);
    CHECK(plotcore_line_ready(figure, 1) == 0);
    double piece[100];
    for (int i = 0; i < 100; ++i) {
        piece[i] = i;
    }
    for (int i = 0; i < 3; ++i) {
        CHECK(plotcore_append_line(figure, 1, piece, 100) == PLOTCORE_OK);
    }
    plotcore_scene* scene = plotcore_scene_new(figure);
    CHECK(scene != NULL && plotcore_scene_line_count(scene) == 1);
    plotcore_scene_free(scene);
    CHECK(plotcore_finish_line(figure, 1) == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    CHECK(scene != NULL && plotcore_scene_line_count(scene) == 2);
    plotcore_line_info info;
    CHECK(plotcore_scene_line(scene, 1, &info) == PLOTCORE_OK);
    CHECK(info.line == 1 && info.run_count == 1);
    CHECK(plotcore_scene_line_run_length(scene, 1, 0) == 300);
    const double* run = plotcore_scene_line_run(scene, 1, 0);
    CHECK(run != NULL && run[0] < run[2]);
    CHECK(info.triangle_points % 3 == 0 && info.triangle_points > 0);
    CHECK(plotcore_scene_over_count(scene) > 0);
    plotcore_mark mark;
    int texts = 0;
    for (int64_t i = 0; i < plotcore_scene_over_count(scene); ++i) {
        CHECK(plotcore_scene_over(scene, i, &mark) == PLOTCORE_OK);
        if (mark.kind == PLOTCORE_MARK_TEXT) {
            CHECK(mark.text != NULL && mark.base != NULL && mark.exponent != NULL);
            ++texts;
        }
        else {
            CHECK(mark.text == NULL);
        }
    }
    CHECK(texts > 0);
    CHECK(plotcore_scene_over(scene, -1, &mark) == PLOTCORE_ERROR_RANGE);
    CHECK(plotcore_scene_under(scene, plotcore_scene_under_count(scene), &mark) ==
          PLOTCORE_ERROR_RANGE);
    plotcore_scene_free(scene);

    /* A scene asked for strips alone carries them and nothing it was not
     * asked for; a picture of another size asks the lines for nothing. */
    plotcore_scene_request request = {0};
    request.forms = PLOTCORE_FORM_STRIPS;
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(scene != NULL && plotcore_scene_line(scene, 1, &info) == PLOTCORE_OK);
    CHECK(info.run_count == 1 && info.triangle_points == 0);
    CHECK(plotcore_scene_line_run(scene, 1, 0) == NULL);
    CHECK(plotcore_scene_line_strip_length(scene, 1, 0) == 600);
    plotcore_scene_free(scene);

    /* Bars take the place of a dense line's stroke, for a host that asks. */
    CHECK(plotcore_set_text(figure, "drawing", "bars") == PLOTCORE_OK);
    char drawing[16];
    int64_t drawingLength = 0;
    CHECK(plotcore_get_text(figure, "drawing", drawing, 16, &drawingLength) == PLOTCORE_OK);
    CHECK(strcmp(drawing, "bars") == 0);
    CHECK(plotcore_set_text(figure, "drawing", "plaid") == PLOTCORE_ERROR_ARGUMENT);
    scene = plotcore_scene_new(figure);
    int64_t barred = -1;
    for (int64_t i = 0; i < plotcore_scene_line_count(scene); ++i) {
        if (plotcore_scene_line_bar_count(scene, i) > 0) {
            barred = i;
        }
    }
    CHECK(barred >= 0);
    CHECK(plotcore_scene_line(scene, barred, &info) == PLOTCORE_OK);
    CHECK(info.run_count == 0 && info.triangle_points == 0);
    CHECK(plotcore_scene_line_bars(scene, barred) != NULL);
    CHECK(plotcore_scene_line_bar_values(scene, barred) != NULL);
    plotcore_scene_free(scene);
    request.forms = PLOTCORE_FORM_RUNS;
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(plotcore_scene_line_bar_count(scene, barred) == 0);
    CHECK(plotcore_scene_line_run_length(scene, barred, 0) > 0);
    plotcore_scene_free(scene);
    request.forms = PLOTCORE_FORM_BARS;
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(plotcore_scene_line_bar_count(scene, barred) > 0);
    CHECK(plotcore_scene_line_bar_values(scene, barred) == NULL);
    plotcore_scene_free(scene);
    CHECK(plotcore_set_text(figure, "drawing", "stroke") == PLOTCORE_OK);

    request.forms = PLOTCORE_FORM_ALL;
    request.picture = 1;
    request.width = 1200;
    request.height = 900;
    request.transparent = 1;
    scene = plotcore_scene_request_new(figure, &request);
    double pictureWidth = 0;
    double pictureHeight = 0;
    plotcore_scene_size(scene, &pictureWidth, &pictureHeight);
    CHECK(pictureWidth == 1200 && pictureHeight == 900);
    CHECK(plotcore_scene_ground(scene).alpha == 0);
    plotcore_scene_free(scene);

    /* A reader's context is let go once: when it is replaced, here. */
    reads = 0;
    released = 0;
    CHECK(plotcore_set_line_reader(figure, 0, readRamp, &reads, releaseContext) == PLOTCORE_OK);
    CHECK(plotcore_set_line_reader(figure, 0, readRamp, &reads, releaseContext) == PLOTCORE_OK);
    CHECK(released == 1);
    CHECK(plotcore_remove_line(figure, 0) == PLOTCORE_OK);
    CHECK(released == 2);
    CHECK(plotcore_line_count(figure) == 1);

    /* The host's measure is what the frame is laid out by. */
    widths = 0;
    CHECK(plotcore_set_text_measure(figure, measureWidth, measureHeight, NULL) == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    CHECK(widths > 0);
    plotcore_scene_free(scene);
    CHECK(plotcore_set_text_measure(figure, measureWidth, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
    /* ...and by how tall its digits are, where it says that too. */
    digits = 0;
    CHECK(plotcore_set_text_measure_digits(figure, measureWidth, measureHeight, measureDigits,
                                           NULL) == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    CHECK(digits > 0);
    plotcore_scene_free(scene);
    CHECK(plotcore_set_text_measure_digits(figure, NULL, NULL, measureDigits, NULL) ==
          PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text_measure(figure, NULL, NULL, NULL) == PLOTCORE_OK);

    /* A view written down reads back, and what is not one is refused. */
    CHECK(plotcore_wheel(figure, 320, 200, 360, PLOTCORE_SHIFT) == PLOTCORE_OK);
    double x0 = 0;
    double x1 = 0;
    CHECK(plotcore_view(figure, &x0, &x1, NULL, NULL) == PLOTCORE_OK);
    CHECK(plotcore_state(figure, NULL, 0, &length) == PLOTCORE_OK && length > 0);
    char* state = malloc((size_t)length + 1);
    CHECK(plotcore_state(figure, state, length + 1, NULL) == PLOTCORE_OK);
    CHECK(plotcore_reset_view(figure) == PLOTCORE_OK);
    CHECK(plotcore_restore(figure, state) == PLOTCORE_OK);
    double y0 = 0;
    double again = 0;
    CHECK(plotcore_view(figure, &y0, &again, NULL, NULL) == PLOTCORE_OK);
    CHECK(y0 == x0 && again == x1);
    CHECK(plotcore_restore(figure, "{]") == PLOTCORE_ERROR_ARGUMENT);
    free(state);

    /* The view without the lines' settings, the zoom of each axis, and a
     * window of x with y fitted to what lies in it. */
    CHECK(plotcore_state_without_lines(figure, NULL, 0, &length) == PLOTCORE_OK && length > 0);
    state = malloc((size_t)length + 1);
    CHECK(plotcore_state_without_lines(figure, state, length + 1, NULL) == PLOTCORE_OK);
    CHECK(strstr(state, "\"lines\"") == NULL && strstr(state, "\"view\"") != NULL);
    free(state);
    double zoomX = 0;
    double zoomY = 0;
    CHECK(plotcore_zoom(figure, &zoomX, &zoomY) == PLOTCORE_OK && zoomX > 1.0 && zoomY == 1.0);
    CHECK(plotcore_set_x_view(figure, 100, 200) == PLOTCORE_OK);
    CHECK(plotcore_view(figure, &x0, &x1, &y0, &again) == PLOTCORE_OK);
    CHECK(fabs(x0 - 100) < 1e-6 && fabs(x1 - 200) < 1e-6 && y0 < 0.0 && again > 99.0);
    CHECK(plotcore_set_x_view(figure, 0, NAN) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_reset_view(figure) == PLOTCORE_OK);

    /* A pixel's value and a value's pixel, and the wheel left to the page. */
    double atX = 0;
    double atY = 0;
    double backX = 0;
    double backY = 0;
    CHECK(plotcore_data_at(figure, 300, 150, -1, &atX, &atY) == 1);
    CHECK(plotcore_pixel_at(figure, atX, atY, -1, &backX, &backY) == 1);
    CHECK(fabs(backX - 300) < 1e-6 && fabs(backY - 150) < 1e-6);
    CHECK(plotcore_data_at(figure, 300, 150, 9, &atX, &atY) == 0);
    CHECK(plotcore_takes_wheel(figure, 0) == 1);
    CHECK(plotcore_set_text(figure, "wheelZoom", "control") == PLOTCORE_OK);
    CHECK(plotcore_takes_wheel(figure, 0) == 0 && plotcore_takes_wheel(figure, PLOTCORE_CONTROL));
    CHECK(plotcore_set_text(figure, "wheelZoom", "sometimes") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "wheelZoom", "always") == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "zoomModifiers", "keycaps") == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "zoomModifiers", "sideways") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "zoomModifiers", "viewer") == PLOTCORE_OK);

    plotcore_figure_free(figure);

    /* A scatter: points in, values and colours on them, markers or an image
     * out, a point picked and selected. */
    figure = plotcore_figure_new();
    CHECK(plotcore_set_size(figure, 640, 400, 1) == PLOTCORE_OK);
    double xs[500];
    double ys[500];
    double vs[500];
    uint8_t rgba[4 * 500];
    for (int i = 0; i < 500; ++i) {
        xs[i] = (double)(i % 25);
        ys[i] = (double)(i / 25);
        vs[i] = (double)i;
        rgba[4 * i] = (uint8_t)i;
        rgba[4 * i + 1] = 0;
        rgba[4 * i + 2] = 200;
        rgba[4 * i + 3] = 255;
    }
    int32_t points = -1;
    CHECK(plotcore_add_points(figure, xs, ys, 500, "grid", &points) == PLOTCORE_OK && points == 0);
    CHECK(plotcore_line_kind(figure, 0) == PLOTCORE_POINTS);
    CHECK(plotcore_line_kind(figure, 3) == -1);
    CHECK(plotcore_line_length(figure, 0) == 500);
    CHECK(plotcore_add_points(figure, NULL, ys, 5, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_append_line(figure, 0, vs, 1) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_set_line_time(figure, 0, vs, 500) == PLOTCORE_ERROR_STATE);
    released = 0;
    CHECK(plotcore_set_line_reader(figure, 0, readRamp, NULL, releaseContext) ==
          PLOTCORE_ERROR_STATE);
    CHECK(released == 0); /* refused before it was taken: still the caller's */
    CHECK(plotcore_set_line_time_reader(figure, 0, 500, readRamp, NULL, releaseContext) ==
          PLOTCORE_ERROR_STATE);
    CHECK(released == 0);
    CHECK(plotcore_set_point_values(figure, 0, vs, 499) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_point_values(figure, 0, vs, 500) == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "pointDrawing", "markers") == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "pointDrawing", "plaid") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "colourMap", "inferno") == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "colourMap", "okabe-ito") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_number(figure, "colourLogBase", 0.5) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "colourLabel", "rank") == PLOTCORE_OK);
    char pointDrawing[16];
    CHECK(plotcore_get_text(figure, "pointDrawing", pointDrawing, 16, NULL) == PLOTCORE_OK);
    CHECK(strcmp(pointDrawing, "markers") == 0);
    scene = plotcore_scene_new(figure);
    CHECK(scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
    CHECK(info.kind == PLOTCORE_POINTS && info.coloured == 1 && info.image_width == 0);
    CHECK(info.marker_count == 500 && info.run_count == 0);
    const double* centres = plotcore_scene_line_markers(scene, 0);
    const double* colours = plotcore_scene_line_marker_colours(scene, 0);
    const int64_t* elements = plotcore_scene_line_marker_elements(scene, 0);
    const double* where = plotcore_scene_line_marker_values(scene, 0);
    CHECK(centres != NULL && colours != NULL && elements != NULL && where != NULL);
    CHECK(where[2 * 7] == xs[elements[7]] && where[2 * 7 + 1] == ys[elements[7]]);
    double barLow = 0;
    double barHigh = 0;
    int32_t barLog = -1;
    plotcore_rect bar = {0, 0, 0, 0};
    CHECK(plotcore_scene_colour_axis(scene, &barLow, &barHigh, &barLog, &bar) == 1);
    CHECK(barLow == 0.0 && barHigh == 499.0 && barLog == 0 && bar.width > 0);
    const plotcore_rect paneArea = plotcore_scene_area(scene);
    CHECK(bar.x > paneArea.x + paneArea.width);
    int64_t ramps = 0;
    for (int64_t i = 0; i < plotcore_scene_over_count(scene); ++i) {
        plotcore_scene_over(scene, i, &mark);
        ramps += mark.kind == PLOTCORE_MARK_BOX && mark.fill_to.alpha > 0 ? 1 : 0;
    }
    CHECK(ramps > 0);
    /* The point under a marker, and a click that selects it. What the scene
     * says is copied out first: its arrays go with it. */
    const double cx = centres[2 * 40];
    const double cy = centres[2 * 40 + 1];
    const int64_t under = elements[40];
    plotcore_scene_free(scene);
    plotcore_picked picked;
    CHECK(plotcore_point_at(figure, cx, cy, 12.0, 1, &picked) == 1);
    CHECK(picked.line == 0 && picked.element == under && picked.x == xs[under]);
    CHECK(plotcore_press(figure, cx, cy, PLOTCORE_BUTTON_LEFT, 0) == PLOTCORE_OK);
    CHECK(plotcore_release(figure, cx, cy, PLOTCORE_BUTTON_LEFT, 0) == PLOTCORE_OK);
    CHECK(plotcore_selection_count(figure, 0) == 1);
    int64_t chosen[4] = {0, 0, 0, 0};
    int64_t many = 0;
    CHECK(plotcore_get_selection(figure, 0, chosen, 4, &many) == PLOTCORE_OK);
    CHECK(many == 1 && chosen[0] == picked.element);
    const uint64_t version = plotcore_selection_version(figure);
    const int64_t three[3] = {1, 2, 3};
    CHECK(plotcore_set_selection(figure, 0, three, 3) == PLOTCORE_OK);
    CHECK(plotcore_selection_count(figure, 0) == 3 && plotcore_selection_version(figure) > version);
    CHECK(plotcore_clear_selection(figure) == PLOTCORE_OK &&
          plotcore_selection_count(figure, 0) == 0);
    /* The points a box holds, copied out by the same two calls; and a click
     * left to the host, which selects nothing. */
    int64_t held = 0;
    CHECK(plotcore_points_in(figure, cx - 30, cy - 30, cx + 30, cy + 30, NULL, NULL, 0, &held) ==
              PLOTCORE_OK &&
          held > 0);
    int32_t heldLines[1] = {-1};
    int64_t heldElements[1] = {-1};
    CHECK(plotcore_points_in(figure, cx - 30, cy - 30, cx + 30, cy + 30, heldLines, heldElements, 1,
                             NULL) == PLOTCORE_OK);
    CHECK(heldLines[0] == 0 && heldElements[0] >= 0 && plotcore_selection_count(figure, 0) == 0);
    CHECK(plotcore_set_bool(figure, "pointClicks", 0) == PLOTCORE_OK);
    CHECK(plotcore_press(figure, cx, cy, PLOTCORE_BUTTON_LEFT, 0) == PLOTCORE_OK);
    CHECK(plotcore_release(figure, cx, cy, PLOTCORE_BUTTON_LEFT, 0) == PLOTCORE_OK);
    CHECK(plotcore_selection_count(figure, 0) == 0);
    CHECK(plotcore_set_bool(figure, "pointClicks", 1) == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "bandButton", "middle") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "doubleClick", "empty") == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "doubleClick", "fit") == PLOTCORE_OK);
    /* A selection marked rather than dimmed; a focus, which names data and is
     * no part of a view. */
    CHECK(plotcore_set_text(figure, "selectionStyle", "glow") == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_text(figure, "selectionStyle", "mark") == PLOTCORE_OK);
    {
        char style[8];
        int64_t written = 0;
        CHECK(plotcore_get_text(figure, "selectionStyle", style, sizeof style, &written) ==
                  PLOTCORE_OK &&
              strcmp(style, "mark") == 0);
        double focus = 0;
        CHECK(plotcore_get_number(figure, "focusLine", &focus) == PLOTCORE_OK && focus == -1);
        CHECK(plotcore_set_number(figure, "focusLine", 0) == PLOTCORE_OK);
        CHECK(plotcore_set_number(figure, "focusElement", 7) == PLOTCORE_OK);
        CHECK(plotcore_get_number(figure, "focusElement", &focus) == PLOTCORE_OK && focus == 7);
        CHECK(plotcore_set_number(figure, "focusLine", NAN) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_number(figure, "focusLine", -1) == PLOTCORE_OK);
        CHECK(plotcore_get_number(figure, "focusLine", &focus) == PLOTCORE_OK && focus == -1);
    }
    CHECK(plotcore_set_text(figure, "selectionStyle", "dim") == PLOTCORE_OK);
    /* Labels at points: one a point, or none. */
    {
        const char* two[] = {"a", "b"};
        CHECK(plotcore_set_point_labels(figure, 0, two, 2) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_point_labels(figure, 0, NULL, 0) == PLOTCORE_OK);
        CHECK(plotcore_set_point_labels(figure, 99, NULL, 0) == PLOTCORE_ERROR_RANGE);
    }
    /* The crosshair reads a point's element and its value. */
    CHECK(plotcore_hover(figure, cx, cy) == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    const plotcore_reading read = plotcore_scene_reading(scene);
    CHECK(read.valid == 1 && read.element == picked.element && read.value == vs[read.element]);
    CHECK(read.value_text != NULL && strlen(read.value_text) > 0);
    plotcore_scene_free(scene);
    /* Colours of their own beat the values, and draw no bar; as an image, the
     * points are pixels. */
    CHECK(plotcore_set_point_colours(figure, 0, rgba, 500) == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "pointDrawing", "image") == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    CHECK(plotcore_scene_colour_axis(scene, NULL, NULL, NULL, NULL) == 0);
    CHECK(plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
    CHECK(info.image_width > 0 && info.image_height > 0 && info.marker_count == 0);
    const uint8_t* image = plotcore_scene_line_image(scene, 0);
    CHECK(image != NULL);
    int64_t inked = 0;
    for (int64_t p = 0; image != NULL && p < info.image_width * info.image_height; ++p) {
        inked += image[4 * p + 3] > 0 ? 1 : 0;
    }
    CHECK(inked > 500);
    plotcore_scene_free(scene);
    /* A host that paints no images is handed markers. */
    plotcore_scene_request markersOnly = {
        PLOTCORE_FORM_ALL & ~PLOTCORE_FORM_IMAGE, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0};
    scene = plotcore_scene_request_new(figure, &markersOnly);
    CHECK(plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK && info.marker_count == 500);
    plotcore_scene_free(scene);
    /* Points in pieces are the points whole. */
    int32_t streamed = -1;
    CHECK(plotcore_begin_points(figure, 500, "pieces", &streamed) == PLOTCORE_OK && streamed == 1);
    CHECK(plotcore_append_points(figure, 1, xs, ys, 250) == PLOTCORE_OK);
    CHECK(plotcore_append_points(figure, 1, xs + 250, ys + 250, 250) == PLOTCORE_OK);
    CHECK(plotcore_finish_line(figure, 1) == PLOTCORE_OK);
    CHECK(plotcore_append_points(figure, 1, xs, ys, 1) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_line_ready(figure, 1) == 1 && plotcore_line_length(figure, 1) == 500);
    plotcore_figure_free(figure);

    /* A path: drawn in the order given, a line's runs, its x its own. */
    figure = plotcore_figure_new();
    plotcore_set_size(figure, 800, 500, 1);
    {
        const double px[5] = {0.0, 4.0, 4.0, 0.0, 0.0};
        const double py[5] = {0.0, 0.0, 4.0, 4.0, 0.0};
        int32_t path = -1;
        CHECK(plotcore_add_path(figure, px, py, 5, "square", &path) == PLOTCORE_OK && path == 0);
        CHECK(plotcore_add_path(figure, NULL, py, 5, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_line_kind(figure, 0) == PLOTCORE_PATH);
        CHECK(plotcore_line_length(figure, 0) == 5 && plotcore_line_ready(figure, 0) == 1);
        CHECK(plotcore_set_line_time(figure, 0, px, 5) == PLOTCORE_ERROR_STATE);
        CHECK(plotcore_set_line_index_axis(figure, 0, 0.0, 1.0) == PLOTCORE_ERROR_STATE);
        const uint8_t flags[5] = {1, 1, 1, 1, 1};
        CHECK(plotcore_set_line_dashed(figure, 0, flags, 5) == PLOTCORE_ERROR_STATE);
        released = 0;
        CHECK(plotcore_set_line_reader(figure, 0, readRamp, NULL, releaseContext) ==
              PLOTCORE_ERROR_STATE);
        CHECK(released == 0);
        scene = plotcore_scene_new(figure);
        CHECK(scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
        CHECK(info.kind == PLOTCORE_PATH && info.run_count == 1 && info.marker_count == 0);
        const double* values = plotcore_scene_line_run_values(scene, 0, 0);
        CHECK(values != NULL && fabs(values[2 * 2] - 4.0) < 1e-9 &&
              fabs(values[2 * 2 + 1] - 4.0) < 1e-9);
        plotcore_scene_free(scene);
    }
    plotcore_figure_free(figure);

    /* Bins: an area under every line, as triangles and rings, and its edge. */
    figure = plotcore_figure_new();
    plotcore_set_size(figure, 800, 500, 1);
    {
        const double edges[5] = {0.0, 1.0, 2.0, 3.0, 4.0};
        const double counts[4] = {2.0, 5.0, NAN, 1.0};
        const double backwards[3] = {0.0, 2.0, 1.0};
        int32_t bins = -1;
        CHECK(plotcore_add_bins(figure, backwards, counts, 2, "no", &bins) ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_bins(figure, NULL, counts, 4, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_bins(figure, edges, counts, 4, "counts", &bins) == PLOTCORE_OK &&
              bins == 0);
        CHECK(plotcore_line_kind(figure, 0) == PLOTCORE_BINS);
        CHECK(plotcore_line_length(figure, 0) == 4);
        CHECK(plotcore_set_line_time(figure, 0, edges, 4) == PLOTCORE_ERROR_STATE);
        CHECK(plotcore_set_style(figure, "binFill", 0.5) == PLOTCORE_OK);
        scene = plotcore_scene_new(figure);
        CHECK(scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
        CHECK(info.kind == PLOTCORE_BINS &&
              fabs(info.fill.alpha - info.colour.alpha * 0.5) < 1e-12);
        /* Three bars, two stretches either side of the bin with no count. */
        CHECK(info.area_points == 18 && info.ring_count == 2 && info.run_count == 2);
        CHECK(plotcore_scene_line_area(scene, 0) != NULL);
        CHECK(plotcore_scene_line_ring_length(scene, 0, 0) == 6);
        const double* ring = plotcore_scene_line_ring_values(scene, 0, 0);
        /* From the first bar's top, along the tops and back along zero. */
        CHECK(ring != NULL && fabs(ring[0]) < 1e-9 && fabs(ring[1] - 2.0) < 1e-9);
        CHECK(plotcore_scene_line_ring(scene, 0, 2) == NULL);
        plotcore_scene_free(scene);
        /* A host that fills no area is handed its edge alone. */
        plotcore_scene_request request;
        memset(&request, 0, sizeof request);
        request.forms = PLOTCORE_FORM_ALL & ~PLOTCORE_FORM_AREAS;
        scene = plotcore_scene_request_new(figure, &request);
        CHECK(plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK && info.area_points == 0 &&
              info.ring_count == 0 && info.run_count == 2);
        plotcore_scene_free(scene);
    }
    plotcore_figure_free(figure);

    /* A band: an area alone, on a line's x. */
    figure = plotcore_figure_new();
    plotcore_set_size(figure, 800, 500, 1);
    {
        const double low[4] = {0.0, 1.0, NAN, 1.0};
        const double high[4] = {2.0, 3.0, 2.0, 3.0};
        const double time[4] = {10.0, 20.0, 30.0, 40.0};
        int32_t band = -1;
        CHECK(plotcore_add_band(figure, NULL, high, 4, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_band(figure, low, high, 4, "spread", &band) == PLOTCORE_OK && band == 0);
        CHECK(plotcore_line_kind(figure, 0) == PLOTCORE_BAND);
        CHECK(plotcore_set_line_time(figure, 0, time, 4) == PLOTCORE_OK);
        CHECK(plotcore_set_line_index_axis(figure, 0, 0.0, 1.0) == PLOTCORE_OK);
        const uint8_t flags[4] = {1, 1, 1, 1};
        CHECK(plotcore_set_line_dashed(figure, 0, flags, 4) == PLOTCORE_ERROR_STATE);
        CHECK(plotcore_set_style(figure, "bandFill", 0.5) == PLOTCORE_OK);
        scene = plotcore_scene_new(figure);
        CHECK(scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
        /* One piece before the NaN -- the sample after it alone has no area --
         * and no edge: an area alone. */
        CHECK(info.kind == PLOTCORE_BAND && info.ring_count == 1 && info.run_count == 0);
        CHECK(fabs(info.fill.alpha - info.colour.alpha * 0.5) < 1e-12);
        plotcore_scene_free(scene);
    }
    plotcore_figure_free(figure);

    /* A map: an image of tiles, read as the value under the pointer. */
    figure = plotcore_figure_new();
    plotcore_set_size(figure, 800, 500, 1);
    {
        const double xs[3] = {0.0, 1.0, 2.0};
        const double ys[2] = {0.0, 10.0};
        const double values[6] = {0.0, 1.0, 2.0, 3.0, 4.0, 5.0};
        const double back[2] = {1.0, 0.0};
        const uint8_t mask[6] = {1, 0, 0, 0, 0, 0};
        const plotcore_rgba grey = {0.5, 0.5, 0.5, 1.0};
        int32_t map = -1;
        CHECK(plotcore_add_grid(figure, xs, 3, ys, 2, NULL, NULL, NULL) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_grid(figure, back, 2, ys, 2, values, NULL, NULL) ==
              PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_add_grid(figure, xs, 3, ys, 2, values, "map", &map) == PLOTCORE_OK &&
              map == 0);
        CHECK(plotcore_line_kind(figure, 0) == PLOTCORE_GRID);
        CHECK(plotcore_set_line_time(figure, 0, xs, 3) == PLOTCORE_ERROR_STATE);
        CHECK(plotcore_set_grid_mask(figure, 0, mask, 5, grey, 0) == PLOTCORE_ERROR_ARGUMENT);
        CHECK(plotcore_set_grid_mask(figure, 0, mask, 6, grey, 1) == PLOTCORE_OK);
        scene = plotcore_scene_new(figure);
        CHECK(scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK);
        CHECK(info.kind == PLOTCORE_GRID && info.image_width > 0 && info.run_count == 0);
        plotcore_scene_free(scene);
        /* The tile round (1, 10) is read as 4. */
        double px = 0.0;
        double py = 0.0;
        CHECK(plotcore_pixel_at(figure, 1.2, 9.0, -1, &px, &py));
        CHECK(plotcore_hover(figure, px, py) == PLOTCORE_OK);
        scene = plotcore_scene_new(figure);
        const plotcore_reading reading = plotcore_scene_reading(scene);
        CHECK(reading.valid && reading.element == 4 && reading.value == 4.0 && reading.x == 1.0 &&
              reading.y == 10.0);
        plotcore_scene_free(scene);
        /* Replaced in place, by a map of other nodes; a map that is not one is
         * refused. */
        CHECK(plotcore_set_grid(figure, 0, xs, 2, ys, 2, values) == PLOTCORE_OK);
        CHECK(plotcore_line_length(figure, 0) == 4);
        CHECK(plotcore_add_line(figure, values, 6, NULL, NULL) == PLOTCORE_OK);
        CHECK(plotcore_set_grid(figure, 1, xs, 2, ys, 2, values) == PLOTCORE_ERROR_STATE);
        CHECK(plotcore_set_grid_mask(figure, 1, NULL, 0, grey, 0) == PLOTCORE_ERROR_STATE);
    }
    plotcore_figure_free(figure);

    /* ...and when the figure goes. */
    figure = plotcore_figure_new();
    double one = 1.0;
    CHECK(plotcore_add_line(figure, &one, 1, NULL, &line) == PLOTCORE_OK);
    released = 0;
    CHECK(plotcore_set_line_reader(figure, 0, readRamp, NULL, releaseContext) == PLOTCORE_OK);
    plotcore_figure_free(figure);
    CHECK(released == 1);
}

/* --- the golden script ----------------------------------------------------------- */

typedef struct Out
{
    char* text;
    size_t size;
    size_t capacity;
} Out;

static void put(Out* out, const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

static void put(Out* out, const char* format, ...)
{
    for (;;) {
        va_list args;
        va_start(args, format);
        const size_t room = out->capacity - out->size;
        const int wrote = vsnprintf(out->text + out->size, room, format, args);
        va_end(args);
        if (wrote >= 0 && (size_t)wrote < room) {
            out->size += (size_t)wrote;
            return;
        }
        out->capacity = out->capacity * 2 + (size_t)(wrote > 0 ? wrote : 256) + 1;
        out->text = realloc(out->text, out->capacity);
    }
}

/* A number as %.17g, which is a round trip; the comparison is numeric. */
#define G "%.17g"

static void colour(Out* out, plotcore_rgba c)
{
    put(out, " " G " " G " " G " " G, c.red, c.green, c.blue, c.alpha);
}

typedef plotcore_status (*MarkAt)(const plotcore_scene*, int64_t, plotcore_mark*);

/* The segments of one layer as a count and sums, and every other mark on a
 * line of its own, in the order it is painted. */
static void marks(Out* out, const char* what, plotcore_scene* scene, int64_t count, MarkAt at)
{
    for (int layer = PLOTCORE_LAYER_GRID; layer <= PLOTCORE_LAYER_DATA; ++layer) {
        long long segments = 0;
        double x = 0;
        double y = 0;
        double width = 0;
        for (int64_t i = 0; i < count; ++i) {
            plotcore_mark m;
            at(scene, i, &m);
            if (m.kind == PLOTCORE_MARK_SEGMENT && m.layer == layer) {
                ++segments;
                x += m.x0;
                x += m.x1;
                y += m.y0;
                y += m.y1;
                width += m.width;
            }
        }
        if (segments > 0) {
            put(out, "%s segments %d %lld " G " " G " " G "\n", what, layer, segments, x, y, width);
        }
    }
    for (int64_t i = 0; i < count; ++i) {
        plotcore_mark m;
        at(scene, i, &m);
        switch (m.kind) {
        case PLOTCORE_MARK_BOX:
            put(out, "%s box %d %d %d " G " " G " " G " " G, what, m.layer, m.clipped, m.dashed,
                m.x0, m.y0, m.x1, m.y1);
            colour(out, m.fill);
            colour(out, m.stroke);
            put(out, " " G " " G, m.width, m.radius);
            if (m.fill_to.alpha > 0) {
                colour(out, m.fill_to);
            }
            put(out, "\n");
            break;
        case PLOTCORE_MARK_CIRCLE:
            put(out, "%s circle %d %d " G " " G " " G, what, m.layer, m.clipped, m.x0, m.y0,
                m.radius);
            colour(out, m.fill);
            colour(out, m.stroke);
            put(out, " " G "\n", m.width);
            break;
        case PLOTCORE_MARK_MARKER:
            put(out, "%s marker %d %d %d " G " " G " " G, what, m.layer, m.clipped, m.shape, m.x0,
                m.y0, m.radius);
            colour(out, m.fill);
            colour(out, m.stroke);
            put(out, " " G "\n", m.width);
            break;
        case PLOTCORE_MARK_TEXT:
            put(out, "%s text %d %d %d %d " G " " G " " G, what, m.layer, m.role, m.across, m.down,
                m.turn, m.x0, m.y0);
            colour(out, m.colour);
            put(out, " |%s\n", m.text);
            break;
        default:
            break;
        }
    }
}

static void digest(Out* out, plotcore_figure* figure, plotcore_scene* scene, int index)
{
    double w = 0;
    double h = 0;
    plotcore_scene_size(scene, &w, &h);
    put(out, "scene %d\nsize " G " " G "\n", index, w, h);
    const plotcore_rect area = plotcore_scene_area(scene);
    put(out, "area " G " " G " " G " " G "\n", area.x, area.y, area.width, area.height);
    double x0 = 0;
    double x1 = 0;
    double y0 = 0;
    double y1 = 0;
    plotcore_scene_view(scene, &x0, &x1, &y0, &y1);
    put(out, "view " G " " G " " G " " G "\n", x0, x1, y0, y1);
    put(out, "ground");
    colour(out, plotcore_scene_ground(scene));
    const plotcore_chrome chrome = plotcore_scene_chrome(scene);
    put(out, "\nchrome");
    colour(out, chrome.ink);
    colour(out, chrome.axis_rule);
    colour(out, chrome.cursor_ink);
    put(out, "\nmessage |%s\n", plotcore_scene_message(scene));
    for (int64_t i = 0; i < plotcore_scene_line_count(scene); ++i) {
        plotcore_line_info info;
        plotcore_scene_line(scene, i, &info);
        long long points = 0;
        double sx = 0;
        double sy = 0;
        double vx = 0;
        double vy = 0;
        for (int64_t r = 0; r < info.run_count; ++r) {
            const int64_t n = plotcore_scene_line_run_length(scene, i, r);
            const double* xy = plotcore_scene_line_run(scene, i, r);
            const double* values = plotcore_scene_line_run_values(scene, i, r);
            for (int64_t k = 0; k < n; ++k) {
                sx += xy[2 * k];
                sy += xy[2 * k + 1];
                vx += values[2 * k];
                vy += values[2 * k + 1];
            }
            points += n;
        }
        put(out, "line %d", info.line);
        colour(out, info.colour);
        put(out, " " G " %lld %lld %lld %lld " G " " G "\n", info.width, (long long)info.run_count,
            points, (long long)info.triangle_points, (long long)info.marker_count, sx, sy);
        put(out, "window " G " " G " %d %d %d " G " " G "\n", info.y_low, info.y_high, info.y_log,
            info.own, info.numbered, vx, vy);
        /* Written only where it is the line's own. */
        double x_low = 0;
        double x_high = 0;
        if (plotcore_scene_line_x(scene, i, &x_low, &x_high)) {
            put(out, "xwindow " G " " G "\n", x_low, x_high);
        }
        /* Written only where it is not a filled circle, which every line was. */
        if (info.marker_shape != PLOTCORE_MARKER_CIRCLE || !info.marker_filled) {
            put(out, "marker %d %d " G " " G "\n", info.marker_shape, info.marker_filled,
                info.marker_radius, info.marker_edge);
        }
        const int64_t bars = plotcore_scene_line_bar_count(scene, i);
        if (bars > 0) {
            const double* corners = plotcore_scene_line_bars(scene, i);
            const double* corners_values = plotcore_scene_line_bar_values(scene, i);
            double bx = 0;
            double by = 0;
            double bu = 0;
            double bv = 0;
            for (int64_t k = 0; k < 2 * bars; ++k) {
                bx += corners[2 * k];
                by += corners[2 * k + 1];
                bu += corners_values[2 * k];
                bv += corners_values[2 * k + 1];
            }
            put(out, "bars %lld " G " " G " " G " " G "\n", (long long)bars, bx, by, bu, bv);
        }
        /* Written only for a line with an area, which no line had. */
        if (info.area_points > 0 || info.ring_count > 0) {
            const double* triangles = plotcore_scene_line_area(scene, i);
            double ax = 0;
            double ay = 0;
            double rx = 0;
            double ry = 0;
            double ru = 0;
            double rv = 0;
            long long corners = 0;
            for (int64_t k = 0; k < info.area_points; ++k) {
                ax += triangles[2 * k];
                ay += triangles[2 * k + 1];
            }
            for (int64_t r = 0; r < info.ring_count; ++r) {
                const int64_t n = plotcore_scene_line_ring_length(scene, i, r);
                const double* ring = plotcore_scene_line_ring(scene, i, r);
                const double* values = plotcore_scene_line_ring_values(scene, i, r);
                for (int64_t k = 0; ring != NULL && k < n; ++k) {
                    rx += ring[2 * k];
                    ry += ring[2 * k + 1];
                }
                for (int64_t k = 0; values != NULL && k < n; ++k) {
                    ru += values[2 * k];
                    rv += values[2 * k + 1];
                }
                corners += ring != NULL ? n : 0;
            }
            put(out, "area");
            colour(out, info.fill);
            put(out, " %lld %lld %lld " G " " G " " G " " G " " G " " G "\n",
                (long long)info.area_points, (long long)info.ring_count, corners, ax, ay, rx, ry,
                ru, rv);
        }
        if (info.kind == PLOTCORE_POINTS) {
            const double* centres = plotcore_scene_line_markers(scene, i);
            const double* colours = plotcore_scene_line_marker_colours(scene, i);
            const int64_t* elements = plotcore_scene_line_marker_elements(scene, i);
            const double* values = plotcore_scene_line_marker_values(scene, i);
            double mx = 0;
            double my = 0;
            double me = 0;
            double rgba[4] = {0, 0, 0, 0};
            double ux = 0;
            double uy = 0;
            for (int64_t k = 0; k < info.marker_count; ++k) {
                mx += centres[2 * k];
                my += centres[2 * k + 1];
                me += (double)elements[k];
                for (int c = 0; c < 4 && colours != NULL; ++c) {
                    rgba[c] += colours[4 * k + c];
                }
                if (values != NULL) {
                    ux += values[2 * k];
                    uy += values[2 * k + 1];
                }
            }
            put(out, "points %lld " G " " G " " G " " G " " G " " G " " G " " G " " G " " G "\n",
                (long long)info.marker_count, info.marker_radius, mx, my, me, rgba[0], rgba[1],
                rgba[2], rgba[3], ux, uy);
        }
        if ((info.kind == PLOTCORE_POINTS || info.kind == PLOTCORE_GRID) && info.image_width > 0) {
            {
                const uint8_t* image = plotcore_scene_line_image(scene, i);
                long long covered = 0;
                for (int64_t p = 0; p < info.image_width * info.image_height; ++p) {
                    covered += image[4 * p + 3] >= 128 ? 1 : 0;
                }
                put(out, "image %lld %lld " G " " G " " G " " G " %lld\n",
                    (long long)info.image_width, (long long)info.image_height, info.image_rect.x,
                    info.image_rect.y, info.image_rect.width, info.image_rect.height, covered);
                if (info.kind == PLOTCORE_GRID) {
                    long long sums[4] = {0, 0, 0, 0};
                    for (int64_t p = 0; p < info.image_width * info.image_height * 4; ++p) {
                        sums[p % 4] += image[p];
                    }
                    put(out, "tiles %lld %lld %lld %lld\n", sums[0], sums[1], sums[2], sums[3]);
                }
            }
        }
    }
    marks(out, "under", scene, plotcore_scene_under_count(scene), plotcore_scene_under);
    marks(out, "over", scene, plotcore_scene_over_count(scene), plotcore_scene_over);
    const int64_t legend = plotcore_scene_legend_count(scene);
    for (int64_t i = 0; i < legend; ++i) {
        plotcore_legend_entry e;
        plotcore_scene_legend(scene, i, &e);
        put(out, "legend %d", e.line);
        colour(out, e.colour);
        put(out, " " G " " G " " G " " G " " G " " G " |%s\n", e.x0, e.y0, e.x1, e.y1, e.text_x,
            e.text_y, e.name);
        if (e.marker_shape != PLOTCORE_MARKER_CIRCLE || !e.marker_filled) {
            put(out, "legend_marker %d %d\n", e.marker_shape, e.marker_filled);
        }
    }
    if (legend > 0) {
        const plotcore_rect r = plotcore_scene_legend_rect(scene);
        put(out, "legend_rect " G " " G " " G " " G "\n", r.x, r.y, r.width, r.height);
    }
    const plotcore_reading reading = plotcore_scene_reading(scene);
    put(out, "reading %d %d " G " " G " " G " " G " |%s|%s\n", reading.valid, reading.line,
        reading.x, reading.y, reading.px, reading.py, reading.x_text, reading.y_text);
    if (reading.valid && (reading.element >= 0 || reading.value_text[0] != '\0')) {
        put(out, "reading_element %lld |%s\n", (long long)reading.element, reading.value_text);
    }
    double barLow = 0;
    double barHigh = 0;
    int32_t barLog = 0;
    plotcore_rect bar = {0, 0, 0, 0};
    if (plotcore_scene_colour_axis(scene, &barLow, &barHigh, &barLog, &bar)) {
        put(out, "colour_axis " G " " G " %d " G " " G " " G " " G "\n", barLow, barHigh, barLog,
            bar.x, bar.y, bar.width, bar.height);
    }
    plotcore_rect band = {0, 0, 0, 0};
    const int present = plotcore_scene_band(scene, &band);
    put(out, "band %d " G " " G " " G " " G "\n", present, band.x, band.y, band.width, band.height);
    for (int32_t line = 0; line < plotcore_line_count(figure); ++line) {
        const int64_t count = plotcore_selection_count(figure, line);
        if (count > 0) {
            int64_t* chosen = malloc((size_t)count * sizeof(int64_t));
            plotcore_get_selection(figure, line, chosen, count, NULL);
            long long sum = 0;
            for (int64_t k = 0; k < count; ++k) {
                sum += (long long)chosen[k];
            }
            free(chosen);
            put(out, "selection %d %lld %lld\n", line, (long long)count, sum);
        }
    }
}

/* The generators of README.md. */
/* README.md's map: nodes from `words`, six of them, and a value a node. */
static int gridOf(char** words, int count, double** xs, int64_t* nx, double** ys, int64_t* ny,
                  double** values)
{
    if (count < 6) {
        return 0;
    }
    const double x0 = atof(words[0]);
    const double dx = atof(words[1]);
    const double y0 = atof(words[3]);
    const double dy = atof(words[4]);
    *nx = atoll(words[2]);
    *ny = atoll(words[5]);
    *xs = malloc((size_t)(*nx > 0 ? *nx : 1) * sizeof(double));
    *ys = malloc((size_t)(*ny > 0 ? *ny : 1) * sizeof(double));
    *values = malloc((size_t)(*nx * *ny > 0 ? *nx * *ny : 1) * sizeof(double));
    for (int64_t i = 0; i < *nx; ++i) {
        (*xs)[i] = x0 + (double)i * dx;
    }
    for (int64_t j = 0; j < *ny; ++j) {
        (*ys)[j] = y0 + (double)j * dy;
        for (int64_t i = 0; i < *nx; ++i) {
            (*values)[j * *nx + i] = (i * j) % 19 == 5 ? NAN : (double)((i * 7 + j * 13) % 17);
        }
    }
    return 1;
}

static double* generate(char** words, int count, int64_t* length, int* used)
{
    if (count < 2) {
        return NULL;
    }
    const char* kind = words[0];
    const int64_t n = atoll(words[1]);
    double* v = malloc((size_t)(n > 0 ? n : 1) * sizeof(double));
    *length = n;
    if (strcmp(kind, "ramp") == 0 && count >= 4) {
        const double from = atof(words[2]);
        const double step = atof(words[3]);
        for (int64_t i = 0; i < n; ++i) {
            v[i] = from + (double)i * step;
        }
        *used = 4;
    }
    else if (strcmp(kind, "quadratic") == 0 && count >= 3) {
        const double scale = atof(words[2]);
        for (int64_t i = 0; i < n; ++i) {
            v[i] = scale * (double)(i + 1) * (double)(i + 1);
        }
        *used = 3;
    }
    else if (strcmp(kind, "square") == 0 && count >= 5) {
        const int64_t period = atoll(words[2]);
        const double low = atof(words[3]);
        const double high = atof(words[4]);
        for (int64_t i = 0; i < n; ++i) {
            v[i] = (i % period) < period / 2 ? low : high;
        }
        *used = 5;
    }
    else if (strcmp(kind, "burst") == 0 && count >= 4) {
        const int64_t from = atoll(words[2]);
        const int64_t to = atoll(words[3]);
        for (int64_t i = 0; i < n; ++i) {
            v[i] = i >= from && i < to ? (i % 2 == 0 ? -100.0 : 100.0) : (double)i * 0.0001;
        }
        *used = 4;
    }
    else if (strcmp(kind, "holes") == 0 && count >= 3) {
        const int64_t every = atoll(words[2]);
        for (int64_t i = 0; i < n; ++i) {
            v[i] = (i % every) < 3 ? NAN : (double)i;
        }
        *used = 3;
    }
    else if (strcmp(kind, "cloud") == 0 && count >= 3) {
        /* Twice as many values as asked: the x and then the y of each point,
         * each the mean of two draws of the walk's stream. */
        uint32_t state = (uint32_t)strtoul(words[2], NULL, 10);
        free(v);
        v = malloc((size_t)(n > 0 ? 2 * n : 1) * sizeof(double));
        for (int64_t i = 0; i < 2 * n; ++i) {
            state = state * 1103515245u + 12345u;
            const double a = (double)((state >> 16) & 0x7fffu) / 32767.0;
            state = state * 1103515245u + 12345u;
            const double b = (double)((state >> 16) & 0x7fffu) / 32767.0;
            v[i] = (a + b) / 2.0;
        }
        *used = 3;
    }
    else if (strcmp(kind, "walk") == 0 && count >= 3) {
        uint32_t state = (uint32_t)strtoul(words[2], NULL, 10);
        double at = 0.0;
        for (int64_t i = 0; i < n; ++i) {
            state = state * 1103515245u + 12345u;
            at += (double)((state >> 16) & 0x7fffu) / 32767.0 - 0.5;
            v[i] = (i % 997 == 996) ? at + 500.0 : at;
        }
        *used = 3;
    }
    else {
        free(v);
        return NULL;
    }
    return v;
}

static int32_t modifiersOf(const char* word)
{
    int32_t bits = 0;
    if (strstr(word, "shift") != NULL) {
        bits |= PLOTCORE_SHIFT;
    }
    if (strstr(word, "control") != NULL) {
        bits |= PLOTCORE_CONTROL;
    }
    if (strstr(word, "alt") != NULL) {
        bits |= PLOTCORE_ALT;
    }
    return bits;
}

static plotcore_button buttonOf(const char* word)
{
    if (strcmp(word, "middle") == 0) {
        return PLOTCORE_BUTTON_MIDDLE;
    }
    if (strcmp(word, "right") == 0) {
        return PLOTCORE_BUTTON_RIGHT;
    }
    return PLOTCORE_BUTTON_LEFT;
}

/* The text after the first `skip` words of `line`. */
static const char* rest(const char* line, int skip)
{
    const char* at = line;
    for (int i = 0; i < skip && at != NULL; ++i) {
        at = strchr(at, ' ');
        if (at != NULL) {
            ++at;
        }
    }
    return at != NULL ? at : "";
}

/* Where marker `k` of drawn scatter `line` is, in `last`. */
static int markerAt(plotcore_scene* last, int line, int64_t k, double* x, double* y)
{
    for (int64_t i = 0; last != NULL && i < plotcore_scene_line_count(last); ++i) {
        plotcore_line_info info;
        plotcore_scene_line(last, i, &info);
        if (info.line != line || k >= info.marker_count) {
            continue;
        }
        const double* xy = plotcore_scene_line_markers(last, i);
        *x = xy[2 * k];
        *y = xy[2 * k + 1];
        return 1;
    }
    return 0;
}

/* The figure as a file: a scene in the forms a file draws, written as SVG,
 * and how many of each element it has. Counts rather than the text, which
 * holds every coordinate to a thousandth of a pixel: the scenes' digests hold
 * the coordinates, and this holds that the writer drew each of them. */
static const char* const kSvgElements[] = {"<polyline", "<path",    "<circle",
                                           "<rect",     "<line ",   "<text",
                                           "<image",    "<polygon", "<linearGradient"};

static size_t occurrences(const char* text, const char* what)
{
    size_t count = 0;
    for (const char* at = strstr(text, what); at != NULL; at = strstr(at + strlen(what), what)) {
        ++count;
    }
    return count;
}

static plotcore_status svgCounts(Out* out, plotcore_figure* figure)
{
    plotcore_scene_request request = {0};
    request.forms =
        PLOTCORE_FORM_RUNS | PLOTCORE_FORM_BARS | PLOTCORE_FORM_IMAGE | PLOTCORE_FORM_AREAS;
    plotcore_scene* scene = plotcore_scene_request_new(figure, &request);
    if (scene == NULL) {
        return PLOTCORE_ERROR_INTERNAL;
    }
    int64_t length = 0;
    plotcore_status status = plotcore_scene_svg(scene, NULL, NULL, 0, &length);
    char* svg = (char*)malloc((size_t)length + 1);
    if (status == PLOTCORE_OK) {
        status = plotcore_scene_svg(scene, NULL, svg, length + 1, NULL);
    }
    if (status == PLOTCORE_OK) {
        put(out, "svg");
        for (size_t k = 0; k < sizeof kSvgElements / sizeof kSvgElements[0]; ++k) {
            put(out, " %zu", occurrences(svg, kSvgElements[k]));
        }
        put(out, "\n");
    }
    free(svg);
    plotcore_scene_free(scene);
    return status;
}

/* Where sample `sample` of drawn line `line`'s first run is, in `last`. */
static int sampleAt(plotcore_scene* last, int line, int64_t sample, double* x, double* y)
{
    for (int64_t i = 0; last != NULL && i < plotcore_scene_line_count(last); ++i) {
        plotcore_line_info info;
        plotcore_scene_line(last, i, &info);
        if (info.line != line || info.run_count < 1) {
            continue;
        }
        if (sample >= plotcore_scene_line_run_length(last, i, 0)) {
            return 0;
        }
        const double* xy = plotcore_scene_line_run(last, i, 0);
        *x = xy[2 * sample];
        *y = xy[2 * sample + 1];
        return 1;
    }
    return 0;
}

/* A time base the script generated, handed over through a reader. */
typedef struct
{
    double* values;
    int64_t count;
} Generated;

static int readGenerated(void* context, int64_t first, int64_t count, double* out)
{
    const Generated* generated = (const Generated*)context;
    if (first < 0 || first + count > generated->count) {
        return 0;
    }
    memcpy(out, generated->values + first, (size_t)count * sizeof(double));
    return 1;
}

static void freeGenerated(void* context)
{
    Generated* generated = (Generated*)context;
    free(generated->values);
    free(generated);
}

static int runScript(const char* path, Out* out)
{
    FILE* file = fopen(path, "r");
    if (file == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 0;
    }
    plotcore_figure* figure = plotcore_figure_new();
    plotcore_scene* last = NULL;
    char* kept = NULL;
    double pointerX = 0;
    double pointerY = 0;
    int scenes = 0;
    int number = 0;
    char line[4096];
    int ok = 1;
    while (fgets(line, sizeof line, file) != NULL) {
        ++number;
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        char copy[4096];
        strcpy(copy, line);
        char* words[64];
        int count = 0;
        for (char* word = strtok(copy, " "); word != NULL && count < 64; word = strtok(NULL, " ")) {
            words[count++] = word;
        }
        const char* command = words[0];
        plotcore_status status = PLOTCORE_OK;
        if (strcmp(command, "size") == 0) {
            status = plotcore_set_size(figure, atof(words[1]), atof(words[2]), atof(words[3]));
        }
        else if (strcmp(command, "line") == 0) {
            int64_t n = 0;
            int used = 0;
            double* values = generate(words + 1, count - 1, &n, &used);
            if (values == NULL) {
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else {
                status = plotcore_add_line(figure, values, n, rest(line, 1 + used), NULL);
                free(values);
            }
        }
        else if (strcmp(command, "points") == 0) {
            int64_t n = 0;
            int used = 0;
            double* xy = generate(words + 1, count - 1, &n, &used);
            if (xy == NULL || strcmp(words[1], "cloud") != 0) {
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else {
                status = plotcore_add_points(figure, xy, xy + n, n, rest(line, 1 + used), NULL);
            }
            free(xy);
        }
        else if (strcmp(command, "path") == 0) {
            int64_t n = 0;
            int used = 0;
            double* xy = generate(words + 1, count - 1, &n, &used);
            if (xy == NULL || strcmp(words[1], "cloud") != 0) {
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else {
                status = plotcore_add_path(figure, xy, xy + n, n, rest(line, 1 + used), NULL);
            }
            free(xy);
        }
        else if (strcmp(command, "bins") == 0) {
            int64_t n = 0;
            int used = 0;
            const double start = atof(words[1]);
            const double step = atof(words[2]);
            double* counts = generate(words + 3, count - 3, &n, &used);
            double* edges = malloc((size_t)(n + 1) * sizeof(double));
            for (int64_t k = 0; k <= n; ++k) {
                edges[k] = start + step * (double)k;
            }
            status = counts == NULL
                         ? PLOTCORE_ERROR_ARGUMENT
                         : plotcore_add_bins(figure, edges, counts, n, rest(line, 3 + used), NULL);
            free(edges);
            free(counts);
        }
        else if (strcmp(command, "band") == 0) {
            int64_t n = 0;
            int used = 0;
            const double spread = atof(words[1]);
            double* low = generate(words + 2, count - 2, &n, &used);
            double* high = malloc((size_t)(n > 0 ? n : 1) * sizeof(double));
            for (int64_t k = 0; low != NULL && k < n; ++k) {
                high[k] = low[k] + spread;
            }
            status = low == NULL
                         ? PLOTCORE_ERROR_ARGUMENT
                         : plotcore_add_band(figure, low, high, n, rest(line, 2 + used), NULL);
            free(high);
            free(low);
        }
        else if (strcmp(command, "envelope") == 0) {
            const int members = atoi(words[2]);
            int32_t lines[16];
            for (int k = 0; k < members && k < 16; ++k) {
                lines[k] = atoi(words[3 + k]);
            }
            status = members < 0 || members > 16
                         ? PLOTCORE_ERROR_ARGUMENT
                         : plotcore_add_envelope(figure, lines, members, rest(line, 3 + members),
                                                 atoi(words[1]), NULL);
        }
        else if (strcmp(command, "grid") == 0 || strcmp(command, "grid_set") == 0) {
            const int set = strcmp(command, "grid_set") == 0;
            const int at = set ? 2 : 1;
            double* xs = NULL;
            double* ys = NULL;
            double* values = NULL;
            int64_t nx = 0;
            int64_t ny = 0;
            if (!gridOf(words + at, count - at, &xs, &nx, &ys, &ny, &values)) {
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else if (set) {
                status = plotcore_set_grid(figure, atoi(words[1]), xs, nx, ys, ny, values);
            }
            else {
                status = plotcore_add_grid(figure, xs, nx, ys, ny, values, rest(line, 7), NULL);
            }
            free(xs);
            free(ys);
            free(values);
        }
        else if (strcmp(command, "grid_mask") == 0) {
            const int64_t n = atoll(words[2]);
            const int64_t step = atoll(words[3]);
            uint8_t* mask = malloc((size_t)(n > 0 ? n : 1));
            for (int64_t k = 0; k < n; ++k) {
                mask[k] = step > 0 && k % step == 0;
            }
            const plotcore_rgba colour = {atof(words[4]), atof(words[5]), atof(words[6]),
                                          atof(words[7])};
            status =
                plotcore_set_grid_mask(figure, atoi(words[1]), mask, n, colour, atoi(words[8]));
            free(mask);
        }
        else if (strcmp(command, "point_values") == 0) {
            int64_t n = 0;
            int used = 0;
            double* values = generate(words + 2, count - 2, &n, &used);
            status = values == NULL ? PLOTCORE_ERROR_ARGUMENT
                                    : plotcore_set_point_values(figure, atoi(words[1]), values, n);
            free(values);
        }
        else if (strcmp(command, "point_colours") == 0) {
            const int32_t target = atoi(words[1]);
            const int64_t n = plotcore_line_length(figure, target);
            uint32_t state = (uint32_t)strtoul(words[2], NULL, 10);
            uint8_t* rgba = malloc((size_t)(n > 0 ? 4 * n : 1));
            for (int64_t i = 0; i < 4 * n; ++i) {
                state = state * 1103515245u + 12345u;
                rgba[i] = (i % 4 == 3) ? 255 : (uint8_t)((state >> 16) & 0xffu);
            }
            status = plotcore_set_point_colours(figure, target, rgba, n);
            free(rgba);
        }
        else if (strcmp(command, "point_labels") == 0) {
            const int32_t target = atoi(words[1]);
            const int64_t n = count > 2 ? plotcore_line_length(figure, target) : 0;
            char** labels = malloc((size_t)(n > 0 ? n : 1) * sizeof(char*));
            for (int64_t i = 0; i < n; ++i) {
                labels[i] = malloc(strlen(words[2]) + 24);
                sprintf(labels[i], "%s%lld", words[2], (long long)i);
            }
            status = plotcore_set_point_labels(figure, target, (const char* const*)labels, n);
            for (int64_t i = 0; i < n; ++i) {
                free(labels[i]);
            }
            free(labels);
        }
        else if (strcmp(command, "select") == 0) {
            int64_t chosen[60];
            int k = 0;
            for (int i = 2; i < count && k < 60; ++i) {
                chosen[k++] = atoll(words[i]);
            }
            status = plotcore_set_selection(figure, atoi(words[1]), chosen, k);
        }
        else if (strcmp(command, "clear_selection") == 0) {
            status = plotcore_clear_selection(figure);
        }
        else if (strcmp(command, "click_point") == 0) {
            if (!markerAt(last, atoi(words[1]), atoll(words[2]), &pointerX, &pointerY)) {
                status = PLOTCORE_ERROR_RANGE;
            }
            else {
                const int32_t mods = modifiersOf(words[3]);
                status = plotcore_press(figure, pointerX, pointerY, PLOTCORE_BUTTON_LEFT, mods);
                if (status == PLOTCORE_OK) {
                    status =
                        plotcore_release(figure, pointerX, pointerY, PLOTCORE_BUTTON_LEFT, mods);
                }
            }
        }
        else if (strcmp(command, "points_in") == 0) {
            int64_t count = 0;
            status = plotcore_points_in(figure, atof(words[1]), atof(words[2]), atof(words[3]),
                                        atof(words[4]), NULL, NULL, 0, &count);
            int32_t* lines = (int32_t*)calloc((size_t)count + 1, sizeof(int32_t));
            int64_t* elements = (int64_t*)calloc((size_t)count + 1, sizeof(int64_t));
            if (status == PLOTCORE_OK) {
                status = plotcore_points_in(figure, atof(words[1]), atof(words[2]), atof(words[3]),
                                            atof(words[4]), lines, elements, count, NULL);
            }
            long long sum = 0;
            for (int64_t i = 0; i < count; ++i) {
                sum += (long long)lines[i] * 1000003LL + (long long)elements[i] * (i % 7 + 1);
            }
            put(out, "points_in %lld %lld\n", (long long)count, sum);
            free(lines);
            free(elements);
        }
        else if (strcmp(command, "pick") == 0) {
            plotcore_picked picked = {-1, -1, 0, 0};
            const int found =
                plotcore_point_at(figure, atof(words[1]), atof(words[2]), 12.0, 0, &picked);
            put(out, "pick %d %d %lld " G " " G "\n", found, picked.line, (long long)picked.element,
                picked.x, picked.y);
        }
        else if (strcmp(command, "remove") == 0) {
            status = plotcore_remove_line(figure, atoi(words[1]));
        }
        else if (strcmp(command, "reserve") == 0) {
            status = plotcore_reserve_line(figure, rest(line, 1), NULL);
        }
        else if (strcmp(command, "begin_reserved") == 0) {
            status = plotcore_begin_reserved_line(figure, atoi(words[1]), atoll(words[2]));
        }
        else if (strcmp(command, "append") == 0) {
            int64_t n = 0;
            int used = 0;
            double* values = generate(words + 4, count - 4, &n, &used);
            const int64_t from = atoll(words[2]);
            const int64_t to = atoll(words[3]);
            if (values == NULL || from < 0 || to > n || to < from) {
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else {
                status = plotcore_append_line(figure, atoi(words[1]), values + from, to - from);
            }
            free(values);
        }
        else if (strcmp(command, "finish") == 0) {
            status = plotcore_finish_line(figure, atoi(words[1]));
        }
        else if (strcmp(command, "clear") == 0) {
            status = plotcore_clear(figure);
        }
        else if (strcmp(command, "line_index") == 0) {
            status = plotcore_set_line_index_axis(figure, atoi(words[1]), atof(words[2]),
                                                  atof(words[3]));
        }
        else if (strcmp(command, "line_dashed") == 0) {
            /* line_dashed I COUNT FROM TO: elements FROM up to TO of COUNT. */
            const int64_t count = atoll(words[2]);
            uint8_t* flags = (uint8_t*)calloc((size_t)count + 1, 1);
            for (int64_t i = atoll(words[3]); i < atoll(words[4]) && i < count; ++i) {
                flags[i] = 1;
            }
            status =
                plotcore_set_line_dashed(figure, atoi(words[1]), count > 0 ? flags : NULL, count);
            free(flags);
        }
        else if (strcmp(command, "ticks") == 0) {
            /* ticks AXIS V:LABEL...; none puts the axis's own back. */
            double at[64];
            const char* said[64];
            int n = 0;
            for (int i = 2; i < count; ++i, ++n) {
                char* colon = strchr(words[i], ':');
                *colon = '\0';
                at[n] = atof(words[i]);
                said[n] = colon + 1;
            }
            status = plotcore_set_ticks(figure, atoi(words[1]), at, said, n);
        }
        else if (strcmp(command, "rule") == 0) {
            /* rule AXIS VALUE [LABEL]; references are numbered from 0 as added. */
            status = plotcore_add_rule(figure, atoi(words[1]), atof(words[2]), rest(line, 3), NULL);
        }
        else if (strcmp(command, "slope") == 0) {
            status = plotcore_add_slope(figure, atof(words[1]), atof(words[2]), atof(words[3]),
                                        rest(line, 4), NULL);
        }
        else if (strcmp(command, "box") == 0) {
            status = plotcore_add_box(figure, atof(words[1]), atof(words[2]), atof(words[3]),
                                      atof(words[4]), rest(line, 5), NULL);
        }
        else if (strcmp(command, "text") == 0) {
            status = plotcore_add_text(figure, atof(words[1]), atof(words[2]), rest(line, 3), NULL);
        }
        else if (strcmp(command, "point") == 0) {
            status =
                plotcore_add_point(figure, atof(words[1]), atof(words[2]), rest(line, 3), NULL);
        }
        else if (strcmp(command, "reference_bool") == 0) {
            status = plotcore_set_reference_bool(figure, atoi(words[1]), words[2], atoi(words[3]));
        }
        else if (strcmp(command, "reference_number") == 0) {
            status =
                plotcore_set_reference_number(figure, atoi(words[1]), words[2], atof(words[3]));
        }
        else if (strcmp(command, "reference_text") == 0) {
            status = plotcore_set_reference_text(figure, atoi(words[1]), words[2], rest(line, 3));
        }
        else if (strcmp(command, "reference_colour") == 0) {
            const plotcore_rgba c = {atof(words[3]), atof(words[4]), atof(words[5]),
                                     atof(words[6])};
            status = plotcore_set_reference_colour(figure, atoi(words[1]), words[2], c);
        }
        else if (strcmp(command, "remove_reference") == 0) {
            status = plotcore_remove_reference(figure, atoi(words[1]));
        }
        else if (strcmp(command, "clear_references") == 0) {
            status = plotcore_clear_references(figure);
        }
        else if (strcmp(command, "time") == 0 || strcmp(command, "line_time") == 0) {
            const int own = strcmp(command, "line_time") == 0;
            if (!own && strcmp(words[1], "none") == 0) {
                status = plotcore_set_time(figure, NULL, 0);
            }
            else {
                int64_t n = 0;
                int used = 0;
                double* values = generate(words + 1 + own, count - 1 - own, &n, &used);
                status = values == NULL ? PLOTCORE_ERROR_ARGUMENT
                         : own          ? plotcore_set_line_time(figure, atoi(words[1]), values, n)
                                        : plotcore_set_time(figure, values, n);
                free(values);
            }
        }
        else if (strcmp(command, "line_time_read") == 0) {
            int64_t n = 0;
            int used = 0;
            Generated* generated = malloc(sizeof(Generated));
            double* values = generate(words + 2, count - 2, &n, &used);
            if (generated == NULL || values == NULL) {
                free(generated);
                free(values);
                status = PLOTCORE_ERROR_ARGUMENT;
            }
            else {
                generated->values = values;
                generated->count = n;
                status = plotcore_set_line_time_reader(figure, atoi(words[1]), n, readGenerated,
                                                       generated, freeGenerated);
                if (status != PLOTCORE_OK && status != PLOTCORE_ERROR_INTERNAL) {
                    freeGenerated(generated);
                }
            }
        }
        else if (strcmp(command, "budget") == 0) {
            status = plotcore_set_budget_bytes(figure, atoll(words[1]));
        }
        else if (strcmp(command, "set_bool") == 0) {
            status = plotcore_set_bool(figure, words[1], atoi(words[2]));
        }
        else if (strcmp(command, "style") == 0) {
            status = plotcore_set_style(figure, words[1], atof(words[2]));
        }
        else if (strcmp(command, "set_number") == 0) {
            status = plotcore_set_number(figure, words[1], atof(words[2]));
        }
        else if (strcmp(command, "set_text") == 0) {
            status = plotcore_set_text(figure, words[1], rest(line, 2));
        }
        else if (strcmp(command, "set_colour") == 0) {
            const plotcore_rgba c = {atof(words[2]), atof(words[3]), atof(words[4]),
                                     atof(words[5])};
            status = plotcore_set_colour(figure, words[1], c);
        }
        else if (strcmp(command, "line_bool") == 0) {
            status = plotcore_set_line_bool(figure, atoi(words[1]), words[2], atoi(words[3]));
        }
        else if (strcmp(command, "line_number") == 0) {
            status = plotcore_set_line_number(figure, atoi(words[1]), words[2], atof(words[3]));
        }
        else if (strcmp(command, "line_text") == 0) {
            status = plotcore_set_line_text(figure, atoi(words[1]), words[2], rest(line, 3));
        }
        else if (strcmp(command, "line_colour") == 0) {
            const plotcore_rgba c = {atof(words[2]), atof(words[3]), atof(words[4]),
                                     atof(words[5])};
            status = plotcore_set_line_colour(figure, atoi(words[1]), c);
        }
        else if (strcmp(command, "wheel") == 0) {
            pointerX = atof(words[1]);
            pointerY = atof(words[2]);
            status =
                plotcore_wheel(figure, pointerX, pointerY, atof(words[3]), modifiersOf(words[4]));
        }
        else if (strcmp(command, "press") == 0) {
            pointerX = atof(words[1]);
            pointerY = atof(words[2]);
            status = plotcore_press(figure, pointerX, pointerY, buttonOf(words[3]),
                                    modifiersOf(words[4]));
        }
        else if (strcmp(command, "move") == 0) {
            pointerX = atof(words[1]);
            pointerY = atof(words[2]);
            status = plotcore_move(figure, pointerX, pointerY, modifiersOf(words[3]));
        }
        else if (strcmp(command, "release") == 0) {
            pointerX = atof(words[1]);
            pointerY = atof(words[2]);
            status = plotcore_release(figure, pointerX, pointerY, buttonOf(words[3]),
                                      modifiersOf(words[4]));
        }
        else if (strcmp(command, "double") == 0) {
            status =
                plotcore_double_click(figure, atof(words[1]), atof(words[2]), buttonOf(words[3]));
        }
        else if (strcmp(command, "hover") == 0) {
            pointerX = atof(words[1]);
            pointerY = atof(words[2]);
            status = plotcore_hover(figure, pointerX, pointerY);
        }
        else if (strcmp(command, "leave") == 0) {
            status = plotcore_leave(figure);
        }
        else if (strcmp(command, "reset") == 0) {
            status = plotcore_reset_view(figure);
        }
        else if (strcmp(command, "view") == 0) {
            status = plotcore_set_view(figure, atof(words[1]), atof(words[2]), atof(words[3]),
                                       atof(words[4]));
        }
        else if (strcmp(command, "x_view") == 0) {
            status = plotcore_set_x_view(figure, atof(words[1]), atof(words[2]));
        }
        else if (strcmp(command, "data_at") == 0 || strcmp(command, "pixel_at") == 0) {
            double first = 0;
            double second = 0;
            const int found = command[0] == 'd'
                                  ? plotcore_data_at(figure, atof(words[1]), atof(words[2]),
                                                     atoi(words[3]), &first, &second)
                                  : plotcore_pixel_at(figure, atof(words[1]), atof(words[2]),
                                                      atoi(words[3]), &first, &second);
            put(out, "%s %d " G " " G "\n", command, found, first, second);
        }
        else if (strcmp(command, "takes_wheel") == 0) {
            put(out, "takes_wheel %d\n", plotcore_takes_wheel(figure, modifiersOf(words[1])));
        }
        else if (strcmp(command, "zoom") == 0) {
            double zoomX = 0;
            double zoomY = 0;
            status = plotcore_zoom(figure, &zoomX, &zoomY);
            put(out, "zoom " G " " G "\n", zoomX, zoomY);
        }
        else if (strcmp(command, "press_line") == 0 || strcmp(command, "wheel_line") == 0 ||
                 strcmp(command, "click_line") == 0) {
            if (!sampleAt(last, atoi(words[1]), atoll(words[2]), &pointerX, &pointerY)) {
                status = PLOTCORE_ERROR_RANGE;
            }
            else if (command[0] == 'p') {
                status = plotcore_press(figure, pointerX, pointerY, PLOTCORE_BUTTON_LEFT,
                                        modifiersOf(words[3]));
            }
            else if (command[0] == 'w') {
                status = plotcore_wheel(figure, pointerX, pointerY, atof(words[3]),
                                        modifiersOf(words[4]));
            }
            else {
                const int32_t mods = modifiersOf(words[3]);
                status = plotcore_press(figure, pointerX, pointerY, PLOTCORE_BUTTON_LEFT, mods);
                if (status == PLOTCORE_OK) {
                    status =
                        plotcore_release(figure, pointerX, pointerY, PLOTCORE_BUTTON_LEFT, mods);
                }
            }
        }
        else if (strcmp(command, "move_by") == 0) {
            pointerX += atof(words[1]);
            pointerY += atof(words[2]);
            status = plotcore_move(figure, pointerX, pointerY, modifiersOf(words[3]));
        }
        else if (strcmp(command, "release_here") == 0) {
            status = plotcore_release(figure, pointerX, pointerY, buttonOf(words[1]),
                                      modifiersOf(words[2]));
        }
        else if (strcmp(command, "state") == 0 || strcmp(command, "view_state") == 0) {
            plotcore_status (*const written)(const plotcore_figure*, char*, int64_t, int64_t*) =
                command[0] == 's' ? plotcore_state : plotcore_state_without_lines;
            int64_t length = 0;
            status = written(figure, NULL, 0, &length);
            free(kept);
            kept = malloc((size_t)length + 1);
            if (status == PLOTCORE_OK) {
                status = written(figure, kept, length + 1, NULL);
            }
            put(out, "%s |%s\n", command, kept);
        }
        else if (strcmp(command, "restore") == 0) {
            status = kept != NULL ? plotcore_restore(figure, kept) : PLOTCORE_ERROR_STATE;
        }
        else if (strcmp(command, "svg") == 0) {
            status = svgCounts(out, figure);
        }
        else if (strcmp(command, "scene") == 0) {
            plotcore_scene_free(last);
            last = plotcore_scene_new(figure);
            if (last == NULL) {
                status = PLOTCORE_ERROR_INTERNAL;
            }
            else {
                digest(out, figure, last, scenes++);
            }
        }
        else {
            fprintf(stderr, "%s:%d: no command %s\n", path, number, command);
            ok = 0;
            continue;
        }
        if (status != PLOTCORE_OK) {
            fprintf(stderr, "%s:%d: %s: status %d: %s\n", path, number, line, (int)status,
                    plotcore_last_error());
            ok = 0;
        }
    }
    fclose(file);
    free(kept);
    plotcore_scene_free(last);
    plotcore_figure_free(figure);
    return ok;
}

/* Token by token: numbers within a relative 1e-9, the rest of a line after
 * its first '|' exactly. */
static int sameNumbers(const char* a, const char* b)
{
    char* endA = NULL;
    char* endB = NULL;
    const double x = strtod(a, &endA);
    const double y = strtod(b, &endB);
    if (endA == a || endB == b || *endA != '\0' || *endB != '\0') {
        return strcmp(a, b) == 0;
    }
    if (isnan(x) || isnan(y)) {
        return isnan(x) && isnan(y);
    }
    const double scale = fmax(1.0, fmax(fabs(x), fabs(y)));
    return fabs(x - y) <= 1e-9 * scale;
}

static int sameLine(const char* a, const char* b)
{
    const char* barA = strchr(a, '|');
    const char* barB = strchr(b, '|');
    if ((barA == NULL) != (barB == NULL)) {
        return 0;
    }
    if (barA != NULL && strcmp(barA, barB) != 0) {
        return 0;
    }
    char headA[4096];
    char headB[4096];
    const size_t lengthA = barA != NULL ? (size_t)(barA - a) : strlen(a);
    const size_t lengthB = barB != NULL ? (size_t)(barB - b) : strlen(b);
    if (lengthA >= sizeof headA || lengthB >= sizeof headB) {
        return strcmp(a, b) == 0;
    }
    memcpy(headA, a, lengthA);
    headA[lengthA] = '\0';
    memcpy(headB, b, lengthB);
    headB[lengthB] = '\0';
    char* saveA = NULL;
    char* saveB = NULL;
    char* wordA = strtok_r(headA, " ", &saveA);
    char* wordB = strtok_r(headB, " ", &saveB);
    while (wordA != NULL && wordB != NULL) {
        if (!sameNumbers(wordA, wordB)) {
            return 0;
        }
        wordA = strtok_r(NULL, " ", &saveA);
        wordB = strtok_r(NULL, " ", &saveB);
    }
    return wordA == NULL && wordB == NULL;
}

static char* readAll(const char* path)
{
    FILE* file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char* text = malloc((size_t)size + 1);
    const size_t read = fread(text, 1, (size_t)size, file);
    text[read] = '\0';
    fclose(file);
    return text;
}

static int compareDigests(char* expected, char* actual)
{
    char* saveE = NULL;
    char* saveA = NULL;
    char* e = strtok_r(expected, "\n", &saveE);
    char* a = strtok_r(actual, "\n", &saveA);
    int line = 1;
    while (e != NULL && a != NULL) {
        size_t n = strlen(e);
        if (n > 0 && e[n - 1] == '\r') {
            e[n - 1] = '\0';
        }
        if (!sameLine(e, a)) {
            fprintf(stderr, "golden line %d differs\n  expected: %s\n  actual:   %s\n", line, e, a);
            return 0;
        }
        e = strtok_r(NULL, "\n", &saveE);
        a = strtok_r(NULL, "\n", &saveA);
        ++line;
    }
    if (e != NULL || a != NULL) {
        fprintf(stderr, "golden digest is %s than expected at line %d\n",
                e != NULL ? "shorter" : "longer", line);
        return 0;
    }
    return 1;
}

/* --- lines before their length, and as they arrive ------------------------- */

static void arriving(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    CHECK(plotcore_set_size(figure, 600, 300, 1) == PLOTCORE_OK);
    double values[1000];
    for (int i = 0; i < 1000; ++i) {
        values[i] = (double)(i % 37);
    }
    /* A reserved line holds its number while the one after it arrives. */
    int32_t first = -1;
    int32_t second = -1;
    CHECK(plotcore_reserve_line(figure, "first", &first) == PLOTCORE_OK && first == 0);
    CHECK(plotcore_add_line(figure, values, 1000, "second", &second) == PLOTCORE_OK && second == 1);
    CHECK(plotcore_line_ready(figure, first) == 0);
    CHECK(plotcore_append_line(figure, first, values, 10) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_finish_line(figure, first) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_begin_reserved_line(figure, second, 10) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_begin_reserved_line(figure, first, -1) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_begin_reserved_line(figure, first, 1000) == PLOTCORE_OK);
    CHECK(plotcore_begin_reserved_line(figure, first, 1000) == PLOTCORE_ERROR_STATE);

    /* Drawn as it arrives once asked to be, and finished as any line is. */
    CHECK(plotcore_append_line(figure, first, values, 400) == PLOTCORE_OK);
    CHECK(plotcore_line_ready(figure, first) == 0);
    int32_t on = -1;
    CHECK(plotcore_get_bool(figure, "drawArriving", &on) == PLOTCORE_OK && on == 0);
    CHECK(plotcore_set_bool(figure, "drawArriving", 1) == PLOTCORE_OK);
    CHECK(plotcore_get_bool(figure, "drawArriving", &on) == PLOTCORE_OK && on == 1);
    CHECK(plotcore_line_ready(figure, first) == 1);
    plotcore_scene* scene = plotcore_scene_new(figure);
    CHECK(scene != NULL && plotcore_scene_line_count(scene) == 2);
    plotcore_scene_free(scene);
    CHECK(plotcore_append_line(figure, first, values + 400, 600) == PLOTCORE_OK);
    CHECK(plotcore_finish_line(figure, first) == PLOTCORE_OK);
    CHECK(plotcore_finish_line(figure, first) == PLOTCORE_ERROR_STATE);
    CHECK(plotcore_append_line(figure, first, values, 1) == PLOTCORE_ERROR_STATE);
    plotcore_figure_free(figure);
}

/* --- a scene not made again ---------------------------------------------------- */

static void generations(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    CHECK(plotcore_set_size(figure, 600, 300, 1) == PLOTCORE_OK);
    double values[5000];
    for (int i = 0; i < 5000; ++i) {
        values[i] = (double)(i % 97);
    }
    CHECK(plotcore_add_line(figure, values, 5000, "a", NULL) == PLOTCORE_OK);
    plotcore_scene_request request = {0};
    request.forms = PLOTCORE_FORM_ALL;
    plotcore_scene* scene = plotcore_scene_request_new(figure, &request);
    CHECK(scene != NULL && plotcore_scene_lines_left_out(scene) == 0);
    CHECK(plotcore_scene_line_count(scene) == 1);
    const uint64_t lines = plotcore_scene_lines_generation(scene);
    CHECK(lines != 0 && lines == plotcore_lines_generation(figure));
    plotcore_scene_free(scene);

    /* Nothing changed: the same generation, and a scene without its lines. */
    const uint64_t all = plotcore_generation(figure);
    CHECK(plotcore_set_size(figure, 600, 300, 1) == PLOTCORE_OK);
    CHECK(plotcore_generation(figure) == all);
    request.lines_held = lines;
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(scene != NULL && plotcore_scene_lines_left_out(scene) == 1);
    CHECK(plotcore_scene_line_count(scene) == 0);
    CHECK(plotcore_lines_drawn(figure) == 1);
    plotcore_scene_free(scene);

    /* The pointer moves the scene, not its lines; a setting moves both. */
    CHECK(plotcore_hover(figure, 300, 150) == PLOTCORE_OK);
    CHECK(plotcore_generation(figure) != all);
    CHECK(plotcore_lines_generation(figure) == lines);
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(scene != NULL && plotcore_scene_lines_left_out(scene) == 1);
    plotcore_scene_free(scene);
    CHECK(plotcore_set_bool(figure, "markers", 0) == PLOTCORE_OK);
    CHECK(plotcore_lines_generation(figure) != lines);
    scene = plotcore_scene_request_new(figure, &request);
    CHECK(scene != NULL && plotcore_scene_lines_left_out(scene) == 0);
    CHECK(plotcore_scene_line_count(scene) == 1);
    CHECK(plotcore_lines_drawn(figure) == 2);
    plotcore_scene_free(scene);
    plotcore_figure_free(figure);
}

/* --- a time base read ------------------------------------------------------------- */

enum
{
    kTimeCount = 400000
};
static double timeData[kTimeCount];
static int timeReads = 0;

static int readTime(void* context, int64_t first, int64_t count, double* out)
{
    (void)context;
    ++timeReads;
    if (first < 0 || first + count > kTimeCount) {
        return 0;
    }
    memcpy(out, timeData + first, (size_t)count * sizeof(double));
    return 1;
}

static int readNothing(void* context, int64_t first, int64_t count, double* out)
{
    (void)context;
    (void)first;
    (void)count;
    (void)out;
    return 0;
}

/* The run values of a figure's one line, all of them, in `out`. */
static int64_t runValues(plotcore_figure* figure, double* out, int64_t capacity)
{
    plotcore_scene* scene = plotcore_scene_new(figure);
    plotcore_line_info info;
    int64_t taken = 0;
    if (scene != NULL && plotcore_scene_line(scene, 0, &info) == PLOTCORE_OK) {
        for (int64_t run = 0; run < info.run_count; ++run) {
            const int64_t length = plotcore_scene_line_run_length(scene, 0, run);
            const double* values = plotcore_scene_line_run_values(scene, 0, run);
            for (int64_t k = 0; k < 2 * length && taken < capacity; ++k) {
                out[taken++] = values[k];
            }
        }
    }
    plotcore_scene_free(scene);
    return taken;
}

static void timeRead(void)
{
    /* A time base of steps of their own, so that it is no stretch, under a
     * budget too small to hold it whole: held at a stride. */
    unsigned state = 3;
    double at = 2.0;
    double* values = malloc(kTimeCount * sizeof(double));
    CHECK(values != NULL);
    for (int i = 0; i < kTimeCount; ++i) {
        timeData[i] = at;
        state = state * 1103515245U + 12345U;
        at += 1e-3 * (1.0 + (double)((state >> 16) & 0xffU) / 256.0);
        values[i] = (double)(i % 211);
    }
    plotcore_figure* figures[2] = {plotcore_figure_new(), plotcore_figure_new()};
    for (int f = 0; f < 2; ++f) {
        CHECK(plotcore_set_size(figures[f], 800, 400, 1) == PLOTCORE_OK);
        CHECK(plotcore_set_budget_bytes(figures[f], 1 << 20) == PLOTCORE_OK);
        CHECK(plotcore_add_line(figures[f], values, kTimeCount, "a", NULL) == PLOTCORE_OK);
    }
    CHECK(plotcore_set_line_time(figures[0], 0, timeData, kTimeCount) == PLOTCORE_OK);
    timeReads = 0;
    released = 0;
    CHECK(plotcore_set_line_time_reader(figures[1], 0, kTimeCount, readTime, NULL,
                                        releaseContext) == PLOTCORE_OK);
    CHECK(timeReads == 1); /* once, whole: it is one piece */
    CHECK(released == 0);

    /* Fitted to every element, and drawn as the whole one is in a narrow view. */
    double x0 = 0;
    double x1 = 0;
    plotcore_scene_free(plotcore_scene_new(figures[1]));
    CHECK(plotcore_view(figures[1], &x0, &x1, NULL, NULL) == PLOTCORE_OK);
    CHECK(x0 <= timeData[0] && x1 >= timeData[kTimeCount - 1]);
    enum
    {
        kCapacity = 1 << 16
    };
    double* a = malloc(kCapacity * sizeof(double));
    double* b = malloc(kCapacity * sizeof(double));
    CHECK(a != NULL && b != NULL);
    for (int f = 0; f < 2; ++f) {
        CHECK(plotcore_set_x_view(figures[f], timeData[300000], timeData[303000]) == PLOTCORE_OK);
    }
    const int64_t takenA = runValues(figures[0], a, kCapacity);
    const int64_t takenB = runValues(figures[1], b, kCapacity);
    CHECK(takenA > 200 && takenA == takenB);
    CHECK(memcmp(a, b, (size_t)takenA * sizeof(double)) == 0);
    CHECK(timeReads > 1);
    free(a);
    free(b);

    /* Let go once, when the time is set again; a reader that fails leaves the
     * line as it was, and is let go. */
    CHECK(plotcore_set_line_time(figures[1], 0, NULL, 0) == PLOTCORE_OK);
    CHECK(released == 1);
    CHECK(plotcore_set_line_time_reader(figures[1], 0, kTimeCount, readNothing, NULL,
                                        releaseContext) == PLOTCORE_ERROR_INTERNAL);
    CHECK(released == 2);
    CHECK(plotcore_set_line_time_reader(figures[1], 0, -1, readTime, NULL, releaseContext) ==
          PLOTCORE_ERROR_ARGUMENT);
    CHECK(released == 2);
    for (int f = 0; f < 2; ++f) {
        plotcore_figure_free(figures[f]);
    }
    free(values);
}

/* --- an envelope ------------------------------------------------------------------- */

static void envelope(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL && plotcore_set_size(figure, 800, 400, 1) == PLOTCORE_OK);
    double a[300];
    double b[200];
    for (int i = 0; i < 300; ++i) {
        a[i] = (double)(i % 17);
        b[i % 200] = (double)(i % 23) - 5.0;
    }
    CHECK(plotcore_add_line(figure, a, 300, "a", NULL) == PLOTCORE_OK);
    CHECK(plotcore_add_line(figure, b, 200, "b", NULL) == PLOTCORE_OK);
    CHECK(plotcore_set_line_index_axis(figure, 1, 50.0, 0.5) == PLOTCORE_OK);
    const int32_t members[2] = {0, 1};
    int32_t line = -1;
    CHECK(plotcore_add_envelope(figure, members, 2, "spread", 1, &line) == PLOTCORE_OK);
    CHECK(line == 2 && plotcore_line_kind(figure, line) == PLOTCORE_BAND);
    plotcore_scene_request request = {0};
    request.forms = PLOTCORE_FORM_ALL;
    plotcore_scene* scene = plotcore_scene_request_new(figure, &request);
    plotcore_line_info info;
    CHECK(scene != NULL && plotcore_scene_line(scene, 2, &info) == PLOTCORE_OK);
    CHECK(info.kind == PLOTCORE_BAND && info.area_points > 0 && info.ring_count > 0);
    CHECK(info.run_count == 1); /* its mean */
    plotcore_scene_free(scene);
    int64_t count = 0;
    int32_t found[4] = {-1, -1, -1, -1};
    CHECK(plotcore_envelope_lines(figure, line, NULL, 0, &count) == PLOTCORE_OK && count == 2);
    CHECK(plotcore_envelope_lines(figure, line, found, 4, NULL) == PLOTCORE_OK);
    CHECK(found[0] == 0 && found[1] == 1 && found[2] == -1);
    CHECK(plotcore_envelope_lines(figure, 0, NULL, 0, &count) == PLOTCORE_OK && count == 0);

    /* Of lines only, and of lines there are. */
    const double xs[2] = {1.0, 2.0};
    CHECK(plotcore_add_points(figure, xs, xs, 2, NULL, NULL) == PLOTCORE_OK);
    const int32_t withPoints[2] = {0, 3};
    CHECK(plotcore_add_envelope(figure, withPoints, 2, NULL, 0, NULL) == PLOTCORE_ERROR_STATE);
    const int32_t missing[1] = {9};
    CHECK(plotcore_add_envelope(figure, missing, 1, NULL, 0, NULL) == PLOTCORE_ERROR_RANGE);
    CHECK(plotcore_add_envelope(figure, NULL, 1, NULL, 0, NULL) == PLOTCORE_ERROR_ARGUMENT);
    CHECK(plotcore_set_line_time(figure, line, a, 300) == PLOTCORE_ERROR_INTERNAL);
    plotcore_figure_free(figure);
}

/* --- what nobody meant to ask for ------------------------------------------------ */

static plotcore_figure* asking = NULL;
static int refusals = 0;

/* A host's reader that changes the figure it is read for: clears it, draws it,
 * and lets it go. Each took the line from under the fold that asked. */
static int readAndChange(void* context, int64_t first, int64_t count, double* out)
{
    refusals += plotcore_clear(asking) == PLOTCORE_ERROR_STATE;
    refusals += plotcore_remove_line(asking, 0) == PLOTCORE_ERROR_STATE;
    refusals += plotcore_scene_new(asking) == NULL;
    refusals += plotcore_line_at(asking, 300, 200, 10) == -1;
    plotcore_figure_free(asking);
    /* What only looks may. */
    CHECK(plotcore_line_count(asking) == 1);
    CHECK(plotcore_line_length(asking, 0) == 400000);
    return readRamp(context, first, count, out);
}

static double measureAndChange(void* context, const char* text, int32_t role)
{
    refusals += plotcore_clear(asking) == PLOTCORE_ERROR_STATE;
    return measureWidth(context, text, role);
}

static void robust(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    asking = figure;
    CHECK(plotcore_set_size(figure, 600, 300, 1) == PLOTCORE_OK);

    /* A length no machine holds is an error, and leaves no line behind. */
    int32_t line = -1;
    CHECK(plotcore_begin_line(figure, INT64_MAX, "line", &line) != PLOTCORE_OK);
    CHECK(plotcore_begin_points(figure, INT64_MAX / 8, "points", &line) != PLOTCORE_OK);
    CHECK(plotcore_line_count(figure) == 0);

    double* values = malloc(400000 * sizeof *values);
    for (int i = 0; i < 400000; ++i) {
        values[i] = i;
    }
    CHECK(plotcore_set_budget_bytes(figure, 200000) == PLOTCORE_OK);
    CHECK(plotcore_add_line(figure, values, 400000, "ramp", &line) == PLOTCORE_OK);
    free(values);
    CHECK(plotcore_line_base_bucket(figure, 0) > 1);
    CHECK(plotcore_set_line_reader(figure, 0, readAndChange, NULL, releaseContext) == PLOTCORE_OK);
    CHECK(plotcore_set_text_measure(figure, measureAndChange, measureHeight, NULL) == PLOTCORE_OK);
    CHECK(plotcore_set_view(figure, 1000, 1100, 1000, 1100) == PLOTCORE_OK);
    const int before = reads;
    plotcore_scene* scene = plotcore_scene_new(figure);
    CHECK(scene != NULL);
    CHECK(reads > before);
    CHECK(refusals >= 5);
    CHECK(plotcore_scene_line_count(scene) == 1);
    plotcore_scene_free(scene);
    /* Asked by nobody, it is the host's to change again. */
    CHECK(plotcore_set_text_measure(figure, NULL, NULL, NULL) == PLOTCORE_OK);

    /* A whole number past every whole number, and a colour of no colour. */
    static const double odd[] = {1e300, -1e300, 4294967296.0, 1e-300};
    static const char* const numbers[] = {"highlighted", "gridStepX", "xLogBase", "legendX",
                                          "colours.from"};
    for (size_t i = 0; i < sizeof odd / sizeof *odd; ++i) {
        for (size_t k = 0; k < sizeof numbers / sizeof *numbers; ++k) {
            (void)plotcore_set_number(figure, numbers[k], odd[i]);
        }
        const plotcore_rgba ink = {odd[i], -odd[i], NAN, INFINITY};
        CHECK(plotcore_set_line_colour(figure, 0, ink) == PLOTCORE_OK);
        int32_t has = 0;
        plotcore_rgba held = {-1, -1, -1, -1};
        CHECK(plotcore_get_line_colour(figure, 0, &has, &held) == PLOTCORE_OK && has == 1);
        CHECK(held.red >= 0 && held.red <= 1 && held.green >= 0 && held.green <= 1);
        CHECK(held.blue == 0 && held.alpha == 1);
        scene = plotcore_scene_new(figure);
        CHECK(scene != NULL);
        plotcore_scene_free(scene);
    }
    CHECK(plotcore_set_size(figure, NAN, 300, 1) == PLOTCORE_ERROR_ARGUMENT);

    released = 0;
    plotcore_figure_free(figure);
    CHECK(released == 1);
    asking = NULL;
}

/* --- a scene as a file ----------------------------------------------------------- */

static void svgFile(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    CHECK(plotcore_set_size(figure, 600, 300, 1) == PLOTCORE_OK);
    double values[500];
    for (int i = 0; i < 500; ++i) {
        values[i] = (double)(i % 50);
    }
    CHECK(plotcore_add_line(figure, values, 500, "saw & <tooth>", NULL) == PLOTCORE_OK);
    CHECK(plotcore_set_text(figure, "title", "A file") == PLOTCORE_OK);
    plotcore_scene* scene = plotcore_scene_new(figure);
    CHECK(scene != NULL);
    int64_t length = 0;
    CHECK(plotcore_scene_svg(scene, NULL, NULL, 0, &length) == PLOTCORE_OK && length > 1000);
    char* svg = (char*)malloc((size_t)length + 1);
    CHECK(plotcore_scene_svg(scene, NULL, svg, length + 1, NULL) == PLOTCORE_OK);
    CHECK(strncmp(svg, "<?xml", 5) == 0 && strstr(svg, "</svg>\n") == svg + length - 7);
    CHECK(strstr(svg, "<polyline") != NULL);
    CHECK(strstr(svg, ">saw &amp; &lt;tooth&gt;</text>") != NULL);
    CHECK(strstr(svg, ">A file</text>") != NULL);
    CHECK(strstr(svg, "font-family=\"sans-serif\"") != NULL);
    free(svg);
    /* Another family is a file written again. */
    CHECK(plotcore_scene_svg(scene, "monospace", NULL, 0, &length) == PLOTCORE_OK);
    svg = (char*)malloc((size_t)length + 1);
    CHECK(plotcore_scene_svg(scene, "monospace", svg, length + 1, NULL) == PLOTCORE_OK);
    CHECK(strstr(svg, "font-family=\"monospace\"") != NULL);
    CHECK(strstr(svg, "font-family=\"sans-serif\"") == NULL);
    free(svg);
    CHECK(plotcore_scene_svg(NULL, NULL, NULL, 0, &length) == PLOTCORE_ERROR_ARGUMENT);
    plotcore_scene_free(scene);
    plotcore_figure_free(figure);
}

static void yAxes(void)
{
    plotcore_figure* figure = plotcore_figure_new();
    CHECK(figure != NULL);
    CHECK(plotcore_set_size(figure, 640, 400, 1) == PLOTCORE_OK);
    double a[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    double b[8] = {10, 11, 12, 13, 14, 15, 16, 17};
    int32_t first = -1;
    CHECK(plotcore_add_line(figure, a, 8, "a", &first) == PLOTCORE_OK);
    plotcore_scene* scene = plotcore_scene_new(figure);
    CHECK(scene != NULL);
    CHECK(plotcore_scene_y_axis_count(scene) == 1);
    plotcore_y_axis axis;
    CHECK(plotcore_scene_y_axis(scene, 0, &axis) == PLOTCORE_OK);
    CHECK(axis.line == -1 && axis.box.width > 0 && axis.box.height > 0);
    const plotcore_rect area = plotcore_scene_area(scene);
    CHECK(axis.box.x + axis.box.width <= area.x + 0.5);
    plotcore_scene_free(scene);

    int32_t second = -1;
    CHECK(plotcore_add_line(figure, b, 8, "b", &second) == PLOTCORE_OK);
    CHECK(plotcore_set_line_bool(figure, first, "ownAxis", 1) == PLOTCORE_OK);
    CHECK(plotcore_set_line_bool(figure, second, "ownAxis", 1) == PLOTCORE_OK);
    scene = plotcore_scene_new(figure);
    CHECK(scene != NULL);
    CHECK(plotcore_scene_y_axis_count(scene) == 2);
    plotcore_y_axis left;
    plotcore_y_axis inner;
    CHECK(plotcore_scene_y_axis(scene, 0, &left) == PLOTCORE_OK);
    CHECK(plotcore_scene_y_axis(scene, 1, &inner) == PLOTCORE_OK);
    CHECK(left.line >= 0 && inner.line >= 0 && left.line != inner.line);
    CHECK(left.box.x + left.box.width <= inner.box.x + 0.5);
    CHECK(inner.box.x + inner.box.width <= plotcore_scene_area(scene).x + 0.5);
    CHECK(plotcore_scene_y_axis(scene, 2, &axis) == PLOTCORE_ERROR_RANGE);
    plotcore_scene_free(scene);
    plotcore_figure_free(figure);
}

int main(int argc, char** argv)
{
    contract();
    arriving();
    generations();
    timeRead();
    envelope();
    svgFile();
    yAxes();
    robust();
    if (argc >= 3) {
        Out out = {NULL, 0, 0};
        put(&out, "%s", "");
        if (!runScript(argv[1], &out)) {
            ++failures;
        }
        if (argc >= 4 && strcmp(argv[3], "--write") == 0) {
            FILE* file = fopen(argv[2], "wb");
            if (file == NULL) {
                fprintf(stderr, "cannot write %s\n", argv[2]);
                return 1;
            }
            fwrite(out.text, 1, out.size, file);
            fclose(file);
            printf("wrote %s\n", argv[2]);
        }
        else {
            char* expected = readAll(argv[2]);
            if (expected == NULL) {
                fprintf(stderr, "cannot read %s\n", argv[2]);
                ++failures;
            }
            else if (!compareDigests(expected, out.text)) {
                ++failures;
            }
            free(expected);
        }
        free(out.text);
    }
    if (failures > 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
