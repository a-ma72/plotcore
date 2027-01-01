/* SPDX-FileCopyrightText: 2026 Jonas Sattler
 * SPDX-FileCopyrightText: 2026 Andreas Martin
 * SPDX-License-Identifier: BSD-3-Clause */

#ifndef PLOTCORE_H
#define PLOTCORE_H

/* plotcore as C: what the Python and Rust libraries are built on.
 *
 * One plot is a plotcore_figure. A host copies its lines in, hands over the
 * pane's size and how to measure text, forwards the pointer and the wheel, and
 * asks for a plotcore_scene, which it paints: strokes, rules and text in pane
 * pixels with y down. Every decision between those is plotcore::Figure's, so
 * this header adds none -- it is that class with the C++ taken out.
 *
 * Three rules hold the interface up, each of them about a boundary between
 * two languages:
 *
 * - **Nothing is borrowed across it.** Values, times and names are copied in
 *   when they are handed over, and a scene is a snapshot the caller owns and
 *   frees: no pointer either side keeps can be freed by the other. The one
 *   exception is the strings and arrays a scene hands back, which live as
 *   long as that scene does and say so.
 * - **Settings are named, not laid out.** plotcore_set_bool("xLog", 1) rather
 *   than a struct, so a setting added later is a new name and not a new ABI,
 *   and the names are the keys a saved view writes (plotcore_state).
 * - **A failure is a status, not an exception.** Every call that can fail
 *   returns one, and plotcore_last_error() says why, on the calling thread.
 *
 * A line may also be a scatter: points copied in as an x and a y each, drawn
 * as dots. It is numbered with the lines and set by the same names, and a scene
 * hands it over as markers or, when it is dense, as an image of the pane.
 *
 * A figure is not thread-safe: one thread at a time, as with any widget. Nor is
 * it re-entered: while it calls the host -- a reader, a text measure -- the host
 * may ask it anything that only looks and change nothing. A call that would
 * change it, and a scene is one, is PLOTCORE_ERROR_STATE, and
 * plotcore_figure_free leaves the figure alone, to be called again afterwards. */

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(PLOTCORE_C_BUILDING)
#define PLOTCORE_API __declspec(dllexport)
#else
#define PLOTCORE_API __declspec(dllimport)
#endif
#elif defined(PLOTCORE_C_BUILDING)
#define PLOTCORE_API __attribute__((visibility("default")))
#else
#define PLOTCORE_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped whenever a declaration below changes meaning or layout. A binding
 * compares it with plotcore_abi_version() before it calls anything else. */
#define PLOTCORE_ABI_VERSION 7

typedef enum plotcore_status
{
    PLOTCORE_OK = 0,
    /* A null figure, a null pointer where data was promised, a name that is
     * not a setting, a value the setting cannot take. */
    PLOTCORE_ERROR_ARGUMENT = 1,
    /* A line that does not exist. */
    PLOTCORE_ERROR_RANGE = 2,
    /* A call out of order: appending to a finished line, say. */
    PLOTCORE_ERROR_STATE = 3,
    /* Out of memory, or anything else plotcore threw. */
    PLOTCORE_ERROR_INTERNAL = 4
} plotcore_status;

typedef enum plotcore_button
{
    PLOTCORE_BUTTON_LEFT = 0,
    PLOTCORE_BUTTON_MIDDLE = 1,
    PLOTCORE_BUTTON_RIGHT = 2
} plotcore_button;

/* Modifier keys, or-ed together. */
enum
{
    PLOTCORE_SHIFT = 1,
    PLOTCORE_CONTROL = 2,
    PLOTCORE_ALT = 4
};

/* The faces text is set in; a host maps each to a font. */
typedef enum plotcore_text_role
{
    PLOTCORE_TEXT_TICK = 0,
    PLOTCORE_TEXT_TICK_MINOR = 1,
    PLOTCORE_TEXT_TITLE = 2,
    PLOTCORE_TEXT_AXIS_NAME = 3,
    PLOTCORE_TEXT_LEGEND = 4,
    /* What is said in passing: the legend's count of the lines it leaves out. */
    PLOTCORE_TEXT_NOTE = 5
} plotcore_text_role;

typedef enum plotcore_align
{
    PLOTCORE_ALIGN_START = 0,
    PLOTCORE_ALIGN_MIDDLE = 1,
    PLOTCORE_ALIGN_END = 2
} plotcore_align;

/* What a mark is: see plotcore_mark. */
typedef enum plotcore_mark_kind
{
    PLOTCORE_MARK_SEGMENT = 0,
    PLOTCORE_MARK_BOX = 1,
    PLOTCORE_MARK_CIRCLE = 2,
    PLOTCORE_MARK_TEXT = 3,
    PLOTCORE_MARK_MARKER = 4
} plotcore_mark_kind;

/* What a point, or a line's sample, is drawn as. Every one is centred on its
 * point, and every host paints it from these numbers alone, `r` its radius and
 * `e` its edge:
 *
 *   CIRCLE   a disc of r.
 *   SQUARE   a square, its sides along the axes, of half side
 *            r * PLOTCORE_MARKER_SQUARE (sqrt(pi) / 2: the circle's area).
 *   DIAMOND  that square turned 45 degrees: its corners
 *            r * PLOTCORE_MARKER_SQUARE * sqrt(2) from the centre along the axes.
 *   CROSS    two bars e wide crossing at the centre, reaching the corners of
 *            the circle's box, (+-r, +-r).
 *   PLUS     two bars e wide crossing at the centre along the axes, each
 *            reaching r from it.
 *
 * A circle, a square or a diamond that is not filled is a band e wide inside
 * its outline, so a hollow marker is as large as a filled one; a cross and a
 * plus are their bars, filled or not. */
typedef enum plotcore_marker_shape
{
    PLOTCORE_MARKER_CIRCLE = 0,
    PLOTCORE_MARKER_SQUARE = 1,
    PLOTCORE_MARKER_DIAMOND = 2,
    PLOTCORE_MARKER_CROSS = 3,
    PLOTCORE_MARKER_PLUS = 4
} plotcore_marker_shape;

#define PLOTCORE_MARKER_SQUARE_SIDE 0.88622692545275801

/* What a mark is part of, for a host that paints only some of the picture: one
 * whose axes are its own paints the overlay and draws the frame its own way. */
typedef enum plotcore_mark_layer
{
    /* The rules across the pane, under the lines. */
    PLOTCORE_LAYER_GRID = 0,
    /* The axes, their numbers and names, the title and the legend. */
    PLOTCORE_LAYER_FRAME = 1,
    /* The crosshair and its reading, the band, and why the pane cannot draw. */
    PLOTCORE_LAYER_OVERLAY = 2,
    /* What the host drew in the data's units: references and labels at
     * points. A host whose axes are its own paints it with the overlay. */
    PLOTCORE_LAYER_DATA = 3
} plotcore_mark_layer;

/* Which forms of a line a scene carries, or-ed together. */
enum
{
    PLOTCORE_FORM_RUNS = 1,
    PLOTCORE_FORM_TRIANGLES = 2,
    PLOTCORE_FORM_STRIPS = 4,
    PLOTCORE_FORM_VALUES = 8,
    /* A host that paints plotcore_scene_line_bars asks for this. One that does
     * not is handed the stroke, whatever the setting `drawing` says. */
    PLOTCORE_FORM_BARS = 16,
    /* A host that paints plotcore_scene_line_image asks for this. One that does
     * not is handed every point as a marker, whatever `pointDrawing` says. */
    PLOTCORE_FORM_IMAGE = 32,
    /* A host that fills a line's area -- a histogram's bars -- asks for this,
     * and is handed it as triangles and as rings, and as rings in the data's
     * units with PLOTCORE_FORM_VALUES. One that does not is handed the area's
     * edge alone. */
    PLOTCORE_FORM_AREAS = 64,
    PLOTCORE_FORM_ALL = 127
};

/* What a line is: elements along the x the figure gives them, a scatter's
 * points, which each carry an x of their own, a path's, drawn as a stroke in
 * the order given, a histogram's bins, a band between two curves along a
 * line's x, or a map of values on a grid of nodes. A path reaches a host as a
 * line does, as runs; bins as an area and its edge as runs; a band as an area
 * alone; a map as an image, and as nothing to a host that asks for none. */
typedef enum plotcore_kind
{
    PLOTCORE_LINE = 0,
    PLOTCORE_POINTS = 1,
    PLOTCORE_PATH = 2,
    PLOTCORE_BINS = 3,
    PLOTCORE_BAND = 4,
    PLOTCORE_GRID = 5
} plotcore_kind;

