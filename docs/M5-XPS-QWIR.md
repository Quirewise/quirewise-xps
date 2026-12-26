# M5 XPS interchange and generic rendering slice

Status: experimental M5 candidate surface, **OFF by default**. The released
`Quirewise::Xps` provider, header `quirewise/xps/xps.h`, package config and
legacy Test `quirewise_xps` are unchanged. Build
`-DQUIREWISE_XPS_BUILD_QWIR=ON` to enable the separate
`Quirewise::XpsQwir` target and install `quirewise/xps/xps_ir.h`.

## What the optional target owns

`Quirewise::XpsQwir` owns the XPS package reader for the new path, the
`org.quirewise.xps` QWIR dialect and the projection into device-independent
`QgrDisplayList` commands. It never includes a PDF header or links PDF/SDK
targets. XPS is an OPC ZIP package: the root `fixedrepresentation`
relationship selects the FixedDocumentSequence; its `DocumentReference`
elements select FixedDocuments in order; each FixedDocument's `PageContent`
elements select FixedPages in document order. ZIP central-directory order is
not page order, and unreferenced `.fpage` entries are not pages.

All public entry points are in `include/quirewise/xps/xps_ir.h`:

- `qwir_xps_register_dialect` defines six custom types on a `QwirContext`
  (`Page`, `Image`, `RectFill`, `ImageDraw`, `GlyphDraw`, `Issue`). It is
  idempotence-free like other IR registration: a second call returns
  `QWIR_E_DUPLICATE`. The returned ids are context-local.
- `qwir_xps_import_qwir` reads one complete package from caller memory into a
  new QWIR snapshot, normally revision 2. Raw part bytes are copied into IR
  values/blocks; the caller need not keep the package buffer afterward.
  Inputs and outputs are single-threaded with the owning context.
- `qwir_xps_page_to_graphics` projects one `Page.order` value to a fresh
  finished `QgrDisplayList`; the caller destroys it with
  `qgr_display_list_destroy`. Image payloads are copied into Graphics
  resources. The target uses only public IR, Graphics, Core and Types APIs.

The consumer registers any `QwRenderBackend` it owns and calls
`qwrender_graphics`. Render's scheduler, clipping/save-restore ordering and
frame ownership are independent of PDF and the PDF SDK.

## Units and geometry contract

XPS layout values are device-independent pixels (1/96 inch). QWIR length
properties are canonical points. Import multiplies every finite positive XPS
dimension, origin, font em size, rectangle, viewport and axis-aligned
translation by exactly `0.75` points per DIP. QWIR stores page-space,
top-left-origin, y-down coordinates after resolving supported transforms.

The supported transform subset is a numeric axis-aligned positive scale plus
translation matrix `m11,m12,m21,m22,offsetX,offsetY` with `m12=m21=0`,
`m11>0`, `m22>0`, and the equivalent `translate(...)`/`scale(...)` functions.
Canvas transforms compose parent-before-child. Clip rectangles are transformed
with the Canvas and intersected with ancestor clips. Rotation, shear, negative
or singular scales, non-rectangular clips, and unsupported geometry are
diagnosed and that visual subtree is skipped rather than drawn incorrectly.

`GlyphDraw.x/y` is the transformed glyph run origin in points;
`font_size` is the transformed `FontRenderingEmSize` in points. Unicode
`UnicodeString` bytes, including combining marks and non-BMP scalars, are
retained verbatim in QWIR. `GlyphDraw` currently records positions and text;
the projected Graphics list does not synthesize outlines. Projection emits an
`xps.glyphs_not_projected` warning for each retained glyph and still emits
the supported rectangle/image commands on that page.

## Resource identity, edits and persistence

One `Image` object exists per distinct normalized OPC `ImageSource` part used
by the package. Repeated references, including separate uses of a
`FixedPage.Resources`/`ResourceDictionary` `ImageBrush` via
`{StaticResource key}`, reference that same QWIR object. The `ImageDraw`
objects keep independent placement rectangles and opacity. Projection adds
one Graphics image resource per QWIR `Image` object and both draw commands
address the same index. Equal bytes in two distinct QWIR objects are not
merged.

Every QWIR snapshots API is immutable. An edit is a
`qwir_txn_begin(context, old, &txn)` transaction; changing one
`ImageDraw.image` property to another `Image` object and committing publishes
a new snapshot while the old snapshot keeps its properties, resource identity
and pixels. Selecting the retained old snapshot is the undo path at this API
level. Saving with `qwir_binary_encode`/`qwir_text_encode` and reopening with
`qwir_binary_decode`/`qwir_text_decode` (with the dialect registered on the
decode context) reconstructs the same graph and renders byte-identical
frames. QWB preserves revision; QWIR text prototype reopens as its documented
text revision.

## Diagnostics and unsupported content

Recoverable unsupported/missing conditions do not fail the whole import.
They are stored as `Issue` objects anchored to the affected Page and added as
`QwReport` warnings when a report is supplied. Existing Page `xml` bytes
always retain the original FixedPage markup, including unsupported elements,
transforms, strokes and brushes. Unsupported visual nodes create no draw and
do not consume paint order. `ImageDraw.x/y/width/height` remains the full
transformed brush viewport; `clip_*` is the intersection with filled path
bounds, viewport and ancestor clips, so a partially visible brush is cropped,
not resampled into the smaller clip rectangle.

Codes currently emitted:

| Code | Meaning |
|---|---|
| `xps.page_missing` | referenced `PageContent` part absent; placeholder Page `present=false` |
| `xps.page_unreadable` | referenced part cannot be read, parsed or is not `FixedPage` |
| `xps.image_missing` | normalized `ImageSource` part absent |
| `xps.image_unreadable` | present image part cannot be read or is empty |
| `xps.transform_unsupported` | transform outside positive axis-aligned scale/translate |
| `xps.clip_unsupported` | Canvas.Clip is not a positive RectangleGeometry |
| `xps.path_geometry_unsupported` | PathGeometry is not a closed axis-aligned rectangle |
| `xps.path_paint_unsupported` | path has no supported fill |
| `xps.path_stroke_unsupported` | stroked path is outside the slice; path not drawn |
| `xps.fill_unsupported` | fill value/brush is outside the solid/ImageBrush subset |
| `xps.brush_unsupported` | missing source, unsupported Viewbox/Viewport or opacity |
| `xps.resource_missing` | StaticResource key has no dictionary entry |
| `xps.glyphs_unsupported` / `xps.glyphs_not_projected` | invalid glyph record at import / no outline program at projection |
| `xps.element_unsupported` | unrecognized visual element, subtree not imported |

Malformed OPC/ZIP/XML roots, missing sequence/fixed document, or a package
with no pages return an IR error and publish no snapshot. A missing referenced
page rather than an entirely missing document is recoverable and preserved as
a placeholder. Projecting a placeholder Page returns `ERR_FORMAT`; it is never
presented as a blank successful page.

## Not yet in this slice

Out of scope for this candidate: XPS package writeback, stroke/fill rules for
non-rectangular and curved paths, matrix contents for JPEG/TIFF/WDP image
codecs, tiling/cropped Viewbox, nested Canvas resources, glyph outline
generation, soft masks/transparency groups and signing. The legacy default
provider is intentionally not redirected to this slice until M5 acceptance.
