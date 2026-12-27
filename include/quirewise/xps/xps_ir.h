/*
 * Quirewise::Xps - optional M5 XPS QWIR dialect and Graphics projection.
 *
 * This header is built only with QUIREWISE_XPS_BUILD_QWIR=ON as the separate
 * target Quirewise::XpsQwir.  The default legacy XPS provider, its exports
 * and its build remain unchanged while the M5 candidate is under evaluation.
 *
 * Dialect: org.quirewise.xps version 1, host module "xps".
 *
 * All non-resource objects use module "xps".  All properties below are
 * required.  Lengths are points and synthetic floats are dimensionless.
 *
 *   Page (OBJECT)       width,height Length; order Int; source String;
 *                       present Bool; xml Bytes; optional core_properties_xml Bytes
 *   Image (RESOURCE)    media_type String; data Bytes; source String
 *   Font (RESOURCE)     media_type String; data Bytes; source String
 *   RectFill (OBJECT)   page ObjectRef Page; order Int; x,y,width,height
 *                       Length; r,g,b,alpha Float; optional clip_x,clip_y,
 *                       clip_width,clip_height Length (all four or none)
 *   ImageDraw (OBJECT)  page ObjectRef Page; order Int; image ObjectRef Image;
 *                       x,y,width,height Length; opacity Float; optional
 *                       clip_* Length (all four or none)
 *   GlyphDraw (OBJECT)  page ObjectRef Page; optional font ObjectRef Font;
 *                       order Int; x,y Length;
 *                       font_size Length; text String; font_uri String;
 *                       r,g,b,alpha Float; optional clip_* Length
 *   Issue (OBJECT)      page ObjectRef Page; order Int; code String;
 *                       detail String; part String; severity String
 *
 * Coordinates are in the XPS top-left page space after supported axis-aligned
 * transforms, in points (1/96 inch = 0.75 pt).  A clip rectangle is already
 * intersected with ancestor clips.  ImageDraw destination x/y/width/height is
 * the transformed ImageBrush viewport; its clip is the intersection of the
 * filled path bounds, the viewport and ancestor clips, so clipping never
 * stretches image samples.  `order` is the zero-based paint order within a
 * page for draws and diagnostics; Image resources and Page order are
 * package-global.  Image object identity is the resource identity: two draws
 * referring to the same Image object share one resource, while equal payload
 * bytes never merge distinct objects.
 *
 * `present` is false only for a PageContent reference whose part is missing
 * or unreadable; such a placeholder retains the referenced part and declared
 * size, carries no draws, and has at least one Issue.  `xml` holds the raw
 * compressed-part bytes as decoded, including unsupported markup.
 *
 * An internal OPC core properties relationship is stored once, on the first
 * imported Page. The XML survives page reordering and is written unchanged to
 * /docProps/core.xml. When deleting its owning Page, move the property to
 * another Page to keep it. Duplicate owners or invalid core XML are rejected.
 *
 * Compatibility: earlier version-1 readers do not know core_properties_xml
 * and reject snapshots containing it with QWIR_E_NOT_FOUND. Use XPS as the
 * interchange format with those readers and keep the original package. A
 * snapshot without the optional property remains compatible both ways.
 *
 * Supported import subset: OPC root fixedrepresentation -> fdseq
 * DocumentReference -> fdoc PageContent order -> fpage; Glyphs text runs
 * (an embedded plain `.ttf` FontUri becomes a Font resource and optional
 * GlyphDraw.font reference; missing parts are diagnosed);
 * solid Path fills and ImageBrush fills whose PathGeometry is an axis-aligned
 * rectangle; ImageBrush ImageSource and inline/resource-dictionary
 * StaticResource references; Canvas RenderTransform composed of scale and
 * translate only; Canvas.Clip RectangleGeometry; and a rectangular viewport.
 * Unsupported visual nodes, transforms, clips, geometry and missing parts are
 * never silently discarded: the page raw XML is retained and an Issue object
 * (and a QwReport warning when requested) is emitted.  Unsupported visuals
 * do not produce draws.  Malformed package/XML structure returns an error
 * with no snapshot.
 *
 * `qwir_xps_page_to_graphics` projects a Page to a finished QgrDisplayList
 * using only public IR, Graphics and Font APIs.  RectFills become transformed RECT
 * + FILL commands; ImageDraws become shared DRAW_IMAGE commands; clips use
 * SAVE + RECT + CLIP + RESTORE.  A GlyphDraw with a Font resource containing
 * a plain TrueType sfnt becomes one DRAW_GLYPHS run with real quadratic
 * contour segments and one placed glyph per Unicode scalar; glyph advances
 * use the font's hmtx values.  GlyphDraws without an embedded
 * plain TrueType font, or with a malformed/unsupported font, are diagnosed
 * with `xps.glyphs_not_projected` and omitted from the display list while
 * their text and positions remain in QWIR.  Complex shaping, XPS Indices/
 * AdvanceWidths, CFF/Type1 and obfuscated `.odttf` fonts are outside this
 * slice and never silently substituted.  A missing Page returns ERR_FORMAT.  The
 * caller owns the finished list and destroys it with qgr_display_list_destroy.
 */