typedef enum plotcore_appetite
{
    PLOTCORE_APPETITE_LOW = 0,
    PLOTCORE_APPETITE_MEDIUM = 1,
    PLOTCORE_APPETITE_GREEDY = 2
} plotcore_appetite;

typedef struct plotcore_rgba
{
    double red;
    double green;
    double blue;
    double alpha;
} plotcore_rgba;

/* What everything that is not a line is drawn in. */
typedef struct plotcore_chrome
{
    plotcore_rgba ground;
    plotcore_rgba ink;
    plotcore_rgba rule_minor;
    plotcore_rgba rule_major;
    plotcore_rgba axis_rule;
    plotcore_rgba cursor_ink;
} plotcore_chrome;

typedef struct plotcore_rect
{
    double x;
    double y;
    double width;
    double height;
} plotcore_rect;

/* One y axis of a scene: the common one (`line` -1) or a line's own.
 * `box` is in pane pixels, y down. */
typedef struct plotcore_y_axis
{
    int32_t line;
    int32_t group;
    double low;
    double high;
    plotcore_rect box;
} plotcore_y_axis;

/* One drawn line. Its geometry is fetched with plotcore_scene_line_points. */
typedef struct plotcore_line_info
{
    int32_t line;
    plotcore_rgba colour;
    double width;
    double marker_radius;
    int64_t run_count;
    int64_t triangle_points;
    int64_t marker_count;
    /* The window y is read in, and whether it is the line's own and whether
     * that is numbered beside the pane: see plotcore_scene_line_run_values. */
    double y_low;
    double y_high;
    int32_t y_log;
    int32_t own;
    int32_t numbered;
    /* A plotcore_kind. A scatter has markers, or an image, and nothing
     * else: `coloured` is 1 when its markers each have a colour of their own
     * (plotcore_scene_line_marker_colours), and `image_width` and
     * `image_height` are the device pixels of its image, zero for none, painted
     * over `image_rect` in pane pixels. */
    int32_t kind;
    int32_t coloured;
    int64_t image_width;
    int64_t image_height;
    plotcore_rect image_rect;
    /* What each of its markers is: a plotcore_marker_shape, whether it is
     * filled, and its edge, beside `marker_radius`. */
    int32_t marker_shape;
    int32_t marker_filled;
    double marker_edge;
    /* Its area, filled in `fill` under every line: a host paints every line's
     * area before any line. `area_points` points of triangles, three a
     * triangle (plotcore_scene_line_area), or `ring_count` closed rings
     * (plotcore_scene_line_ring), whose edge is the line's runs. */
    plotcore_rgba fill;
    int64_t area_points;
    int64_t ring_count;
} plotcore_line_info;

/* One thing to paint, in pane pixels with y down, which a host translates into
 * its own call and decides nothing about.
 *
 *   SEGMENT  from (x0, y0) to (x1, y1), in `stroke` at `width`.
 *   BOX      from its top left (x0, y0) to its bottom right (x1, y1), filled
 *            with `fill`, edged in `stroke` at `width` inside those bounds,
 *            its corners rounded to `radius`, the edge in dashes when
 *            `dashed`. A `fill_to` that is not clear fills it from `fill` at
 *            its top to `fill_to` at its bottom, in a straight line: the
 *            colour bar's ramp, a box between two stops.
 *   CIRCLE   about (x0, y0) at `radius`, filled with `fill` and edged in
 *            `stroke` at `width`.
 *   MARKER   a marker (plotcore_marker_shape) `shape` about (x0, y0), `radius`
 *            its radius and `width` its edge: in `fill` where it is an area,
 *            in `stroke` where it is a band or bars. A scatter's legend
 *            swatch, where its markers are not filled circles.
 *   TEXT     at (x0, y0). `base` is set in `role`'s face and `exponent` raised
 *            `raise` above it in PLOTCORE_TEXT_TICK_MINOR's; `text` is both in
 *            one string, with the exponent in superscript digits, for a host
 *            that sets one string. It is turned about (x0, y0) by `turn`
 *            degrees, clockwise on the pane, and in the turned frame `across`
 *            aligns it along and `down` across. The strings are UTF-8 and live
 *            as long as the scene; null on a mark that is not a text.
 *
 * A fill with an alpha of 0 is not painted, nor an edge at a width of 0. A
 * `clipped` mark is painted only inside the pane (plotcore_scene_area). */
typedef struct plotcore_mark
{
    int32_t kind;
    int32_t layer;
    int32_t clipped;
    int32_t dashed;
    int32_t role;
    int32_t across;
    int32_t down;
    double x0;
    double y0;
    double x1;
    double y1;
    plotcore_rgba fill;
    plotcore_rgba stroke;
    double width;
    double radius;
    plotcore_rgba colour;
    double turn;
    double raise;
    const char* text;
    const char* base;
    const char* exponent;
    plotcore_rgba fill_to;
    int32_t shape;
} plotcore_mark;

/* What a scene is asked for (plotcore_scene_request_new).
 *
 * `forms` says which forms of a line it carries (PLOTCORE_FORM_*). A
 * `picture` is the pane laid out again for somewhere else: at `width` by
 * `height` pane pixels and `pixel_ratio` device pixels a pixel (zero for the
 * pane's own), drawn from what the lines hold for the pane and asking them for
 * nothing, with no band, and with the crosshair only on the sample a `pinned`
 * reading names: line `reading_line`, at (`reading_x`, `reading_y`) in the
 * data's own units. `paper` draws the light scope's picture whatever the
 * settings say, and `transparent` leaves out the ground.
 *
 * `lines_held` is the lines generation of the lines the host holds, from the
 * last scene it was handed (plotcore_scene_lines_generation), or 0 for none.
 * While the lines are still at it and `forms` are the forms they were drawn
 * in, the scene leaves them out (plotcore_scene_lines_left_out) and lays out
 * everything else as it would with them: the frame, the legend, and the
 * reading under the pointer, read off what they drew. A picture always has
 * its lines. */
typedef struct plotcore_scene_request
{
    int32_t forms;
    int32_t picture;
    int32_t paper;
    int32_t transparent;
    int32_t pinned;
    int32_t reading_line;
    double width;
    double height;
    double pixel_ratio;
    double reading_x;
    double reading_y;
    uint64_t lines_held;
} plotcore_scene_request;

/* One row of the legend: a swatch from (x0, y0) to (x1, y1), and the name set
 * in PLOTCORE_TEXT_LEGEND from (text_x, text_y), centred on it vertically. */
typedef struct plotcore_legend_entry
{
    int32_t line;
    plotcore_rgba colour;
    double x0;
    double y0;
    double x1;
    double y1;
    double text_x;
    double text_y;
    const char* name;
    /* A plotcore_kind: a scatter's swatch is a dot, of its marker's shape. */
    int32_t kind;
    int32_t marker_shape;
    int32_t marker_filled;
} plotcore_legend_entry;

/* The sample under the pointer. The strings live as long as the scene.
 * `element` is which element of its line it is, or -1 where the drawing does
 * not say; `value` is what a scatter's point is coloured by, written as the
 * colour bar writes it in `value_text`, or NaN and empty. */
typedef struct plotcore_reading
{
    int32_t valid;
    int32_t line;
    double x;
    double y;
    double px;
    double py;
    const char* x_text;
    const char* y_text;
    int64_t element;
    double value;
    const char* value_text;
} plotcore_reading;

/* A point or a sample under the pointer (plotcore_point_at). */
typedef struct plotcore_picked
{
    int32_t line;
    int64_t element;
    double x;
    double y;
} plotcore_picked;

typedef struct plotcore_figure plotcore_figure;
typedef struct plotcore_scene plotcore_scene;

/* Reads `count` elements of a line from element `first` into `out`, for a
 * closer look finer than the line is held at -- or of its time base, for
 * plotcore_set_line_time_reader. Nonzero for success. */
typedef int (*plotcore_reader)(void* context, int64_t first, int64_t count, double* out);
/* Called once when a reader's context is let go. */
typedef void (*plotcore_free_context)(void* context);
/* How wide `text` (UTF-8) is in `role`'s face, and how tall a line of it. */
typedef double (*plotcore_text_width)(void* context, const char* text, int32_t role);
typedef double (*plotcore_text_height)(void* context, int32_t role);

/* --- the library ---------------------------------------------------------- */

PLOTCORE_API int32_t plotcore_abi_version(void);
PLOTCORE_API const char* plotcore_version(void);
/* Why the last call on this thread failed; empty after one that did not. */
PLOTCORE_API const char* plotcore_last_error(void);

