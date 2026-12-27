/* M5 XPS dialect, OPC order, units, sharing, diagnostics and projection. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/report.h"
#include "quirewise/graphics/display_list.h"
#include "quirewise/render/render.h"
#include "quirewise/xps/xps_ir.h"

#ifndef QW_XPS_FIXTURE_DIR
#define QW_XPS_FIXTURE_DIR "tests/fixtures"
#endif

static int checks;
static int failures;
static int bytes_contain(const QwirValue *value, const char *needle);
static int report_has_code(const QwReport *report, const char *code);

#define CHECK(cond, message)                                                \
    do {                                                                    \
        ++checks;                                                           \
        if (!(cond)) {                                                      \
            ++failures;                                                     \
            fprintf(stderr, "xps_qwir_test: %s\n", message);               \
        }                                                                   \
    } while (0)

static int near(double a, double b) { return fabs(a - b) < 1e-8; }

static uint8_t *read_file(const char *name, size_t *out_size) {
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;
    snprintf(path, sizeof(path), "%s/%s", QW_XPS_FIXTURE_DIR, name);
    file = fopen(path, "rb");
    if (file == NULL) return NULL;
    if (fseek(file, 0L, SEEK_END) != 0) { fclose(file); return NULL; }
    length = ftell(file);
    if (length <= 0 || fseek(file, 0L, SEEK_SET) != 0) { fclose(file); return NULL; }
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) { fclose(file); return NULL; }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data); fclose(file); return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static QwirValue prop(const QwirSnapshot *snapshot, QwirObjectId object,
                      const char *key) {
    QwirValue value;
    memset(&value, 0, sizeof(value));
    if (qwir_snapshot_get_property(snapshot, object, key, &value) != QWIR_OK) {
        return value;
    }
    return value;
}

static int value_is_string(const QwirValue *value, const char *expected) {
    size_t length = strlen(expected);
    return value->kind == QWIR_VALUE_STRING && value->as.string.size == length &&
           value->as.string.data != NULL &&
           memcmp(value->as.string.data, expected, length) == 0;
}

static uint32_t count_type(const QwirSnapshot *snapshot, QwirTypeId type) {
    uint32_t count = 0u, index, total = qwir_snapshot_object_count(snapshot);
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        if (qwir_snapshot_object_at(snapshot, index, &info) == QWIR_OK &&
            info.type == type) ++count;
    }
    return count;
}

static QwirObjectId nth_of_type(const QwirSnapshot *snapshot, QwirTypeId type,
                                uint32_t nth) {
    uint32_t index, total = qwir_snapshot_object_count(snapshot);
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        if (qwir_snapshot_object_at(snapshot, index, &info) == QWIR_OK &&
            info.type == type) {
            if (nth == 0u) return info.id;
            --nth;
        }
    }
    return QWIR_OBJECT_ID_NONE;
}

static QwirObjectId page_with_order(const QwirSnapshot *snapshot,
                                    const QwirXpsDialectIds *ids,
                                    uint32_t order) {
    uint32_t index, total = qwir_snapshot_object_count(snapshot);
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        QwirValue value;
        if (qwir_snapshot_object_at(snapshot, index, &info) != QWIR_OK ||
            info.type != ids->page) continue;
        value = prop(snapshot, info.id, "order");
        if (value.kind == QWIR_VALUE_INT && value.as.integer == (int64_t)order) {
            return info.id;
        }
    }
    return QWIR_OBJECT_ID_NONE;
}

static int load_ok(QwirContext *context, const QwirXpsDialectIds *ids,
                   const char *name, QwReport *report, QwirSnapshot **out) {
    size_t size = 0u;
    uint8_t *data = read_file(name, &size);
    QwirStatus status;
    if (data == NULL) {
        fprintf(stderr, "xps_qwir_test: missing fixture %s\n", name);
        ++failures;
        return 0;
    }
    status = qwir_xps_import_qwir(context, ids, data, size, out, report);
    free(data);
    if (status != QWIR_OK) {
        const QwirDiagnostic *diagnostic = qwir_context_diagnostic(context);
        fprintf(stderr, "xps_qwir_test: import %s status=%d diagnostic=%s warnings=%zu\n",
                name, (int)status,
                diagnostic != NULL && diagnostic->message != NULL
                    ? diagnostic->message : "(none)",
                report != NULL ? qw_report_warning_count(report) : 0u);
        if (report != NULL) {
            size_t i;
            for (i = 0u; i < qw_report_warning_count(report); ++i) {
                const QwWarning *w = qw_report_warning(report, i);
                fprintf(stderr, "  warning %s: %s\n",
                        w != NULL && w->code != NULL ? w->code : "(null)",
                        w != NULL && w->message != NULL ? w->message : "(null)");
            }
        }
    }
    CHECK(status == QWIR_OK && *out != NULL, name);
    return status == QWIR_OK && *out != NULL;
}

static void check_page(const QwirSnapshot *snapshot,
                       const QwirXpsDialectIds *ids, uint32_t order,
                       double width, double height, const char *source,
                       int present) {
    QwirObjectId page = page_with_order(snapshot, ids, order);
    QwirValue value;
    CHECK(page != QWIR_OBJECT_ID_NONE, "page order is present");
    if (page == QWIR_OBJECT_ID_NONE) return;
    value = prop(snapshot, page, "width");
    if (!(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, width)))
        fprintf(stderr, "xps_qwir_test: debug page %u width kind=%d value=%.9g expected=%.9g\n",
                order, (int)value.kind, value.as.number, width);
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, width),
          "page width in points");
    value = prop(snapshot, page, "height");
    if (!(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, height)))
        fprintf(stderr, "xps_qwir_test: debug page %u height kind=%d value=%.9g expected=%.9g\n",
                order, (int)value.kind, value.as.number, height);
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, height),
          "page height in points");
    value = prop(snapshot, page, "source");
    CHECK(value_is_string(&value, source), "page source part retained");
    value = prop(snapshot, page, "present");
    CHECK(value.kind == QWIR_VALUE_BOOL && value.as.boolean == (present != 0),
          "page presence flag");
    value = prop(snapshot, page, "xml");
    CHECK(value.kind == QWIR_VALUE_BYTES &&
              (present ? (value.as.bytes.size > 0u && value.as.bytes.data != NULL)
                       : value.as.bytes.size == 0u),
          "raw page bytes retained or empty placeholder");
}

static void check_glyph(const QwirSnapshot *snapshot,
                        const QwirXpsDialectIds *ids, uint32_t nth,
                        QwirObjectId page, int64_t order, double x, double y,
                        double font_size, const char *text) {
    QwirObjectId glyph = nth_of_type(snapshot, ids->glyph_draw, nth);
    QwirValue value;
    CHECK(glyph != QWIR_OBJECT_ID_NONE, "glyph draw exists");
    if (glyph == QWIR_OBJECT_ID_NONE) return;
    value = prop(snapshot, glyph, "page");
    CHECK(value.kind == QWIR_VALUE_OBJECT_REF && value.as.object == page,
          "glyph belongs to page");
    value = prop(snapshot, glyph, "order");
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == order,
          "glyph paint order");
    value = prop(snapshot, glyph, "x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, x),
          "glyph x is converted points");
    value = prop(snapshot, glyph, "y");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, y),
          "glyph y is converted points");
    value = prop(snapshot, glyph, "font_size");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, font_size),
          "glyph em size is converted points");
    value = prop(snapshot, glyph, "text");
    CHECK(value_is_string(&value, text), "glyph UnicodeString retained");
}

static void test_legacy_sample(QwirContext *context,
                               const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QgrDisplayList *graphics = NULL;
    QwStatus status;
    if (!load_ok(context, ids, "sample.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "sample imports without issues");
    CHECK(count_type(snapshot, ids->page) == 1u, "sample has one page");
    CHECK(count_type(snapshot, ids->glyph_draw) == 2u, "sample has two glyph draws");
    check_page(snapshot, ids, 0u, 612.0, 792.0,
               "Documents/1/Pages/1.fpage", 1);
    check_glyph(snapshot, ids, 0u, page_with_order(snapshot, ids, 0u), 0, 72.0, 72.0,
                18.0, "XPS page text");
    check_glyph(snapshot, ids, 1u, page_with_order(snapshot, ids, 0u), 1, 72.0, 108.0,
                12.0, "Second line");
    qw_report_reset(report);
    status = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
    CHECK(status == QW_STATUS_OK && graphics != NULL,
          "sample projection produces a supported empty frame list");
    CHECK(graphics == NULL || qgr_display_list_command_count(graphics) == 0u,
          "sample has only not-yet-projected glyphs");
    CHECK(qw_report_warning_count(report) == 2u,
          "each glyph omission is diagnosed during projection");
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_order_and_units(QwirContext *context,
                                 const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId p0, p1, orphan;
    QwirValue value;
    if (!load_ok(context, ids, "m5_order.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "ordered package has no issues");
    CHECK(count_type(snapshot, ids->page) == 2u,
          "only two referenced pages are imported");
    p0 = page_with_order(snapshot, ids, 0u);
    p1 = page_with_order(snapshot, ids, 1u);
    orphan = page_with_order(snapshot, ids, 2u);
    CHECK(p0 != QWIR_OBJECT_ID_NONE && p1 != QWIR_OBJECT_ID_NONE &&
              orphan == QWIR_OBJECT_ID_NONE,
          "document sequence/fdoc order wins over ZIP and orphan entries");
    check_page(snapshot, ids, 0u, 240.0, 180.0, "Documents/1/Pages/1.fpage", 1);
    check_page(snapshot, ids, 1u, 375.0, 270.0, "Documents/1/Pages/2.fpage", 1);
    value = prop(snapshot, p0, "source");
    CHECK(value_is_string(&value, "Documents/1/Pages/1.fpage"), "first source is page 1");
    value = prop(snapshot, p1, "source");
    CHECK(value_is_string(&value, "Documents/1/Pages/2.fpage"), "second source is page 2");
    check_glyph(snapshot, ids, 0u, p0, 0, 30.0, 45.0, 15.0, "FIRST PAGE");
    check_glyph(snapshot, ids, 1u, p1, 0, 30.0, 45.0, 15.0, "SECOND PAGE");
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_legacy_image_fixture(QwirContext *context,
                                      const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId page;
    if (!load_ok(context, ids, "image.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 1u &&
              report_has_code(report, "xps.path_geometry_unsupported"),
          "legacy synthetic diagonal ImageBrush path is diagnosed, not guessed into a rectangle");
    page = page_with_order(snapshot, ids, 0u);
    CHECK(page != QWIR_OBJECT_ID_NONE && count_type(snapshot, ids->glyph_draw) == 1u &&
              count_type(snapshot, ids->image_draw) == 0u &&
              count_type(snapshot, ids->issue) == 1u,
          "legacy image fixture retains its text and source, with no invented image draw");
    check_glyph(snapshot, ids, 0u, page, 0, 72.0, 270.0, 15.0, "XPS image page");
    {
        QwirValue xml = prop(snapshot, page, "xml");
        CHECK(bytes_contain(&xml, "ImageSource=\"Resources/Images/red.png\""),
              "unrenderable legacy brush source is preserved in raw page bytes");
    }
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_glyph_font(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId glyph, font, page;
    QgrDisplayList *graphics = NULL;
    QwirValue value;
    if (!load_ok(context, ids, "m5_glyphs.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u && count_type(snapshot, ids->issue) == 0u,
          "embedded authored TrueType fixture imports without issues");
    CHECK(count_type(snapshot, ids->font) == 1u && ids->font != QWIR_TYPE_ID_NONE &&
              count_type(snapshot, ids->glyph_draw) == 1u,
          "one Font resource and one GlyphDraw are retained");
    font = nth_of_type(snapshot, ids->font, 0u);
    glyph = nth_of_type(snapshot, ids->glyph_draw, 0u);
    page = page_with_order(snapshot, ids, 0u);
    value = prop(snapshot, glyph, "font");
    CHECK(value.kind == QWIR_VALUE_OBJECT_REF && value.as.object == font,
          "GlyphDraw references the embedded Font resource object");
    value = prop(snapshot, font, "media_type");
    CHECK(value_is_string(&value, "font/ttf"), "Font resource media type");
    value = prop(snapshot, font, "source");
    CHECK(value_is_string(&value, "Documents/1/Pages/Resources/Fonts/demo.ttf"),
          "FontUri normalized to the embedded OPC font part");
    value = prop(snapshot, font, "data");
    CHECK(value.kind == QWIR_VALUE_BYTES && value.as.bytes.size == 392u &&
              value.as.bytes.data != NULL,
          "raw authored sfnt bytes retained in QWIR");
    check_glyph(snapshot, ids, 0u, page, 0, 30.0, 120.0, 240.0, "AA");
    qw_report_reset(report);
    CHECK(qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report) ==
              QW_STATUS_OK && graphics != NULL,
          "embedded font glyph page projects to Graphics");
    CHECK(qw_report_warning_count(report) == 0u,
          "projected glyph run emits no omission warning");
    CHECK(graphics != NULL && qgr_display_list_command_count(graphics) == 1u,
          "one DRAW_GLYPHS command for one XPS Glyphs run");
    if (graphics != NULL && qgr_display_list_command_count(graphics) == 1u) {
        const QgrDisplayCommand *command = qgr_display_list_command_at(graphics, 0u);
        const QgrGlyphRun *run = command != NULL ? command->data.glyph_run : NULL;
        CHECK(command != NULL && command->kind == QGR_COMMAND_DRAW_GLYPHS && run != NULL,
              "command is a placed scalable glyph run");
        if (run != NULL) {
            CHECK(run->paint_mode == QGR_TEXT_FILL && run->glyph_count == 2u &&
                      run->segment_count == 8u && run->fill_alpha == 1.0 &&
                      near(run->fill[0], 51.0 / 255.0) &&
                      near(run->fill[1], 102.0 / 255.0) &&
                      near(run->fill[2], 204.0 / 255.0),
                  "run carries fill paint and two triangular glyph outlines");
            CHECK(run->glyphs[0].glyph_id == 1u && run->glyphs[0].advance_1000 == 700u &&
                      run->glyphs[0].first_segment == 0u && run->glyphs[0].segment_count == 4u &&
                      run->glyphs[1].glyph_id == 1u && run->glyphs[1].first_segment == 4u &&
                      run->glyphs[1].segment_count == 4u,
                  "cmap and hmtx resolve both A glyphs to gid 1 with advance 700");
            CHECK(near(run->glyphs[0].placement.a, 240.0) &&
                      near(run->glyphs[0].placement.d, 240.0) &&
                      near(run->glyphs[0].placement.e, 30.0) &&
                      near(run->glyphs[0].placement.f, 105.0) &&
                      near(run->glyphs[1].placement.e, 198.0) &&
                      near(run->glyphs[1].placement.f, 105.0),
                  "placements use converted point size, baseline flip and hmtx advance");
            CHECK(run->segments[0].verb == QGR_GLYPH_MOVE &&
                      run->segments[1].verb == QGR_GLYPH_LINE &&
                      run->segments[2].verb == QGR_GLYPH_LINE &&
                      run->segments[3].verb == QGR_GLYPH_CLOSE &&
                      near(run->segments[1].xy[0], 0.1) &&
                      near(run->segments[2].xy[0], 0.05) &&
                      near(run->segments[2].xy[1], 0.1),
                  "TrueType contour converted to em-space move/line/line/close");
        }
    }
    qgr_display_list_destroy(graphics);
    {
        QwirTransaction *txn = NULL;
        QwirSnapshot *mixed = NULL;
        QwirValue text = qwir_value_string("A\xe4\xb8\xad" "A", 5);
        QwirStatus edit = qwir_txn_begin(context, snapshot, &txn);
        if (edit == QWIR_OK) edit = qwir_txn_set_property(txn, glyph, "text", &text);
        if (edit == QWIR_OK) edit = qwir_txn_commit(txn, &mixed);
        else if (txn) qwir_txn_release(txn);
        CHECK(edit == QWIR_OK && mixed, "mixed-coverage run commits");
        if (mixed) {
            qw_report_reset(report);
            graphics = NULL;
            CHECK(qwir_xps_page_to_graphics(mixed, ids, 0u, &graphics, report) == QW_STATUS_OK &&
                      graphics && !qgr_display_list_command_count(graphics) &&
                      report_has_code(report, "xps.glyphs_not_projected"),
                  "a missing middle scalar cannot silently shift the remaining glyphs");
            {
                const QwWarning *warning = qw_report_warning(report, 0u);
                CHECK(warning && warning->message && strstr(warning->message, "U+4E2D at scalar 1"),
                      "missing mapping identifies the scalar and its zero-based position");
            }
            value = prop(mixed, glyph, "text");
            CHECK(value_is_string(&value, "A\xe4\xb8\xad" "A"), "retain the complete Unicode run");
            qgr_display_list_destroy(graphics);
            qwir_snapshot_release(mixed);
        }
    }
    qwir_snapshot_release(snapshot);

    qw_report_reset(report);
    if (load_ok(context, ids, "m5_font_missing.xps", report, &snapshot)) {
        QwirValue probe;
        glyph = nth_of_type(snapshot, ids->glyph_draw, 0u);
        CHECK(report_has_code(report, "xps.font_missing") &&
                  qw_report_warning_count(report) == 1u,
              "missing embedded FontUri part is diagnosed");
        CHECK(count_type(snapshot, ids->font) == 0u && count_type(snapshot, ids->issue) == 1u &&
                  qwir_snapshot_get_property(snapshot, glyph, "font", &probe) == QWIR_E_NOT_FOUND,
              "missing font creates no phantom Font or optional font reference");
        qw_report_reset(report);
        graphics = NULL;
        CHECK(qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report) ==
                  QW_STATUS_OK && graphics != NULL,
              "Text without a font still projects an empty supported list");
        CHECK(graphics != NULL && qgr_display_list_command_count(graphics) == 0u &&
                  report_has_code(report, "xps.font_missing") &&
                  report_has_code(report, "xps.glyphs_not_projected"),
              "missing font is re-reported and glyph outline is not fabricated");
        qgr_display_list_destroy(graphics);
        qwir_snapshot_release(snapshot);
    }
    qw_report_destroy(report);
}

static void test_unicode(QwirContext *context, const QwirXpsDialectIds *ids) {
    static const char *const texts[3] = {
        "A\xe4\xb8\xad\xf0\x9f\x98\x80\x42",
        "Caf\xc3\xa9 e\xcc\x81 \xce\xa9",
        "ASCII tail"
    };
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId page;
    if (!load_ok(context, ids, "m5_text.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "Unicode text imports without loss");
    page = page_with_order(snapshot, ids, 0u);
    CHECK(count_type(snapshot, ids->glyph_draw) == 3u, "three glyph draws");
    check_glyph(snapshot, ids, 0u, page, 0, 24.0, 54.0, 18.0, texts[0]);
    check_glyph(snapshot, ids, 1u, page, 1, 24.0, 96.0, 13.5, texts[1]);
    check_glyph(snapshot, ids, 2u, page, 2, 24.0, 135.0, 12.0, texts[2]);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_brush_clip(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId page, image_draw, rect, image;
    QgrDisplayList *graphics = NULL;
    QwirValue value;
    if (!load_ok(context, ids, "m5_brush.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "partial ImageBrush imports cleanly");
    page = page_with_order(snapshot, ids, 0u);
    (void)page;
    CHECK(count_type(snapshot, ids->rect_fill) == 1u, "solid path is a RectFill");
    CHECK(count_type(snapshot, ids->image_draw) == 1u, "brush is an ImageDraw");
    CHECK(count_type(snapshot, ids->image) == 1u, "brush embeds one Image");
    rect = nth_of_type(snapshot, ids->rect_fill, 0u);
    value = prop(snapshot, rect, "order");
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == 0, "solid painted first");
    image_draw = nth_of_type(snapshot, ids->image_draw, 0u);
    value = prop(snapshot, image_draw, "order");
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == 1, "brush painted second");
    value = prop(snapshot, image_draw, "x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 72.0),
          "viewport x converted to points");
    value = prop(snapshot, image_draw, "y");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 67.5),
          "viewport y converted to points");
    value = prop(snapshot, image_draw, "width");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 90.0),
          "viewport width converted to points");
    value = prop(snapshot, image_draw, "height");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 48.0),
          "viewport height converted to points");
    value = prop(snapshot, image_draw, "clip_x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 72.0),
          "path clip x");
    value = prop(snapshot, image_draw, "clip_y");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 67.5),
          "viewport/path intersection top");
    value = prop(snapshot, image_draw, "clip_width");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 90.0),
          "path clip does not stretch width");
    value = prop(snapshot, image_draw, "clip_height");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 22.5),
          "viewport is clipped at path bottom without rescaling image");
    {
        QwirObjectId ref = prop(snapshot, image_draw, "image").as.object;
        image = nth_of_type(snapshot, ids->image, 0u);
        CHECK(ref == image, "draw references the shared Image object");
        value = prop(snapshot, image, "media_type");
        CHECK(value_is_string(&value, "image/png"), "image media type retained");
        value = prop(snapshot, image, "source");
        CHECK(value_is_string(&value, "Documents/1/Pages/Resources/Images/pattern.png"),
              "image part normalized relative to page");
    }
    qw_report_reset(report);
    {
        QwStatus projected = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
        if (projected != QW_STATUS_OK) fprintf(stderr, "xps_qwir_test: brush projection status=%d\n", (int)projected);
        CHECK(projected == QW_STATUS_OK && graphics != NULL,
              "brush page projects to Graphics");
    }
    CHECK(graphics == NULL || qgr_display_list_image_count(graphics) == 1u,
          "one image resource added to display list");
    CHECK(graphics == NULL || qgr_display_list_command_count(graphics) > 0u,
          "brush page emits commands");
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_shared(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId image, first, second, page;
    QgrDisplayList *graphics = NULL;
    size_t i, image_commands = 0u;
    if (!load_ok(context, ids, "m5_shared.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "shared brush imports cleanly");
    image = nth_of_type(snapshot, ids->image, 0u);
    first = nth_of_type(snapshot, ids->image_draw, 0u);
    second = nth_of_type(snapshot, ids->image_draw, 1u);
    page = page_with_order(snapshot, ids, 0u);
    CHECK(count_type(snapshot, ids->image) == 1u, "one shared Image object");
    CHECK(count_type(snapshot, ids->image_draw) == 2u, "two ImageDraw commands");
    CHECK(first != QWIR_OBJECT_ID_NONE && second != QWIR_OBJECT_ID_NONE &&
              prop(snapshot, first, "image").as.object == image &&
              prop(snapshot, second, "image").as.object == image,
          "both StaticResource uses reference the same Image object");
    CHECK(prop(snapshot, first, "page").as.object == page &&
              prop(snapshot, second, "page").as.object == page,
          "both brushes stay on the page");
    CHECK(prop(snapshot, first, "x").as.number == 30.0 &&
              prop(snapshot, second, "x").as.number == 150.0,
          "each use keeps its own geometry");
    qw_report_reset(report);
    {
        QwStatus projected = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
        if (projected != QW_STATUS_OK) fprintf(stderr, "xps_qwir_test: shared projection status=%d\n", (int)projected);
        CHECK(projected == QW_STATUS_OK && graphics != NULL,
              "shared page projects");
    }
    CHECK(graphics == NULL || qgr_display_list_image_count(graphics) == 1u,
          "Graphics deduplicates by dialect resource identity");
    if (graphics != NULL) {
        for (i = 0u; i < qgr_display_list_command_count(graphics); ++i) {
            const QgrDisplayCommand *command = qgr_display_list_command_at(graphics, i);
            if (command != NULL && command->kind == QGR_COMMAND_DRAW_IMAGE) {
                ++image_commands;
                CHECK(command->data.image.image_index == 0u,
                      "both image commands address index zero");
            }
        }
    }
    CHECK(image_commands == 2u, "two image draws emitted");
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_transform(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId page, rect;
    QgrDisplayList *graphics = NULL;
    QwirValue value;
    if (!load_ok(context, ids, "m5_transform.xps", report, &snapshot)) return;
    CHECK(qw_report_warning_count(report) == 0u, "scale+clip+translate imports cleanly");
    page = page_with_order(snapshot, ids, 0u);
    rect = nth_of_type(snapshot, ids->rect_fill, 0u);
    CHECK(rect != QWIR_OBJECT_ID_NONE, "transformed path imported");
    value = prop(snapshot, rect, "x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 37.5),
          "scale+translate x resolved in points");
    value = prop(snapshot, rect, "y");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 30.0),
          "scale+translate y resolved in points");
    value = prop(snapshot, rect, "width");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 450.0),
          "scaled width in points");
    value = prop(snapshot, rect, "height");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 225.0),
          "scaled height in points");
    value = prop(snapshot, rect, "r");
    CHECK(value.kind == QWIR_VALUE_FLOAT && near(value.as.number, 0x33 / 255.0),
          "solid fill red channel");
    value = prop(snapshot, rect, "clip_x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 60.0),
          "Canvas clip transformed and retained");
    check_glyph(snapshot, ids, 0u, page, 1, 82.5, 108.75, 22.5, "Transformed");
    qw_report_reset(report);
    {
        QwStatus projected = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
        if (projected != QW_STATUS_OK) fprintf(stderr, "xps_qwir_test: transform projection status=%d\n", (int)projected);
        CHECK(projected == QW_STATUS_OK && graphics != NULL,
              "transformed page projects");
    }
    CHECK(graphics == NULL || qgr_display_list_command_count(graphics) == 7u,
          "clip save/path/clip/end + rect/fill/restore command sequence");
    if (graphics != NULL) {
        const QgrDisplayCommand *cmd0 = qgr_display_list_command_at(graphics, 0u);
        const QgrDisplayCommand *cmd1 = qgr_display_list_command_at(graphics, 1u);
        const QgrDisplayCommand *cmd2 = qgr_display_list_command_at(graphics, 2u);
        const QgrDisplayCommand *cmd4 = qgr_display_list_command_at(graphics, 4u);
        const QgrDisplayCommand *cmd5 = qgr_display_list_command_at(graphics, 5u);
        CHECK(cmd0 != NULL && cmd0->kind == QGR_COMMAND_SAVE, "clip opens with SAVE");
        CHECK(cmd1 != NULL && cmd1->kind == QGR_COMMAND_RECT &&
                  near(cmd1->data.rect.x, 60.0) &&
                  near(cmd1->data.rect.y, 225.0 - 41.25 - 157.5) &&
                  near(cmd1->data.rect.width, 247.5) &&
                  near(cmd1->data.rect.height, 157.5),
              "clip rectangle is converted to top-down Render coordinates");
        CHECK(cmd2 != NULL && cmd2->kind == QGR_COMMAND_CLIP, "clip command follows");
        CHECK(cmd4 != NULL && cmd4->kind == QGR_COMMAND_RECT &&
                  near(cmd4->data.rect.x, 37.5) &&
                  near(cmd4->data.rect.y, -30.0) &&
                  near(cmd4->data.rect.width, 450.0) &&
                  near(cmd4->data.rect.height, 225.0),
              "transformed fill rectangle converted to Graphics y-up points");
        CHECK(cmd5 != NULL && cmd5->kind == QGR_COMMAND_FILL, "fill command follows");
    }
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static int report_has_code(const QwReport *report, const char *code) {
    size_t i;
    for (i = 0u; i < qw_report_warning_count(report); ++i) {
        const QwWarning *warning = qw_report_warning(report, i);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0) return 1;
    }
    return 0;
}

static void test_missing(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId issue;
    QgrDisplayList *graphics = NULL;
    QwStatus status;
    if (!load_ok(context, ids, "m5_missing_image.xps", report, &snapshot)) return;
    CHECK(report_has_code(report, "xps.image_missing"),
          "missing ImageSource is diagnosed, not silently dropped");
    CHECK(count_type(snapshot, ids->image) == 0u &&
              count_type(snapshot, ids->image_draw) == 0u,
          "missing image produces no phantom resource/draw");
    CHECK(count_type(snapshot, ids->issue) == 1u, "missing image issue is in QWIR");
    issue = nth_of_type(snapshot, ids->issue, 0u);
    {
        QwirValue value = prop(snapshot, issue, "code");
        CHECK(value_is_string(&value, "xps.image_missing"), "issue code retained");
        value = prop(snapshot, issue, "page");
        CHECK(value.kind == QWIR_VALUE_OBJECT_REF &&
                  value.as.object == page_with_order(snapshot, ids, 0u),
              "issue anchors to the affected page");
    }
    qw_report_reset(report);
    status = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
    CHECK(status == QW_STATUS_OK && graphics != NULL,
          "page with missing image still projects remaining supported draws");
    CHECK(report_has_code(report, "xps.image_missing"),
          "projection re-reports persisted issue");
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);

    snapshot = NULL;
    qw_report_reset(report);
    if (!load_ok(context, ids, "m5_missing_page.xps", report, &snapshot)) return;
    CHECK(report_has_code(report, "xps.page_missing"),
          "missing PageContent is diagnosed");
    CHECK(count_type(snapshot, ids->page) == 2u,
          "missing referenced page is retained as a placeholder");
    check_page(snapshot, ids, 0u, 300.0, 225.0, "Documents/1/Pages/1.fpage", 1);
    check_page(snapshot, ids, 1u, 300.0, 225.0, "Documents/1/Pages/2.fpage", 0);
    qw_report_reset(report);
    status = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
    CHECK(status == QW_STATUS_OK && graphics != NULL, "present page still projects");
    qgr_display_list_destroy(graphics);
    graphics = NULL;
    status = qwir_xps_page_to_graphics(snapshot, ids, 1u, &graphics, report);
    CHECK(status == QW_STATUS_ERR_FORMAT && graphics == NULL,
          "missing placeholder page refuses to render as blank success");
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static int bytes_contain(const QwirValue *value, const char *needle) {
    size_t length = strlen(needle), i;
    if (value->kind != QWIR_VALUE_BYTES || value->as.bytes.data == NULL ||
        value->as.bytes.size < length) return 0;
    for (i = 0u; i + length <= value->as.bytes.size; ++i) {
        if (memcmp(value->as.bytes.data + i, needle, length) == 0) return 1;
    }
    return 0;
}

static void test_unsupported_preserved(QwirContext *context,
                                       const QwirXpsDialectIds *ids) {
    QwReport *report = qw_report_create();
    QwirSnapshot *snapshot = NULL;
    QwirObjectId page, rect, glyph;
    QgrDisplayList *graphics = NULL;
    QwirValue value;
    if (!load_ok(context, ids, "m5_unsupported.xps", report, &snapshot)) return;
    CHECK(report_has_code(report, "xps.transform_unsupported"),
          "rotated RenderTransform is diagnosed");
    CHECK(report_has_code(report, "xps.path_stroke_unsupported"),
          "stroked path is diagnosed");
    CHECK(report_has_code(report, "xps.element_unsupported"),
          "Polygon element is diagnosed");
    CHECK(qw_report_warning_count(report) == 3u, "exactly three unsupported items reported");
    CHECK(count_type(snapshot, ids->issue) == 3u, "all three issues persisted in QWIR");
    CHECK(count_type(snapshot, ids->rect_fill) == 1u,
          "only the supported solid rectangle produces a draw");
    CHECK(count_type(snapshot, ids->glyph_draw) == 1u,
          "supported glyph beside unsupported siblings is retained");
    page = page_with_order(snapshot, ids, 0u);
    rect = nth_of_type(snapshot, ids->rect_fill, 0u);
    glyph = nth_of_type(snapshot, ids->glyph_draw, 0u);
    value = prop(snapshot, rect, "order");
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == 1,
          "skipped visuals do not consume paint order");
    value = prop(snapshot, rect, "x");
    CHECK(value.kind == QWIR_VALUE_LENGTH && near(value.as.number, 150.0),
          "supported rectangle keeps its x coordinate");
    value = prop(snapshot, glyph, "order");
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == 0,
          "glyph precedes supported rectangle in document paint order");
    value = prop(snapshot, page, "xml");
    CHECK(bytes_contain(&value, "RenderTransform=\"0,1,-1,0,100,0\"") &&
              bytes_contain(&value, "<Polygon") &&
              bytes_contain(&value, "Stroke=\"#000000\""),
          "raw FixedPage XML preserves every unsupported construct");
    CHECK(prop(snapshot, nth_of_type(snapshot, ids->issue, 0u), "page").as.object == page,
          "issues anchor to page source");
    qw_report_reset(report);
    CHECK(qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report) ==
              QW_STATUS_OK && graphics != NULL,
          "supported subset projects beside persisted issues");
    CHECK(graphics != NULL && qgr_display_list_command_count(graphics) == 2u,
          "only the blue rectangle reaches Graphics");
    CHECK(report_has_code(report, "xps.transform_unsupported") &&
              report_has_code(report, "xps.path_stroke_unsupported") &&
              report_has_code(report, "xps.element_unsupported") &&
              report_has_code(report, "xps.glyphs_not_projected"),
          "projection re-reports stored issues and adds glyph warning");
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
}

static void test_invalid_and_allocation_failures(QwirContext *context,
                                                 const QwirXpsDialectIds *ids) {
    static const uint8_t garbage[24] = {
        0x50u, 0x4bu, 0x03u, 0x04u, 0xffu, 0x00u, 0x11u, 0x22u
    };
    QwirSnapshot *sentinel = (QwirSnapshot *)(uintptr_t)1u;
    QwirStatus status;
    size_t size = 0u;
    uint8_t *sample = read_file("sample.xps", &size);
    uint64_t outstanding_before = 0u, outstanding_after = 0u;
    QwirMemoryStats stats;
    int failed = 0, recovered = 0;
    uint64_t nth;

    status = qwir_xps_import_qwir(NULL, ids, garbage, sizeof(garbage), &sentinel, NULL);
    CHECK(status == QWIR_E_INVALID_ARGUMENT && sentinel == NULL,
          "NULL context is rejected and out is cleared");
    sentinel = (QwirSnapshot *)(uintptr_t)1u;
    status = qwir_xps_import_qwir(context, ids, garbage, sizeof(garbage), &sentinel, NULL);
    CHECK(status != QWIR_OK && sentinel == NULL,
          "garbage package returns an error and publishes no snapshot");
    if (sample == NULL) return;
    CHECK(qwir_context_memory(context, &stats) == QWIR_OK, "memory stats read");
    outstanding_before = stats.outstanding_bytes;
    for (nth = 1u; nth <= 512u; ++nth) {
        QwirSnapshot *partial = (QwirSnapshot *)(uintptr_t)1u;
        CHECK(qwir_context_inject_allocation_failure(context, nth) == QWIR_OK,
              "allocation failure injection arms");
        status = qwir_xps_import_qwir(context, ids, sample, size, &partial, NULL);
        CHECK(qwir_context_inject_allocation_failure(context, 0u) == QWIR_OK,
              "allocation failure injection cancels");
        if (status == QWIR_OK) {
            CHECK(partial != NULL, "uninjected import publishes snapshot");
            if (partial != NULL) qwir_snapshot_release(partial);
            recovered = 1;
            break;
        }
        ++failed;
        if (partial != NULL) {
            CHECK(0, "failed import must clear out_snapshot");
            break;
        }
    }
    CHECK(failed >= 5 && recovered,
          "injected allocation failures abort atomically and later import succeeds");
    {
        QwirSnapshot *normal = NULL;
        CHECK(qwir_xps_import_qwir(context, ids, sample, size, &normal, NULL) == QWIR_OK &&
                  normal != NULL,
              "import works after all injected failures");
        if (normal != NULL) qwir_snapshot_release(normal);
    }
    free(sample);
    CHECK(qwir_context_memory(context, &stats) == QWIR_OK, "memory stats after failures");
    outstanding_after = stats.outstanding_bytes;
    CHECK(outstanding_after == outstanding_before,
          "all managed allocations return to the pre-test baseline");
}

static void test_properties(QwirContext *context, const QwirXpsDialectIds *ids) {
    QwirSnapshot *first = NULL, *again = NULL;
    uint8_t *data = NULL;
    size_t size = 0u;
    QwirValue original, restored;
    if (!load_ok(context, ids, "m5_properties.xps", NULL, &first)) return;
    original = prop(first, page_with_order(first, ids, 0), "core_properties_xml");
    CHECK(bytes_contain(&original, "Paper &amp; Ink"), "OPC title imported");
    CHECK(qwir_xps_export_qwir(first, ids, &data, &size) == QWIR_OK &&
          qwir_xps_import_qwir(context, ids, data, size, &again, NULL) == QWIR_OK,
          "core properties relationship survives export");
    if (again) {
        restored = prop(again, page_with_order(again, ids, 0), "core_properties_xml");
        CHECK(original.kind == QWIR_VALUE_BYTES && restored.kind == QWIR_VALUE_BYTES &&
              original.as.bytes.size == restored.as.bytes.size &&
              !memcmp(original.as.bytes.data, restored.as.bytes.data, original.as.bytes.size),
              "core properties XML round-trips byte for byte");
        qwir_snapshot_release(again);
    }
    qwir_xps_export_free(data);
    qwir_snapshot_release(first);
}

int main(void) {
    QwirContext *context = NULL;
    QwirXpsDialectIds ids = QWIR_XPS_DIALECT_IDS_INIT;
    QwirXpsDialectIds first_ids;
    CHECK(qwir_xps_register_dialect(NULL, &ids) == QWIR_E_INVALID_ARGUMENT &&
              ids.page == QWIR_TYPE_ID_NONE, "NULL context rejected");
    CHECK(qwir_context_create(NULL, &context) == QWIR_OK && context != NULL,
          "IR context creates");
    if (context == NULL) return 1;
    {
        QwirStatus registered = qwir_xps_register_dialect(context, &ids);
        if (registered != QWIR_OK) {
            const QwirDiagnostic *diagnostic = qwir_context_diagnostic(context);
            fprintf(stderr, "xps_qwir_test: register status=%d diagnostic=%s\n",
                    (int)registered,
                    diagnostic != NULL && diagnostic->message != NULL
                        ? diagnostic->message : "(none)");
        }
        CHECK(registered == QWIR_OK &&
              ids.page != QWIR_TYPE_ID_NONE && ids.font != QWIR_TYPE_ID_NONE &&
              ids.issue != QWIR_TYPE_ID_NONE,
              "XPS dialect registers");
    }
    first_ids = ids;
    CHECK(qwir_xps_register_dialect(context, &ids) == QWIR_E_DUPLICATE &&
              ids.page == QWIR_TYPE_ID_NONE, "duplicate registration rejected");
    ids = first_ids;
    CHECK(qwrender_backend_available() == 0, "Render has no implicit backend");
    test_properties(context, &ids);
    test_legacy_sample(context, &ids);
    test_legacy_image_fixture(context, &ids);
    test_glyph_font(context, &ids);
    test_order_and_units(context, &ids);
    test_unicode(context, &ids);
    test_brush_clip(context, &ids);
    test_shared(context, &ids);
    test_transform(context, &ids);
    test_missing(context, &ids);
    test_unsupported_preserved(context, &ids);
    test_invalid_and_allocation_failures(context, &ids);
    qwir_context_release(context);
    printf("xps_qwir_test: checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