#ifndef QUIREWISE_XPS_XPS_IR_H
#define QUIREWISE_XPS_XPS_IR_H

#include "quirewise/core/report.h"
#include "quirewise/graphics/display_list.h"
#include "quirewise/ir/ir.h"

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(QUIREWISE_XPS_IR_SHARED)
#  if defined(QUIREWISE_XPS_IR_EXPORTS)
#    define QWXPS_IR_API __declspec(dllexport)
#  else
#    define QWXPS_IR_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && defined(QUIREWISE_XPS_IR_SHARED)
#  define QWXPS_IR_API __attribute__((visibility("default")))
#else
#  define QWXPS_IR_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define QWIR_XPS_DIALECT_NAMESPACE "org.quirewise.xps"
#define QWIR_XPS_DIALECT_VERSION 1u
#define QWIR_XPS_HOST_MODULE "xps"

typedef struct QwirXpsDialectIds {
    QwirTypeId page;
    QwirTypeId image;
    QwirTypeId font;
    QwirTypeId rect_fill;
    QwirTypeId image_draw;
    QwirTypeId glyph_draw;
    QwirTypeId issue;
} QwirXpsDialectIds;

#define QWIR_XPS_DIALECT_IDS_INIT { 0u, 0u, 0u, 0u, 0u, 0u, 0u }

/*
 * Defines the seven dialect types in the order Page, Image, Font, RectFill,
 * ImageDraw, GlyphDraw, Issue.  Returns QWIR_E_DUPLICATE if already defined;
 * out_ids is zeroed on every failure.  No allocation remains owned by Xps.
 */
QWXPS_IR_API QwirStatus qwir_xps_register_dialect(
    QwirContext *context, QwirXpsDialectIds *out_ids);

/*
 * Imports one complete XPS package held in memory.  The caller must register
 * the dialect on `context` and pass the returned ids.  On success
 * *out_snapshot owns one reference to a revision-2 snapshot containing the
 * package model; the caller releases it with qwir_snapshot_release.  On every
 * failure *out_snapshot is NULL and no snapshot/transaction remains active.
 * `report` is optional; non-fatal unsupported/missing-part issues are added
 * as warnings with codes starting "xps." and also stored as Issue objects.
 * Recoverable issues do not make the import fail.
 */
QWXPS_IR_API QwirStatus qwir_xps_import_qwir(
    QwirContext *context, const QwirXpsDialectIds *ids,
    const uint8_t *data, size_t size, QwirSnapshot **out_snapshot,
    QwReport *report);

/*
 * Projects one zero-based Page order in document order into a finished
 * QgrDisplayList.  `page_index` is the Page.order value (0..page_count-1),
 * not an index into the snapshot's object table.  Output is NULL on failure.
 * Only a missing (`present=false`) or malformed Page fails; unsupported
 * GlyphDraws and per-page Issues are reported as warnings on `report` while
 * supported draws are still emitted.  The returned list has caller
 * ownership; its image resources are deep copies of the snapshot payloads.
 */
QWXPS_IR_API QwStatus qwir_xps_page_to_graphics(
    const QwirSnapshot *snapshot, const QwirXpsDialectIds *ids,
    uint32_t page_index, QgrDisplayList **out_graphics, QwReport *report);

/*
 * Rebuilds a self-contained XPS OPC package from a QWIR snapshot produced or
 * edited in this dialect. Supported export model: present pages with
 * contiguous order 0..N-1 and no Issue objects (an Issue marks content this
 * slice cannot faithfully rewrite, so export refuses with QWIR_E_UNSUPPORTED
 * rather than dropping it). RectFill, ImageDraw and GlyphDraw are emitted in
 * ascending order; clip_* becomes Canvas.Clip RectangleGeometry; page-space
 * point geometry is converted back to 96-DPI XPS DIP. Image and Font payloads
 * are written once per referenced resource object. Deterministic stored ZIP
 * entries use fixed metadata, so unchanged snapshots export byte-identically.
 * The output is allocated by malloc and released with qwir_xps_export_free.
 * On any failure *out_data is NULL and *out_size is 0.
 */
QWXPS_IR_API QwirStatus qwir_xps_export_qwir(
    const QwirSnapshot *snapshot, const QwirXpsDialectIds *ids,
    uint8_t **out_data, size_t *out_size);
QWXPS_IR_API void qwir_xps_export_free(uint8_t *data);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_XPS_XPS_IR_H */