/* The categorical cycles and the continuous maps, in the order a settings
 * panel offers them. The names are static. */
PLOTCORE_API int32_t plotcore_palette_count(void);
PLOTCORE_API const char* plotcore_palette_name(int32_t index);
PLOTCORE_API int32_t plotcore_ramp_count(void);
PLOTCORE_API const char* plotcore_ramp_name(int32_t index);
/* A cycle's or a map's stops, up to `capacity` of them; how many there are,
 * or -1 for a name that is neither. */
PLOTCORE_API int32_t plotcore_palette(const char* name, int32_t on_dark, plotcore_rgba* out,
                                      int32_t capacity);
/* The colour the map `name` gives `position`, from 0 to 1 along it (clamped)
 * and turned round when `reversed`: what the colour axis colours by, for a
 * host's own widgets to colour as the plot does. ARGUMENT for a name that is
 * not a map or a NaN position. */
PLOTCORE_API plotcore_status plotcore_ramp_colour(const char* name, double position,
                                                  int32_t reversed, plotcore_rgba* out);

/* --- a figure ------------------------------------------------------------------ */

PLOTCORE_API plotcore_figure* plotcore_figure_new(void);
PLOTCORE_API void plotcore_figure_free(plotcore_figure* figure);

/* --- lines ------------------------------------------------------------------------ */

/* Copy `count` values in as a line, named `name` (UTF-8, or null). The line's
 * index is written to `line`. */
PLOTCORE_API plotcore_status plotcore_add_line(plotcore_figure* figure, const double* values,
                                               int64_t count, const char* name, int32_t* line);
/* A line that arrives in pieces: `count` elements, appended in order, then
 * finished. Not drawn until it is, unless "drawArriving" is set. */
PLOTCORE_API plotcore_status plotcore_begin_line(plotcore_figure* figure, int64_t count,
                                                 const char* name, int32_t* line);
/* A line's place before its length is known: its index, written to `line`,
 * and with it its settings and its colour, held while the lines before and
 * after it arrive. Not drawn until plotcore_begin_reserved_line gives it its
 * length, and then as a line begun with plotcore_begin_line. */
PLOTCORE_API plotcore_status plotcore_reserve_line(plotcore_figure* figure, const char* name,
                                                   int32_t* line);
PLOTCORE_API plotcore_status plotcore_begin_reserved_line(plotcore_figure* figure, int32_t line,
                                                          int64_t count);
PLOTCORE_API plotcore_status plotcore_append_line(plotcore_figure* figure, int32_t line,
                                                  const double* values, int64_t count);
PLOTCORE_API plotcore_status plotcore_finish_line(plotcore_figure* figure, int32_t line);
/* Where a closer look finer than the line's base reads from; `release` (or
 * null) is called with `context` when the reader is replaced or the line goes.
 * A call refused before the reader is taken -- no such line, or one that is
 * not a line -- leaves `context` the caller's. */
PLOTCORE_API plotcore_status plotcore_set_line_reader(plotcore_figure* figure, int32_t line,
                                                      plotcore_reader reader, void* context,
                                                      plotcore_free_context release);
PLOTCORE_API plotcore_status plotcore_remove_line(plotcore_figure* figure, int32_t line);
PLOTCORE_API plotcore_status plotcore_clear(plotcore_figure* figure);
PLOTCORE_API int32_t plotcore_line_count(const plotcore_figure* figure);
PLOTCORE_API int64_t plotcore_line_length(const plotcore_figure* figure, int32_t line);
PLOTCORE_API plotcore_status plotcore_set_line_name(plotcore_figure* figure, int32_t line,
                                                    const char* name);
/* The smallest and largest finite value of a line. */
PLOTCORE_API plotcore_status plotcore_line_extent(const plotcore_figure* figure, int32_t line,
                                                  double* minimum, double* maximum);
/* The finest bucket the line is held at; one is every element. */
PLOTCORE_API int64_t plotcore_line_base_bucket(const plotcore_figure* figure, int32_t line);
/* A line's name, copied as plotcore_get_text copies. */
PLOTCORE_API plotcore_status plotcore_get_line_name(const plotcore_figure* figure, int32_t line,
                                                    char* buffer, int64_t capacity,
                                                    int64_t* length);
/* 1 once a line has finished arriving, 0 while it is streaming in, -1 for no
 * line. */
PLOTCORE_API int32_t plotcore_line_ready(const plotcore_figure* figure, int32_t line);
/* 1 when a line is drawn against a time base, its own or the shared one. */
PLOTCORE_API int32_t plotcore_line_has_time(const plotcore_figure* figure, int32_t line);
/* 1 when stretches of the line are drawn dashed (plotcore_set_line_dashed). */
PLOTCORE_API int32_t plotcore_line_has_dashes(const plotcore_figure* figure, int32_t line);
/* A plotcore_kind, or -1 for no line. */
PLOTCORE_API int32_t plotcore_line_kind(const plotcore_figure* figure, int32_t line);

/* --- points ---------------------------------------------------------------------- */

/* Copy `count` points in as a scatter, an x and a y each, named `name`
 * (UTF-8, or null). Its index -- among the lines, which it is numbered with --
 * is written to `line`. A point whose x or y is not finite is held and never
 * drawn. At most 2^31 - 2 points. */
PLOTCORE_API plotcore_status plotcore_add_points(plotcore_figure* figure, const double* x,
                                                 const double* y, int64_t count, const char* name,
                                                 int32_t* line);
/* Points that arrive in pieces: `count` of them, appended in order, then
 * finished with plotcore_finish_line. Not drawn until they are. */
PLOTCORE_API plotcore_status plotcore_begin_points(plotcore_figure* figure, int64_t count,
                                                   const char* name, int32_t* line);
PLOTCORE_API plotcore_status plotcore_append_points(plotcore_figure* figure, int32_t line,
                                                    const double* x, const double* y,
                                                    int64_t count);
/* What each point of a finished scatter is coloured by, through the colour
 * axis: one value a point, in the order they were handed over; null or zero
 * clears them. */
PLOTCORE_API plotcore_status plotcore_set_point_values(plotcore_figure* figure, int32_t line,
                                                       const double* values, int64_t count);
/* Each point's own colour, four bytes a point -- red, green, blue, alpha, not
 * premultiplied -- which beats its value; null or zero clears them. */
PLOTCORE_API plotcore_status plotcore_set_point_colours(plotcore_figure* figure, int32_t line,
                                                        const uint8_t* rgba, int64_t count);
/* A label a point of a finished scatter, UTF-8, in the order they were handed
 * over and copied; a null or empty one labels its point with nothing, and null
 * or zero clears them. Each is drawn beside its point while the setting
 * `pointLabels` is on: the point drawn on top first, and a label that would
 * overlap one drawn already left out. */
PLOTCORE_API plotcore_status plotcore_set_point_labels(plotcore_figure* figure, int32_t line,
                                                       const char* const* labels, int64_t count);

/* --- paths ------------------------------------------------------------------------ */

/* Copy `count` points in as a path, an x and a y each, named `name` (UTF-8,
 * or null), drawn as a stroke in the order given: turning back, crossing and
 * closing on itself as a contour does. NaN in either breaks it. Its index,
 * among the lines, is written to `line`. It takes a line's settings, a dash
 * whole and no time base: its x is its own. It is picked by its segments and
 * read at the nearer of their ends, its name before its x and y. */
PLOTCORE_API plotcore_status plotcore_add_path(plotcore_figure* figure, const double* x,
                                               const double* y, int64_t count, const char* name,
                                               int32_t* line);

/* --- bins ------------------------------------------------------------------------- */

/* Copy a histogram in: `count` bins, each a count between two of `count + 1`
 * `edges`, finite and ascending; a NaN count is a bin with nothing drawn.
 * Named `name` (UTF-8, or null); its index, among the lines, is written to
 * `line`. Drawn as bars from zero filled in the style's `binFill` of its
 * colour, with their outline; on a logarithmic x a bin spans its edges as the
 * axis places them, and one from an edge at or below zero is not drawn. Read
 * as its edges and its count, its element the bin. */
PLOTCORE_API plotcore_status plotcore_add_bins(plotcore_figure* figure, const double* edges,
                                               const double* counts, int64_t count,
                                               const char* name, int32_t* line);

/* --- bands ------------------------------------------------------------------------ */

/* Copy a band in: the area between `low` and `high`, `count` samples each, on
 * the x a line has -- the index axis, the shared time base, or its own
 * (plotcore_set_line_time, plotcore_set_line_index_axis). NaN in either
 * breaks it. Drawn under every line in the style's `bandFill` of its colour,
 * folded into the pane's columns -- a column's least low and greatest high --
 * and read as the two curves at the pointer. Stacked areas are bands of
 * running sums. Named `name` (UTF-8, or null); its index is written to
 * `line`. */
PLOTCORE_API plotcore_status plotcore_add_band(plotcore_figure* figure, const double* low,
                                               const double* high, int64_t count, const char* name,
                                               int32_t* line);
/* An envelope of the `count` lines in `lines`: a band from the least to the
 * greatest they have in each of the pane's columns -- the fold of their folds,
 * exact at any zoom with nothing resampled, whatever x each is on -- and, when
 * `mean` is nonzero and every one of them is held whole, a stroke through the
 * mean of what each has there: a picture of the mean, not the mean of series
 * resampled onto one axis. It holds nothing of its own, is a band
 * (PLOTCORE_BAND) to everything that asks, and is read as the two curves and
 * the mean. Only lines may be members (PLOTCORE_ERROR_STATE otherwise); a
 * member removed leaves it. Named `name` (UTF-8, or null); its index is
 * written to `line`. */
PLOTCORE_API plotcore_status plotcore_add_envelope(plotcore_figure* figure, const int32_t* lines,
                                                   int64_t count, const char* name, int32_t mean,
                                                   int32_t* line);
/* The lines an envelope is of, as they are numbered now: up to `capacity` of
 * them copied to `lines`, and how many there are written to `count` -- none
 * for a line that is no envelope. */
PLOTCORE_API plotcore_status plotcore_envelope_lines(const plotcore_figure* figure, int32_t line,
                                                     int32_t* lines, int64_t capacity,
                                                     int64_t* count);

/* --- maps ------------------------------------------------------------------------- */

/* Copy a map in: a value a node of `x_count` nodes along x by `y_count` along
 * y, each axis's nodes finite and ascending -- spaced as the parameter's
 * scale spaces them -- and the values along x first: the value at (x[i],
 * y[j]) is values[j * x_count + i], NaN for none. Drawn as an image of tiles,
 * each round its node and meeting the next half way to it as the axis places
 * them, coloured through the colour axis (colourMap, colourLog, colourLow,
 * colourHigh, colourBar) and NaN in colourMissing or not at all; read as the
 * value under the pointer, the reading's element the node, j * x_count + i.
 * It spans its nodes, and its outer tiles reach half a step past them. Named
 * `name` (UTF-8, or null); its index is written to `line`. */
PLOTCORE_API plotcore_status plotcore_add_grid(plotcore_figure* figure, const double* x,
                                               int64_t x_count, const double* y, int64_t y_count,
                                               const double* values, const char* name,
                                               int32_t* line);
/* The map `line` in place -- other nodes and values, its number, name and
 * settings kept -- as a finer map replaces a coarser one in the same view.
 * A mask that no longer fits is dropped. */
PLOTCORE_API plotcore_status plotcore_set_grid(plotcore_figure* figure, int32_t line,
                                               const double* x, int64_t x_count, const double* y,
                                               int64_t y_count, const double* values);
/* Veil the tiles of the map `line` that `mask` marks, a byte a value, nonzero
 * marked, in `colour` -- or hatch them in it, when `hatch` is nonzero -- as
 * where a model extrapolates is veiled. A null mask clears it. */
PLOTCORE_API plotcore_status plotcore_set_grid_mask(plotcore_figure* figure, int32_t line,
                                                    const uint8_t* mask, int64_t count,
                                                    plotcore_rgba colour, int32_t hatch);

/* What is under (px, py): the point of a scatter whose dot covers it, the
 * last drawn of any, or else the point or sample nearest it within `reach`
 * pixels; `points_only` asks of the scatters alone. 1 and `out` filled when
 * there is one, 0 when not. */
PLOTCORE_API int32_t plotcore_point_at(plotcore_figure* figure, double px, double py, double reach,
                                       int32_t points_only, plotcore_picked* out);

/* A scatter's selection, by element. plotcore_get_selection copies up to
 * `capacity` of them, ascending, and writes how many there are to `count`. */
PLOTCORE_API int64_t plotcore_selection_count(const plotcore_figure* figure, int32_t line);
PLOTCORE_API plotcore_status plotcore_get_selection(const plotcore_figure* figure, int32_t line,
                                                    int64_t* elements, int64_t capacity,
                                                    int64_t* count);
/* The points of every scatter inside the box between pane pixels (x0, y0) and
 * (x1, y1), as drawn now: up to `capacity` of them copied out, each a line and
 * an element, by line in the order drawn and each line's ascending, and how
 * many there are written to `count`. What a band with Shift would select. */
PLOTCORE_API plotcore_status plotcore_points_in(plotcore_figure* figure, double x0, double y0,
                                                double x1, double y1, int32_t* lines,
                                                int64_t* elements, int64_t capacity,
                                                int64_t* count);
PLOTCORE_API plotcore_status plotcore_set_selection(plotcore_figure* figure, int32_t line,
                                                    const int64_t* elements, int64_t count);
PLOTCORE_API plotcore_status plotcore_clear_selection(plotcore_figure* figure);
/* Counts every change of any selection: what a host compares to know whether
 * to ask again. */
PLOTCORE_API uint64_t plotcore_selection_version(const plotcore_figure* figure);

/* --- x -------------------------------------------------------------------------------- */

/* The x of element i of a line with no time: start + i * step. */
PLOTCORE_API plotcore_status plotcore_set_index_axis(plotcore_figure* figure, double start,
                                                     double step);
/* A time base every line without its own is drawn against; null or zero for
 * none. */
PLOTCORE_API plotcore_status plotcore_set_time(plotcore_figure* figure, const double* values,
                                               int64_t count);
/* A line's own time base, which beats the shared one. */
PLOTCORE_API plotcore_status plotcore_set_line_time(plotcore_figure* figure, int32_t line,
                                                    const double* values, int64_t count);
/* A line's own time base of `count` elements, read through `reader` rather
 * than handed over, so that neither side holds it whole on the way in. It is
 * read once, in pieces, during this call, and held in stretches while they
 * fit in half the line's share of the budget; past that as every stride-th
 * element, the reader kept to read the elements between: those under the run
 * drawn, and one a reading asks for. Its extent and order are every
 * element's. `release` (or null) is called with `context` when the time is
 * set again or the line goes; a reader that fails is PLOTCORE_ERROR_INTERNAL,
 * the line as it was and `context` let go. A call refused before the reader
 * is taken leaves `context` the caller's. Only a line takes one; a null
 * reader or a count of 0 is no time base of its own. */
PLOTCORE_API plotcore_status plotcore_set_line_time_reader(plotcore_figure* figure, int32_t line,
                                                           int64_t count, plotcore_reader reader,
                                                           void* context,
                                                           plotcore_free_context release);
/* A line's own index axis, x = start + i * step, which beats the shared time
 * base and index axis and costs nothing; a line's own time, or none, puts it
 * back on the shared axes. A scatter refuses it, as do a step of 0 and
 * anything not finite. */
PLOTCORE_API plotcore_status plotcore_set_line_index_axis(plotcore_figure* figure, int32_t line,
                                                          double start, double step);
/* Draw a line dashed where `flags` is nonzero, one flag an element and `count`
 * as many as the line has -- or count 0, to draw it whole again. A segment of
 * the stroke is dashed when both its ends are flagged, in the line's `dash`
 * pattern, dashed unless that says dotted. A scatter refuses it. */
PLOTCORE_API plotcore_status plotcore_set_line_dashed(plotcore_figure* figure, int32_t line,
                                                      const uint8_t* flags, int64_t count);

/* --- holding ---------------------------------------------------------------------------- */

PLOTCORE_API plotcore_status plotcore_set_appetite(plotcore_figure* figure,
                                                   plotcore_appetite appetite);
/* Pin what the lines may hold between them to `bytes`; zero goes back to the
 * appetite. */
PLOTCORE_API plotcore_status plotcore_set_budget_bytes(plotcore_figure* figure, int64_t bytes);
PLOTCORE_API int64_t plotcore_budget_bytes(const plotcore_figure* figure);
PLOTCORE_API int64_t plotcore_held_bytes(const plotcore_figure* figure);

/* --- settings, by the names a saved view writes ---------------------------------------- */
/*
 * The plot as a whole:
 *   bool    xLog yLog flipped minorNumbers markers cursor readout bandReadout
 *           paneMessage lineGestures legend bundle dark paper stacked
 *           colours.reversed colours.custom
 *           pointGestures colourReversed colourLog colourBar
 *           viewGestures xAxis yAxis pointClicks pointLabels
 *           viewAsStated (off until set: a window stated with
 *           plotcore_set_view or plotcore_set_x_view is shown as stated,
 *           past the lines and wider than them, rather than clipped to what
 *           a gesture can reach)
 *           xClock (off until set: x is seconds, numbered and read as
 *           h:mm:ss and a fraction, what is nought at the front left out,
 *           and under a minute as seconds with their unit, 5.25 s)
 *           decimalComma (off until set: the ticks, the readings and a
 *           band's corners have a comma before their decimals, 5,25 s)
 *   number  gridStepX gridStepY xLogBase yLogBase highlighted colours.from
 *           colours.to
 *           focusLine focusElement (an element ringed over everything; -1
 *           for none, and not written into a view)
 *           colourLogBase colourLow colourHigh
 *           fitXLow fitXHigh fitYLow fitYHigh (what a fit takes in beside the
 *           lines; NaN, as each is until set, for none)
 *   text    title xLabel yLabel grid ("none" "loose" "dense" "custom")
 *           legendCorner ("top-left" "top-right" "bottom-left" "bottom-right")
 *           drawing ("stroke" "bars" "adaptive")
 *           wheelZoom ("always" "control" "never")
 *           zoomModifiers ("viewer" "keycaps")
 *           frame ("full" "bare")
 *           bandButton ("right" "left") doubleClick ("fit" "empty")
 *           selectionStyle ("dim" "mark")
 *           colours.mode (a palette, a ramp, "same" or "range")
 *           pointDrawing ("markers" "image" "adaptive")
 *           colourMap (a ramp) colourLabel
 *   colour  colours.single colours.rangeFrom colours.rangeTo
 *           colourMissing (what a NaN value is drawn in; an alpha below 0,
 *           as it is until set, for the faint ink, and an alpha of 0 for
 *           nothing)
 *           groundColour paneColour (the figure's ground and the pane's where
 *           it is another; an alpha below 0, as each is until set, for the
 *           theme's and the figure's)
 *           bandFillColour bandEdgeColour readoutGroundColour
 *           readoutInkColour (the band a drag draws, and the band's numbers
 *           and the reading with the ground they are on; an alpha below 0, as
 *           each is until set, for the theme's)
 *
 * One line:
 *   bool    visible ownAxis axisFixed pickable legend emphasised
 *   bool    markerFilled colourByValue
 *           front (off until set: drawn last, over the other lines, at its
 *           own width and with its casing; emphasised draws it at the
 *           accent's width)
 *           steps (off until set: a staircase, each sample's value held to
 *           the next sample's x; the samples are still what is marked, read
 *           and picked)
 *           ownXAxis (off until set: an x axis of its own, as ownAxis is of
 *           y, numbered in the line's colour under the pane)
 *           xAxisClock (that axis is seconds, written as xClock writes them)
 *           valueBar (the colours of plotcore_set_line_value_colours as a bar
 *           beside the numbers of the line's axis)
 *   number  scale shift width (0: the style's lineWidth)
 *           markerSize (0: the style's markerSize)
 *           colourValue (its value on the colour axis, while colourByValue;
 *           NaN, as it is until set, for none)
 *           casingWidth (how much wider to either side the edge around its
 *           stroke is, in the colour plotcore_set_line_casing gives; 0 none)
 *           xFactor xOffset yFactor yOffset (drawn value = value * factor +
 *           offset; 1 and 0 until set; xFactor of 0 is refused)
 *           axisGroup (0 until set: lines with ownAxis and one group above
 *           0 share one side axis and what they span together)
 *           axisOrder (0 until set: where the line's side axis stands among
 *           the others, the least at the left; those at 0 come after, in
 *           the order of the lines)
 *   text    axisLabel xAxisLabel legendGroup markers ("" the figure's, "on" "off")
 *           dash ("solid" "dashed" "dotted")
 *           marker ("circle" "square" "diamond" "cross" "plus")
 *   colour  colour (cleared with plotcore_clear_line_colour)
 *           plotcore_set_line_casing (an alpha of 0, as until set, for none)
 *
 * The frame's measurements, every one a number: tickPixels tickMinorPixels
 *   titlePixels axisNamePixels legendPixels notePixels gapXS gapS gapM gapL
 *   s3 s9 labelMargin accentWidth ruleWidth tickLength exponentRaise
 *   lineWidth markerSize dashLength dashGap dotGap binFill bandFill radius pointerSize
 *   legendSwatch valueBarWidth tagWidth
 *   dragDistance tickTarget denseFactor
 * and the legend's: legendRows (0: as many as fit), legendWidth (the share of
 *   the pane's width it may take, 0.5), legendReach (1: of the figure's,
 *   reaching left over the gutter), legendHeight (the share of the pane's
 *   height, 0 for as tall as its rows) and legendUnits (1: a name cut to fit
 *   keeps its trailing " [units]" whole).
 *
 * One more bool is the lines' and not the view's, and no saved view writes
 * it: drawArriving, off until set, draws every line still arriving as what
 * has been appended of it so far, on an x axis of its whole length.
 *
 * Four of the plot's settings are a host's to decline: `readout` writes the
 * reading under the pointer in the pane, `bandReadout` writes a band's
 * corners and lengths beside it, `paneMessage` says over the pane why it
 * cannot draw, and `lineGestures` lets one line be moved and scaled on its
 * own. All four are on until a host turns them off.
 *
 * A change of either scale or of the flip puts the view back, as the viewer's
 * does: a pan in decades and a pan in units have no reading that is both.
 *
 * The colour axis is what a scatter's values are coloured through, and a
 * line's while it is `colourByValue`: the ramp `colourMap`, over `colourLow`
 * to `colourHigh` -- or, while those have no span, over every drawn scatter's
 * and line's values -- drawn as a bar right of the pane while `colourBar` is
 * on and anything drawn is coloured by a value.
 * `pointGestures` lets a click select the point under it, Shift and a click
 * add or remove it, and Shift and a right drag select what the band holds
 * (with Control, add it). `pointDrawing` is how a scatter reaches the host:
 * as markers, as an image of the pane, or as markers while it is sparse.
 *
 * The three colours are the ground's until one is chosen, and follow the
 * ground while they are: setting one pins all three at what they are drawn as
 * and sets colours.custom, reading one answers what is drawn, and clearing
 * colours.custom gives them back to the ground.
 */
PLOTCORE_API plotcore_status plotcore_set_bool(plotcore_figure* figure, const char* name,
                                               int32_t value);
PLOTCORE_API plotcore_status plotcore_set_number(plotcore_figure* figure, const char* name,
                                                 double value);
PLOTCORE_API plotcore_status plotcore_set_text(plotcore_figure* figure, const char* name,
                                               const char* value);
PLOTCORE_API plotcore_status plotcore_set_colour(plotcore_figure* figure, const char* name,
                                                 plotcore_rgba value);
PLOTCORE_API plotcore_status plotcore_get_bool(const plotcore_figure* figure, const char* name,
                                               int32_t* value);
PLOTCORE_API plotcore_status plotcore_get_number(const plotcore_figure* figure, const char* name,
                                                 double* value);
/* Copies up to `capacity` bytes and a terminator; `length` (or null) is the
 * whole string's length, so a too-small buffer can be retried. */
PLOTCORE_API plotcore_status plotcore_get_text(const plotcore_figure* figure, const char* name,
                                               char* buffer, int64_t capacity, int64_t* length);
PLOTCORE_API plotcore_status plotcore_get_colour(const plotcore_figure* figure, const char* name,
                                                 plotcore_rgba* value);

PLOTCORE_API plotcore_status plotcore_set_line_bool(plotcore_figure* figure, int32_t line,
                                                    const char* name, int32_t value);
PLOTCORE_API plotcore_status plotcore_set_line_number(plotcore_figure* figure, int32_t line,
                                                      const char* name, double value);
PLOTCORE_API plotcore_status plotcore_set_line_text(plotcore_figure* figure, int32_t line,
                                                    const char* name, const char* value);
PLOTCORE_API plotcore_status plotcore_set_line_colour(plotcore_figure* figure, int32_t line,
                                                      plotcore_rgba value);
/* Drawn x = x * xFactor + xOffset, drawn y = y * yFactor + yOffset. xFactor
 * of 0 is PLOTCORE_ERROR_ARGUMENT. */
PLOTCORE_API plotcore_status plotcore_set_line_transform(plotcore_figure* figure, int32_t line,
                                                         double x_factor, double x_offset,
                                                         double y_factor, double y_offset);
PLOTCORE_API plotcore_status plotcore_clear_line_colour(plotcore_figure* figure, int32_t line);
/* Colour a line by what it is at: in colours[i] where it is at values[i], mixed
 * in a straight line up the pane from one to the next and the first's and the
 * last's past them. `count` of them, the values finite and rising, or
 * PLOTCORE_ERROR_ARGUMENT; none to draw it in one colour again. */
PLOTCORE_API plotcore_status plotcore_set_line_value_colours(plotcore_figure* figure, int32_t line,
                                                             const double* values,
                                                             const plotcore_rgba* colours,
                                                             int64_t count);
/* How many it has; and those, when `values` and `colours` have room for
 * `capacity` of them, either of which may be NULL. */
PLOTCORE_API int64_t plotcore_line_value_colours(const plotcore_figure* figure, int32_t line,
                                                 double* values, plotcore_rgba* colours,
                                                 int64_t capacity);
/* A ramp of the host's own for the colour axis, in place of the one `colourMap`
 * names: `count` colours, evenly apart along it. None gives it back to
 * `colourMap`. */
PLOTCORE_API plotcore_status plotcore_set_colour_stops(plotcore_figure* figure,
                                                       const plotcore_rgba* colours, int64_t count);
/* How many it has; and those, when `colours` has room for `capacity` of them. */
PLOTCORE_API int64_t plotcore_colour_stops(const plotcore_figure* figure, plotcore_rgba* colours,
                                           int64_t capacity);
PLOTCORE_API plotcore_status plotcore_set_line_casing(plotcore_figure* figure, int32_t line,
                                                      plotcore_rgba value);
PLOTCORE_API plotcore_status plotcore_get_line_casing(const plotcore_figure* figure, int32_t line,
                                                      plotcore_rgba* value);
PLOTCORE_API plotcore_status plotcore_get_line_bool(const plotcore_figure* figure, int32_t line,
                                                    const char* name, int32_t* value);
PLOTCORE_API plotcore_status plotcore_get_line_number(const plotcore_figure* figure, int32_t line,
                                                      const char* name, double* value);
PLOTCORE_API plotcore_status plotcore_get_line_text(const plotcore_figure* figure, int32_t line,
                                                    const char* name, char* buffer,
                                                    int64_t capacity, int64_t* length);
/* Writes 1 to `has` and the colour when the line has one of its own. */
PLOTCORE_API plotcore_status plotcore_get_line_colour(const plotcore_figure* figure, int32_t line,
                                                      int32_t* has, plotcore_rgba* value);

PLOTCORE_API plotcore_status plotcore_set_style(plotcore_figure* figure, const char* name,
                                                double value);
/* How the host measures text, or null for both to go back to an
 * approximation that needs no font. */
PLOTCORE_API plotcore_status plotcore_set_text_measure(plotcore_figure* figure,
                                                       plotcore_text_width width,
                                                       plotcore_text_height height, void* context);
/* The same with how tall a digit is in each role, which is less than the line
 * it is on: how close the numbers up an axis can be. plotcore_set_text_measure
 * takes it for three fifths of the line, and so does a null here. */
PLOTCORE_API plotcore_status plotcore_set_text_measure_digits(plotcore_figure* figure,
                                                              plotcore_text_width width,
                                                              plotcore_text_height height,
                                                              plotcore_text_height digits,
                                                              void* context);

/* Number axis 0 (x) or 1 (y) with the host's words instead of its own: a tick
 * and a grid rule at each of `count` values in view, written as its label --
 * the parallel coordinates' axis per parameter. A count of 0 puts the axis's
 * own numbers back. Like a reference, it is no part of a view's state. */
PLOTCORE_API plotcore_status plotcore_set_ticks(plotcore_figure* figure, int32_t axis,
                                                const double* values, const char* const* labels,
                                                int64_t count);

/* What axis 0 (x) or 1 (y) of this figure would be numbered at if it ran `low`
 * to `high` over `extent` pixels, by the figure's own scale, style and rules:
 * for a host that draws a second axis beside the figure -- an overview of all
 * of x under a pane that shows some of it -- and wants the two ruled and
 * written alike. Up to `capacity` values are copied; `count` (or null) is how
 * many there are. plotcore_tick_text is what the tick numbered `tick` from 0 of
 * them is written as, and plotcore_axis_text what a value between them is. */
PLOTCORE_API plotcore_status plotcore_ticks_between(const plotcore_figure* figure, int32_t axis,
                                                    double low, double high, double extent,
                                                    double* values, int64_t capacity,
                                                    int64_t* count);
PLOTCORE_API plotcore_status plotcore_tick_text(const plotcore_figure* figure, int32_t axis,
                                                double low, double high, double extent,
                                                int64_t tick, char* buffer, int64_t capacity,
                                                int64_t* length);
PLOTCORE_API plotcore_status plotcore_axis_text(const plotcore_figure* figure, int32_t axis,
                                                double value, double low, double high, char* buffer,
                                                int64_t capacity, int64_t* length);

/* --- references, in the data's units -------------------------------------------------------- */

/* Something drawn in the data's units that is no line: no legend row, no
 * picking, no reading, and no part of a view's state, because it is data the
 * host holds. Each writes to `id` the number it keeps until it is removed.
 *
 * A rule runs across the pane at `value` on axis 0 (x) or 1 (y), at any zoom.
 * A slope is y = y0 + slope (x - x0) across the pane. A box spans x0 to x1 and
 * y0 to y1, and a corner at an infinity leaves it open on that side, its edge
 * there undrawn. A text is written at (x, y). A point is a marker there, with
 * its label beside it. `label`, or null, is written beside a rule at the
 * pane's edge, inside a box's top left corner, or is the text. They are drawn
 * under the lines, after the grid, in faint ink. */
PLOTCORE_API plotcore_status plotcore_add_rule(plotcore_figure* figure, int32_t axis, double value,
                                               const char* label, int32_t* id);
PLOTCORE_API plotcore_status plotcore_add_slope(plotcore_figure* figure, double x0, double y0,
                                                double slope, const char* label, int32_t* id);
PLOTCORE_API plotcore_status plotcore_add_box(plotcore_figure* figure, double x0, double x1,
                                              double y0, double y1, const char* label, int32_t* id);
PLOTCORE_API plotcore_status plotcore_add_text(plotcore_figure* figure, double x, double y,
                                               const char* text, int32_t* id);
PLOTCORE_API plotcore_status plotcore_add_point(plotcore_figure* figure, double x, double y,
                                                const char* label, int32_t* id);
/* A reference's settings by name.
 *   bool    inFit (a fit takes it in) over (drawn over the lines)
 *           markerFilled (a point's; hollow until set)
 *           tag (its label on a ground of its own, over everything drawn and
 *           at a place that no other tag, no point and not the legend is on;
 *           left out where there is none. Earlier references choose first)
 *   number  x0 y0 x1 y1 slope width (0: the style's)
 *           markerSize (how wide a point's marker is; 0: a little more than
 *           twice the style's)
 *           labelWidth (how wide its tag may be; 0: the style's tagWidth)
 *           line (the line whose axes it is read on, with which it moves,
 *           hides and goes; -1, as until set, for the common axes)
 *   text    label dash (solid, dashed, dotted)
 *           across down (start, middle, end: how a text stands on its place)
 *           marker (a point's, as a line's)
 *           note (after a tag's label, quieter, cut or left out before it)
 *   colour  colour (a negative alpha: the faint ink)
 *           fill (the inside of a box, and of a hollow point)
 *           ground ink (a tag's; a negative alpha: `colour`, and black or
 *           white, whichever is read on the ground) */
PLOTCORE_API plotcore_status plotcore_set_reference_bool(plotcore_figure* figure, int32_t id,
                                                         const char* name, int32_t value);
PLOTCORE_API plotcore_status plotcore_set_reference_number(plotcore_figure* figure, int32_t id,
                                                           const char* name, double value);
PLOTCORE_API plotcore_status plotcore_set_reference_text(plotcore_figure* figure, int32_t id,
                                                         const char* name, const char* value);
PLOTCORE_API plotcore_status plotcore_set_reference_colour(plotcore_figure* figure, int32_t id,
                                                           const char* name, plotcore_rgba value);
PLOTCORE_API plotcore_status plotcore_remove_reference(plotcore_figure* figure, int32_t id);
PLOTCORE_API plotcore_status plotcore_clear_references(plotcore_figure* figure);
/* What of a reference is under (`px`, `py`), within `reach` of its mark: its
 * number, or -1 for none, and which part of it -- 0 its tag, where the last
 * scene has it, 1 its mark, 2 the inside of a box. A tag before a mark, a mark
 * before an inside, and of two marks the nearer. `part` may be null. */
PLOTCORE_API plotcore_status plotcore_reference_at(plotcore_figure* figure, double px, double py,
                                                   double reach, int32_t* id, int32_t* part);

/* --- the pane and the gestures, in pane pixels with y down -------------------------------- */

PLOTCORE_API plotcore_status plotcore_set_size(plotcore_figure* figure, double width, double height,
                                               double pixel_ratio);
/* `angle_delta` in eighths of a degree, as Qt counts them: 120 is one notch.
 * Shift zooms across the pane, Control up it; Alt and Control together scale
 * the line under the pointer. */
PLOTCORE_API plotcore_status plotcore_wheel(plotcore_figure* figure, double px, double py,
                                            double angle_delta, int32_t modifiers);
/* Left pans; right draws a band to zoom to; middle, or left with Alt, moves
 * the line under the pointer; Control and a left click puts it back. */
PLOTCORE_API plotcore_status plotcore_press(plotcore_figure* figure, double px, double py,
                                            plotcore_button button, int32_t modifiers);
PLOTCORE_API plotcore_status plotcore_move(plotcore_figure* figure, double px, double py,
                                           int32_t modifiers);
PLOTCORE_API plotcore_status plotcore_release(plotcore_figure* figure, double px, double py,
                                              plotcore_button button, int32_t modifiers);
PLOTCORE_API plotcore_status plotcore_double_click(plotcore_figure* figure, double px, double py,
                                                   plotcore_button button);
PLOTCORE_API plotcore_status plotcore_hover(plotcore_figure* figure, double px, double py);
PLOTCORE_API plotcore_status plotcore_leave(plotcore_figure* figure);
PLOTCORE_API plotcore_status plotcore_reset_view(plotcore_figure* figure);
/* The window named in values -- the viewer's four boxes -- clipped to what
 * the axes can draw. */
PLOTCORE_API plotcore_status plotcore_set_view(plotcore_figure* figure, double x0, double x1,
                                               double y0, double y1);
PLOTCORE_API plotcore_status plotcore_view(const plotcore_figure* figure, double* x0, double* x1,
                                           double* y0, double* y1);
/* A window of x, with y fitted to what the lines on the common axis hold
 * inside it, as a fit fits y to the whole of them: the view a host keeps when
 * the data under a zoomed x changes. y is left as it was when nothing lies in
 * the window. */
PLOTCORE_API plotcore_status plotcore_set_x_view(plotcore_figure* figure, double x0, double x1);
/* How far the view is zoomed in on each axis: 1 is not at all. */
PLOTCORE_API plotcore_status plotcore_zoom(const plotcore_figure* figure, double* x, double* y);
/* Whether a wheel turned with these modifiers is the figure's: 0 when it is
 * the page's around it, which a host then leaves it to (`wheelZoom`). */
PLOTCORE_API int32_t plotcore_takes_wheel(const plotcore_figure* figure, int32_t modifiers);
/* The windows line `line` is seen through -- of its own axes where it is on
 * such (`ownXAxis`, `ownAxis`), else the common ones, which -1 asks for -- as
 * x from and to and y from and to, into the four doubles at `view`: 1, or 0 for
 * a line not drawn. */
PLOTCORE_API int32_t plotcore_line_view(plotcore_figure* figure, int32_t line, double* view);
/* The value under the pane pixel (px, py), through the axes as they are drawn,
 * or through line `line`'s own window where it has one (-1 for the common
 * axes): 1 when found, 0 for a line not drawn or a figure with no pane. */
PLOTCORE_API int32_t plotcore_data_at(plotcore_figure* figure, double px, double py, int32_t line,
                                      double* x, double* y);
/* Where (x, y) is drawn, in pane pixels: the inverse of plotcore_data_at. 0
 * for a value a logarithmic axis has no place for. */
PLOTCORE_API int32_t plotcore_pixel_at(plotcore_figure* figure, double x, double y, int32_t line,
                                       double* px, double* py);
/* The line drawn nearest (px, py) within `reach` pixels, or -1. */
PLOTCORE_API int32_t plotcore_line_at(plotcore_figure* figure, double px, double py, double reach);

/* --- a view, written down ---------------------------------------------------------------- */

/* The settings, every line's settings and the window, as JSON. Copies as
 * plotcore_get_text does. */
PLOTCORE_API plotcore_status plotcore_state(const plotcore_figure* figure, char* buffer,
                                            int64_t capacity, int64_t* length);
/* The same without the lines' settings: the settings and the window, which a
 * host remembers apart from the lines it will make again. plotcore_restore
 * leaves every line's settings as they are when handed one. */
PLOTCORE_API plotcore_status plotcore_state_without_lines(const plotcore_figure* figure,
                                                          char* buffer, int64_t capacity,
                                                          int64_t* length);
/* Put back what plotcore_state wrote. A setting this build does not know is
 * passed over; PLOTCORE_ERROR_ARGUMENT when `json` is not a view at all. */
PLOTCORE_API plotcore_status plotcore_restore(plotcore_figure* figure, const char* json);

/* --- one frame ------------------------------------------------------------------------------ */

/* A number that changes whenever a scene asked for now could differ from one
 * asked for before -- the lines, the settings, the style, the size, the
 * measure, the view, the selection, the references, the pointer -- and stays
 * put while none of them has. A host that keeps what it painted paints it
 * again while this is what it was, and asks for no scene. */
PLOTCORE_API uint64_t plotcore_generation(const plotcore_figure* figure);
/* The same for the lines alone: everything but the pointer
 * (plotcore_scene_request's `lines_held`). */
PLOTCORE_API uint64_t plotcore_lines_generation(const plotcore_figure* figure);
/* How many times the lines have been drawn: what a test counts a frame that
 * left them out by. */
PLOTCORE_API int64_t plotcore_lines_drawn(const plotcore_figure* figure);

/* A snapshot of the picture as it stands, which the caller frees. */
PLOTCORE_API plotcore_scene* plotcore_scene_new(plotcore_figure* figure);
/* ...or as `request` asks for it; null asks for what plotcore_scene_new does. */
PLOTCORE_API plotcore_scene* plotcore_scene_request_new(plotcore_figure* figure,
                                                        const plotcore_scene_request* request);
PLOTCORE_API void plotcore_scene_free(plotcore_scene* scene);

PLOTCORE_API void plotcore_scene_size(const plotcore_scene* scene, double* width, double* height);
PLOTCORE_API plotcore_rgba plotcore_scene_ground(const plotcore_scene* scene);
PLOTCORE_API plotcore_chrome plotcore_scene_chrome(const plotcore_scene* scene);
/* The pane inside the gutters, where the lines are. */
PLOTCORE_API plotcore_rect plotcore_scene_area(const plotcore_scene* scene);
/* The window on screen: x from x0 to x1, y from y0 to y1. */
PLOTCORE_API void plotcore_scene_view(const plotcore_scene* scene, double* x0, double* x1,
                                      double* y0, double* y1);
/* Why nothing can be drawn, or empty when it can, and the same in a few words.
 * Both live as long as the scene. */
PLOTCORE_API const char* plotcore_scene_message(const plotcore_scene* scene);
PLOTCORE_API const char* plotcore_scene_message_title(const plotcore_scene* scene);

/* The scene as an SVG document, copied as plotcore_get_text copies (a second
 * call for a longer buffer writes nothing again): what a host paints, element
 * for element, with its text set in `family` -- a CSS font-family, null or
 * empty for "sans-serif" -- at the figure's sizes. It draws the forms the
 * scene carries, so ask for one with its runs; a picture
 * (plotcore_scene_request's `picture`) is the pane laid out at a file's size. */
PLOTCORE_API plotcore_status plotcore_scene_svg(const plotcore_scene* scene, const char* family,
                                                char* buffer, int64_t capacity, int64_t* length);

/* The lines generation the scene's lines are of, and whether they were left
 * out because they are the ones the request said it holds: then the scene has
 * no lines, and the host paints the ones it kept. */
PLOTCORE_API uint64_t plotcore_scene_lines_generation(const plotcore_scene* scene);
PLOTCORE_API int32_t plotcore_scene_lines_left_out(const plotcore_scene* scene);

PLOTCORE_API int64_t plotcore_scene_line_count(const plotcore_scene* scene);
PLOTCORE_API plotcore_status plotcore_scene_line(const plotcore_scene* scene, int64_t index,
                                                 plotcore_line_info* out);
/* A run of a drawn line as a polyline: x, y pairs, from the scene. */
PLOTCORE_API int64_t plotcore_scene_line_run_length(const plotcore_scene* scene, int64_t index,
                                                    int64_t run);
PLOTCORE_API const double* plotcore_scene_line_run(const plotcore_scene* scene, int64_t index,
                                                   int64_t run);
/* The same run in the data's own units, point for point: x as the x axis
 * reads it, y as the line's window reads it. For a host whose axes are its
 * own, such as matplotlib. */
PLOTCORE_API const double* plotcore_scene_line_run_values(const plotcore_scene* scene,
                                                          int64_t index, int64_t run);
/* The line as triangles, three x, y pairs each; and its marker centres. */
PLOTCORE_API const double* plotcore_scene_line_triangles(const plotcore_scene* scene,
                                                         int64_t index);
/* A run of the line as one triangle strip, as x, y pairs: twice the run's
 * points, when the scene was asked for PLOTCORE_FORM_STRIPS. */
PLOTCORE_API int64_t plotcore_scene_line_strip_length(const plotcore_scene* scene, int64_t index,
                                                      int64_t run);
PLOTCORE_API const double* plotcore_scene_line_strip(const plotcore_scene* scene, int64_t index,
                                                     int64_t run);
PLOTCORE_API const double* plotcore_scene_line_markers(const plotcore_scene* scene, int64_t index);
/* The line as bars, as the setting `drawing` has it: one a device column from
 * the column's smallest value to its largest. Two x, y corners a bar, top left
 * and then bottom right, to fill in the line's colour. Across a column they are
 * on device pixels and along it they carry a fraction of one, so a host fills
 * them antialiased; they do not overlap. "bars" has them in place of the line's
 * runs, triangles and strips where the line is dense enough, and "adaptive" has
 * them beside the runs along the rest of it, which end inside the bars they
 * meet. So a host paints both forms, bars first. */
PLOTCORE_API int64_t plotcore_scene_line_bar_count(const plotcore_scene* scene, int64_t index);
PLOTCORE_API const double* plotcore_scene_line_bars(const plotcore_scene* scene, int64_t index);
/* The same corners in the data's own units, when the scene was asked for
 * PLOTCORE_FORM_VALUES as well. For a host whose axes are its own. */
PLOTCORE_API const double* plotcore_scene_line_bar_values(const plotcore_scene* scene,
                                                          int64_t index);
/* A line's area as triangles, three x, y pairs each, `area_points` points;
 * and as rings, each a closed polygon that does not repeat its first point,
 * which a host fills with the nonzero rule. Asked for with
 * PLOTCORE_FORM_AREAS. */
PLOTCORE_API const double* plotcore_scene_line_area(const plotcore_scene* scene, int64_t index);
PLOTCORE_API int64_t plotcore_scene_line_ring_length(const plotcore_scene* scene, int64_t index,
                                                     int64_t ring);
PLOTCORE_API const double* plotcore_scene_line_ring(const plotcore_scene* scene, int64_t index,
                                                    int64_t ring);
/* The same ring in the data's own units, when the scene was asked for
 * PLOTCORE_FORM_VALUES as well. */
PLOTCORE_API const double* plotcore_scene_line_ring_values(const plotcore_scene* scene,
                                                           int64_t index, int64_t ring);
/* A scatter's markers, as plotcore_scene_line_markers has them: each one's
 * colour as red, green, blue and alpha, not premultiplied, when `coloured`
 * says they have their own; which point each is, by its element; and where
 * each is in the data's own units, when the scene was asked for
 * PLOTCORE_FORM_VALUES. Painted in this order, the later over the earlier. */
PLOTCORE_API const double* plotcore_scene_line_marker_colours(const plotcore_scene* scene,
                                                              int64_t index);
/* A line coloured by its values (plotcore_set_line_value_colours): how many
 * heights of the pane its colours are given at, zero for a line of one colour;
 * where they are, in pane pixels and rising, down the pane or, where `across`
 * says 1 because the plot is flipped, across it; and the colour at each, as
 * red, green, blue and alpha, not premultiplied. Painted in these in place of
 * its colour, mixed between two of them. Its strokes and bars are cut at every
 * one, so a host that colours each corner by itself has the line exactly. */
PLOTCORE_API int64_t plotcore_scene_line_shade_count(const plotcore_scene* scene, int64_t index);
PLOTCORE_API const double* plotcore_scene_line_shades(const plotcore_scene* scene, int64_t index);
PLOTCORE_API const double* plotcore_scene_line_shade_colours(const plotcore_scene* scene,
                                                             int64_t index);
PLOTCORE_API int32_t plotcore_scene_line_shades_across(const plotcore_scene* scene, int64_t index);
/* The window a line's x is read in, in `low` and `high`, either of which may be
 * null; and 1 where that is an x axis of the line's own (`ownXAxis`), 0 where
 * it is the common one. */
PLOTCORE_API int32_t plotcore_scene_line_x(const plotcore_scene* scene, int64_t index, double* low,
                                           double* high);
/* 1 for the edge around the line that comes after it, which it has the number
 * of: painted as a line is, and not one to name or to read. */
PLOTCORE_API int32_t plotcore_scene_line_casing(const plotcore_scene* scene, int64_t index);
/* What this drawing of the line is at: a host that keeps its shapes paints
 * them again while this is what it was. */
PLOTCORE_API uint64_t plotcore_scene_line_stamp(const plotcore_scene* scene, int64_t index);
PLOTCORE_API const int64_t* plotcore_scene_line_marker_elements(const plotcore_scene* scene,
                                                                int64_t index);
PLOTCORE_API const double* plotcore_scene_line_marker_values(const plotcore_scene* scene,
                                                             int64_t index);
/* A dense scatter as an image of the pane: `image_width` by `image_height`
 * device pixels (plotcore_line_info), premultiplied red, green, blue and
 * alpha a byte each, the top row first, to be painted over `image_rect`.
 * Null for a line that has none. */
PLOTCORE_API const uint8_t* plotcore_scene_line_image(const plotcore_scene* scene, int64_t index);

/* What is painted under the lines, and over them, each in the order it is
 * painted: the ground first, then `under`, the lines clipped to the pane, and
 * `over`. That is the whole picture. */
PLOTCORE_API int64_t plotcore_scene_under_count(const plotcore_scene* scene);
PLOTCORE_API plotcore_status plotcore_scene_under(const plotcore_scene* scene, int64_t index,
                                                  plotcore_mark* out);
PLOTCORE_API int64_t plotcore_scene_over_count(const plotcore_scene* scene);
PLOTCORE_API plotcore_status plotcore_scene_over(const plotcore_scene* scene, int64_t index,
                                                 plotcore_mark* out);

/* The legend's rows and where they were laid out, for a host that asks which
 * line is which: plotcore_scene_over paints them. */
PLOTCORE_API int64_t plotcore_scene_legend_count(const plotcore_scene* scene);
PLOTCORE_API plotcore_status plotcore_scene_legend(const plotcore_scene* scene, int64_t index,
                                                   plotcore_legend_entry* out);
PLOTCORE_API plotcore_rect plotcore_scene_legend_rect(const plotcore_scene* scene);

PLOTCORE_API plotcore_reading plotcore_scene_reading(const plotcore_scene* scene);
/* 1 and the band while a right drag is drawing one, else 0. */
PLOTCORE_API int32_t plotcore_scene_band(const plotcore_scene* scene, plotcore_rect* band);
/* 1 while the colour bar is drawn, with what it runs between, whether it is
 * logarithmic, and the bar in pane pixels; else 0. For a host that draws its
 * own frame: plotcore_scene_over paints it. */
PLOTCORE_API int32_t plotcore_scene_colour_axis(const plotcore_scene* scene, double* low,
                                                double* high, int32_t* logarithmic,
                                                plotcore_rect* bar);
/* The y axes the scene numbered: the common one while it is numbered, then
 * each line's own, in the order they stand beside the pane. */
PLOTCORE_API int64_t plotcore_scene_y_axis_count(const plotcore_scene* scene);
PLOTCORE_API plotcore_status plotcore_scene_y_axis(const plotcore_scene* scene, int64_t index,
                                                   plotcore_y_axis* out);

#ifdef __cplusplus
}
#endif

#endif /* PLOTCORE_H */
