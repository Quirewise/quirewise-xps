/*
 * Independent C11 M5 consumer: QWIR -> XPS projection -> Graphics -> Render.
 * It links no PDF or SDK library.  The small software backend below is test
 * infrastructure for full-frame checks of the supported axis-aligned subset.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"
#include "quirewise/raster/raster.h"
#include "quirewise/render/render.h"
#include "quirewise/xps/xps_ir.h"

#ifndef QW_XPS_FIXTURE_DIR
#define QW_XPS_FIXTURE_DIR "tests/fixtures"
#endif

static int checks;
static int failures;
static uint32_t snapshot_type_count(const QwirSnapshot *snapshot, QwirTypeId type);

#define CHECK(cond, message)                                                \
    do {                                                                    \
        ++checks;                                                           \
        if (!(cond)) {                                                      \
            ++failures;                                                     \
            fprintf(stderr, "xps_render_consumer: %s\n", message);         \
        }                                                                   \
    } while (0)

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

typedef struct DecodedPng {
    uint32_t width, height;
    uint8_t *rgba;
} DecodedPng;

static int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static int decode_png(const uint8_t *data, size_t size, DecodedPng *out) {
    static const uint8_t signature[8] = {
        0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au
    };
    QwBuffer compressed, inflated;
    QwError error;
    uint32_t width, height;
    size_t channels, stride, pos, i, y, x, bpp;
    uint8_t *rgba;
    uint32_t color_type;
    memset(out, 0, sizeof(*out));
    if (size < 33u || memcmp(data, signature, 8u) != 0) return 0;
    width = be32(data + 16u);
    height = be32(data + 20u);
    color_type = data[25];
    if (width == 0u || height == 0u || width > 4096u || height > 4096u ||
        data[24] != 8u || (color_type != 2u && color_type != 6u) ||
        data[28] != 0u) return 0;
    qw_buffer_init(&compressed);
    pos = 8u;
    while (pos + 12u <= size) {
        uint32_t length = be32(data + pos);
        if ((size_t)length > size - pos - 12u) {
            qw_buffer_free(&compressed);
            return 0;
        }
        if (memcmp(data + pos + 4u, "IHDR", 4u) == 0) {
            /* Header was already validated above. */
        } else if (memcmp(data + pos + 4u, "IDAT", 4u) == 0) {
            if (qw_buffer_append(&compressed, data + pos + 8u, length) != QW_STATUS_OK) {
                qw_buffer_free(&compressed);
                return 0;
            }
        } else if (memcmp(data + pos + 4u, "IEND", 4u) == 0) {
            break;
        }
        pos += (size_t)length + 12u;
    }
    if (compressed.size == 0u) {
        qw_buffer_free(&compressed);
        return 0;
    }
    qw_buffer_init(&inflated);
    qw_error_clear(&error);
    if (qw_inflate(compressed.data, compressed.size, 16u * 1024u * 1024u,
                   &inflated, &error) != QW_STATUS_OK) {
        qw_buffer_free(&compressed);
        qw_buffer_free(&inflated);
        return 0;
    }
    qw_buffer_free(&compressed);
    channels = color_type == 6u ? 4u : 3u;
    bpp = channels;
    stride = (size_t)width * channels + 1u;
    if (inflated.size != stride * (size_t)height) {
        qw_buffer_free(&inflated);
        return 0;
    }
    rgba = (uint8_t *)malloc((size_t)width * (size_t)height * 4u);
    if (rgba == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    for (y = 0u; y < (size_t)height; ++y) {
        uint8_t *row = inflated.data + y * stride;
        uint8_t filter = row[0];
        uint8_t *src = row + 1u;
        const uint8_t *prev = y > 0u ? inflated.data + (y - 1u) * stride + 1u : NULL;
        for (x = 0u; x < (size_t)width * channels; ++x) {
            int a = x >= bpp ? src[x - bpp] : 0;
            int b = prev != NULL ? prev[x] : 0;
            int c = prev != NULL && x >= bpp ? prev[x - bpp] : 0;
            int predictor;
            switch (filter) {
                case 0: predictor = 0; break;
                case 1: predictor = a; break;
                case 2: predictor = b; break;
                case 3: predictor = (a + b) / 2; break;
                case 4: predictor = paeth(a, b, c); break;
                default:
                    free(rgba);
                    qw_buffer_free(&inflated);
                    return 0;
            }
            src[x] = (uint8_t)((src[x] + predictor) & 0xFF);
        }
        for (x = 0u; x < (size_t)width; ++x) {
            uint8_t *dst = rgba + (y * (size_t)width + x) * 4u;
            if (channels == 4u) {
                memcpy(dst, src + x * 4u, 4u);
            } else {
                dst[0] = src[x * 3u];
                dst[1] = src[x * 3u + 1u];
                dst[2] = src[x * 3u + 2u];
                dst[3] = 255u;
            }
        }
    }
    qw_buffer_free(&inflated);
    out->width = width;
    out->height = height;
    out->rgba = rgba;
    (void)i;
    return 1;
}

typedef struct PixelCtx {
    const QgrDisplayList *graphics;
    int width, height;
    double scale, origin_x, origin_y;
    uint8_t *pixels;
    uint8_t *clip;
    uint8_t *saved_clip[64];
    int save_depth;
    QwrCoveragePoint *path;
    size_t path_count, path_capacity;
} PixelCtx;

static void pixel_dispose_ctx(PixelCtx *ctx) {
    int i;
    if (ctx == NULL) return;
    free(ctx->pixels);
    free(ctx->clip);
    for (i = 0; i < ctx->save_depth; ++i) free(ctx->saved_clip[i]);
    free(ctx->path);
    free(ctx);
}

static QwRenderStatus px_open(void *userdata, const QgrDisplayList *graphics,
                              const QwRenderRequest *request, void **out_ctx) {
    PixelCtx *ctx;
    size_t count, i;
    (void)userdata;
    if (out_ctx == NULL) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    *out_ctx = NULL;
    ctx = (PixelCtx *)calloc(1u, sizeof(*ctx));
    if (ctx == NULL) return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
    ctx->graphics = graphics;
    ctx->width = request->width;
    ctx->height = request->height;
    ctx->scale = request->scale;
    ctx->origin_x = request->origin_x;
    ctx->origin_y = request->origin_y;
    count = (size_t)ctx->width * (size_t)ctx->height;
    ctx->pixels = (uint8_t *)malloc(count * 4u);
    ctx->clip = (uint8_t *)malloc(count);
    if (ctx->pixels == NULL || ctx->clip == NULL) {
        pixel_dispose_ctx(ctx);
        return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0u; i < count; ++i) {
        ctx->pixels[i * 4u] = (uint8_t)(request->background & 0xFFu);
        ctx->pixels[i * 4u + 1u] = (uint8_t)((request->background >> 8) & 0xFFu);
        ctx->pixels[i * 4u + 2u] = (uint8_t)((request->background >> 16) & 0xFFu);
        ctx->pixels[i * 4u + 3u] = (uint8_t)((request->background >> 24) & 0xFFu);
        ctx->clip[i] = 255u;
    }
    *out_ctx = ctx;
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_finish(void *userdata, void *opaque, QwRenderFrame *out) {
    PixelCtx *ctx = (PixelCtx *)opaque;
    (void)userdata;
    if (ctx == NULL || out == NULL) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    out->pixels = ctx->pixels;
    ctx->pixels = NULL;
    out->width = ctx->width;
    out->height = ctx->height;
    out->bytes = (size_t)ctx->width * (size_t)ctx->height * 4u;
    pixel_dispose_ctx(ctx);
    return QW_RENDER_STATUS_OK;
}

static void px_dispose(void *userdata, void *opaque) {
    (void)userdata;
    pixel_dispose_ctx((PixelCtx *)opaque);
}

static int px_cancelled(void *userdata, void *opaque) {
    (void)userdata; (void)opaque;
    return 0;
}

static QwRenderStatus px_save(void *u, void *c) {
    PixelCtx *ctx = (PixelCtx *)c;
    size_t bytes;
    uint8_t *copy;
    (void)u;
    if (ctx == NULL || ctx->save_depth >= 64) return QW_RENDER_STATUS_ERR_RESOURCE_LIMIT;
    bytes = (size_t)ctx->width * (size_t)ctx->height;
    copy = (uint8_t *)malloc(bytes);
    if (copy == NULL) return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
    memcpy(copy, ctx->clip, bytes);
    ctx->saved_clip[ctx->save_depth++] = copy;
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_restore(void *u, void *c) {
    PixelCtx *ctx = (PixelCtx *)c;
    (void)u;
    if (ctx == NULL || ctx->save_depth <= 0) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    free(ctx->clip);
    ctx->clip = ctx->saved_clip[--ctx->save_depth];
    ctx->path_count = 0u;
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_path_append(PixelCtx *ctx, const QgrMatrix *m,
                                     double x, double y, int move) {
    double gx = m->a * x + m->c * y + m->e;
    double gy = m->b * x + m->d * y + m->f;
    double dx = (gx - ctx->origin_x) * ctx->scale;
    double dy = (ctx->origin_y - gy) * ctx->scale;
    if (ctx->path_count == ctx->path_capacity) {
        size_t grown = ctx->path_capacity == 0u ? 64u : ctx->path_capacity * 2u;
        QwrCoveragePoint *points = (QwrCoveragePoint *)realloc(
            ctx->path, grown * sizeof(*points));
        if (points == NULL) return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
        ctx->path = points;
        ctx->path_capacity = grown;
    }
    ctx->path[ctx->path_count].x = dx;
    ctx->path[ctx->path_count].y = dy;
    ctx->path[ctx->path_count].move = move;
    ++ctx->path_count;
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_move(void *u, void *c, const QgrMatrix *m, double x, double y) {
    (void)u; return px_path_append((PixelCtx *)c, m, x, y, 1);
}

static QwRenderStatus px_line(void *u, void *c, const QgrMatrix *m, double x, double y) {
    (void)u; return px_path_append((PixelCtx *)c, m, x, y, 0);
}

static QwRenderStatus px_unsupported3(void *u, void *c) {
    (void)u; (void)c; return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_reset_path(void *u, void *c) {
    PixelCtx *ctx = (PixelCtx *)c;
    (void)u;
    if (ctx == NULL) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    ctx->path_count = 0u;
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_stroke(void *u, void *c, const QgrMatrix *m,
                                double width, const double rgb[3], double alpha,
                                int blend_mode) {
    (void)u; (void)c; (void)m; (void)width; (void)rgb; (void)alpha;
    (void)blend_mode;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_draw_gradient(void *u, void *c, const QgrMatrix *m,
                                       const QgrGradientResource *g,
                                       double alpha, int blend_mode) {
    (void)u; (void)c; (void)m; (void)g; (void)alpha; (void)blend_mode;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_draw_mesh(void *u, void *c, const QgrMatrix *m,
                                   const QgrMeshResource *mesh, double alpha,
                                   int blend_mode) {
    (void)u; (void)c; (void)m; (void)mesh; (void)alpha; (void)blend_mode;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_group_begin(void *u, void *c, int isolated,
                                     int knockout, double fill_alpha,
                                     double stroke_alpha, int blend_mode) {
    (void)u; (void)c; (void)isolated; (void)knockout; (void)fill_alpha;
    (void)stroke_alpha; (void)blend_mode;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_mask_open(void *u, void *parent, void **out_mask) {
    (void)u; (void)parent;
    if (out_mask != NULL) *out_mask = NULL;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_mask_commit(void *u, void *parent, void *mask,
                                     int luminosity) {
    (void)u; (void)parent; (void)mask; (void)luminosity;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static void px_mask_abort(void *u, void *mask) {
    (void)u; (void)mask;
}

static QwRenderStatus px_curve(void *u, void *c, const QgrMatrix *m,
                               double x1, double y1, double x2, double y2,
                               double x3, double y3) {
    (void)u; (void)c; (void)m; (void)x1; (void)y1; (void)x2; (void)y2;
    (void)x3; (void)y3;
    return QW_RENDER_STATUS_ERR_UNSUPPORTED;
}

static QwRenderStatus px_rect(void *u, void *c, const QgrMatrix *m,
                              double x, double y, double width, double height) {
    PixelCtx *ctx = (PixelCtx *)c;
    QwRenderStatus status;
    (void)u;
    status = px_path_append(ctx, m, x, y, 1);
    if (status == QW_RENDER_STATUS_OK) status = px_path_append(ctx, m, x + width, y, 0);
    if (status == QW_RENDER_STATUS_OK) status = px_path_append(ctx, m, x + width, y + height, 0);
    if (status == QW_RENDER_STATUS_OK) status = px_path_append(ctx, m, x, y + height, 0);
    return status;
}

static uint8_t *px_coverage(PixelCtx *ctx, int rule) {
    size_t count = (size_t)ctx->width * (size_t)ctx->height;
    uint8_t *mask = (uint8_t *)calloc(count, 1u);
    QwrCoverageBounds bounds;
    if (mask == NULL) return NULL;
    if (ctx->path_count >= 3u &&
        !qwr_path_coverage(ctx->path, ctx->path_count, ctx->width, ctx->height,
                           rule == QGR_FILL_RULE_EVEN_ODD ? QWR_FILL_EVEN_ODD
                                                        : QWR_FILL_NON_ZERO,
                           mask, &bounds)) {
        free(mask);
        return NULL;
    }
    return mask;
}

static QwRenderStatus px_fill(void *u, void *c, const QgrMatrix *m, int rule,
                              const double rgb[3], double alpha, int blend_mode) {
    PixelCtx *ctx = (PixelCtx *)c;
    uint8_t *mask;
    size_t count = (size_t)ctx->width * (size_t)ctx->height, i;
    (void)u; (void)m;
    if (blend_mode != QGR_BLEND_NORMAL || !isfinite(alpha) ||
        alpha < 0.0 || alpha > 1.0) return QW_RENDER_STATUS_ERR_UNSUPPORTED;
    mask = px_coverage(ctx, rule);
    if (mask == NULL) return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
    for (i = 0u; i < count; ++i) {
        int cov;
        if (mask[i] == 0u || ctx->clip[i] == 0u) continue;
        cov = (int)(((unsigned)mask[i] * ctx->clip[i] + 127u) / 255u);
        cov = (int)((double)cov * alpha + 0.5);
        if (cov > 0) (void)qwr_blend_rgba8_inline(ctx->pixels + i * 4u, rgb, cov);
    }
    free(mask);
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_clip(void *u, void *c, const QgrMatrix *m, int rule) {
    PixelCtx *ctx = (PixelCtx *)c;
    uint8_t *mask;
    size_t count = (size_t)ctx->width * (size_t)ctx->height, i;
    (void)u; (void)m;
    mask = px_coverage(ctx, rule);
    if (mask == NULL) return QW_RENDER_STATUS_ERR_OUT_OF_MEMORY;
    for (i = 0u; i < count; ++i) {
        ctx->clip[i] = (uint8_t)(((unsigned)ctx->clip[i] * mask[i] + 127u) / 255u);
    }
    free(mask);
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_draw_image(void *u, void *c, const QgrMatrix *m,
                                    uint32_t image_index, double x, double y,
                                    double width, double height, double alpha,
                                    int blend_mode) {
    PixelCtx *ctx = (PixelCtx *)c;
    const QgrImageResource *resource;
    DecodedPng png;
    double ax, ay, bx, by, dx0, dy0, dx1, dy1;
    int py;
    (void)u;
    if (blend_mode != QGR_BLEND_NORMAL || !isfinite(alpha) ||
        alpha < 0.0 || alpha > 1.0) return QW_RENDER_STATUS_ERR_UNSUPPORTED;
    resource = qgr_display_list_image_at(ctx->graphics, image_index);
    if (resource == NULL || !decode_png(resource->data, resource->size, &png)) {
        return QW_RENDER_STATUS_ERR_UNSUPPORTED;
    }
    {
        double gx = m->a * x + m->c * y + m->e;
        double gy = m->b * x + m->d * y + m->f;
        double gx2 = m->a * (x + width) + m->c * (y + height) + m->e;
        double gy2 = m->b * (x + width) + m->d * (y + height) + m->f;
        ax = (gx - ctx->origin_x) * ctx->scale;
        ay = (ctx->origin_y - gy) * ctx->scale;
        bx = (gx2 - ctx->origin_x) * ctx->scale;
        by = (ctx->origin_y - gy2) * ctx->scale;
        dx0 = ax < bx ? ax : bx;
        dx1 = ax > bx ? ax : bx;
        dy0 = ay < by ? ay : by;
        dy1 = ay > by ? ay : by;
    }
    for (py = 0; py < ctx->height; ++py) {
        double cy = py + 0.5;
        int px;
        if (cy < dy0 || cy >= dy1) continue;
        for (px = 0; px < ctx->width; ++px) {
            double cx = px + 0.5;
            size_t idx = (size_t)py * (size_t)ctx->width + (size_t)px;
            double u_norm, v_norm;
            uint32_t sx, sy;
            const uint8_t *sample;
            double rgb[3];
            int cov;
            if (cx < dx0 || cx >= dx1 || ctx->clip[idx] == 0u) continue;
            u_norm = (cx - dx0) / (dx1 - dx0);
            v_norm = (cy - dy0) / (dy1 - dy0);
            sx = (uint32_t)(u_norm * png.width);
            sy = (uint32_t)(v_norm * png.height);
            if (sx >= png.width) sx = png.width - 1u;
            if (sy >= png.height) sy = png.height - 1u;
            sample = png.rgba + ((size_t)sy * png.width + sx) * 4u;
            cov = (int)((double)ctx->clip[idx] * alpha * (double)sample[3] / 255.0 + 0.5);
            if (cov <= 0) continue;
            rgb[0] = sample[0] / 255.0;
            rgb[1] = sample[1] / 255.0;
            rgb[2] = sample[2] / 255.0;
            (void)qwr_blend_rgba8_inline(ctx->pixels + idx * 4u, rgb, cov);
        }
    }
    free(png.rgba);
    return QW_RENDER_STATUS_OK;
}

static QwRenderStatus px_draw_glyphs(void *u, void *c, const QgrMatrix *m,
                                     const QgrGlyphRun *run) {
    PixelCtx *ctx = (PixelCtx *)c;
    size_t g, s;
    (void)u;
    if (run == NULL || run->paint_mode != QGR_TEXT_FILL ||
        run->blend_mode != QGR_BLEND_NORMAL || run->glyphs == NULL ||
        run->segments == NULL || run->glyph_count == 0u) {
        return QW_RENDER_STATUS_ERR_UNSUPPORTED;
    }
    ctx->path_count = 0u;
    for (g = 0u; g < run->glyph_count; ++g) {
        const QgrPlacedGlyph *placed = &run->glyphs[g];
        QgrMatrix p = placed->placement;
        QgrMatrix combined;
        double cur_x = 0.0, cur_y = 0.0;
        if (placed->segment_count == 0u ||
            placed->first_segment > run->segment_count ||
            placed->segment_count > run->segment_count - placed->first_segment) {
            return QW_RENDER_STATUS_ERR_UNSUPPORTED;
        }
        combined.a = m->a * p.a + m->c * p.b;
        combined.b = m->b * p.a + m->d * p.b;
        combined.c = m->a * p.c + m->c * p.d;
        combined.d = m->b * p.c + m->d * p.d;
        combined.e = m->a * p.e + m->c * p.f + m->e;
        combined.f = m->b * p.e + m->d * p.f + m->f;
        for (s = 0u; s < placed->segment_count; ++s) {
            const QgrGlyphSegment *segment =
                &run->segments[placed->first_segment + s];
            QwRenderStatus status;
            if (segment->verb == QGR_GLYPH_MOVE) {
                status = px_path_append(ctx, &combined, segment->xy[0],
                                        segment->xy[1], 1);
                if (status != QW_RENDER_STATUS_OK) return status;
                cur_x = segment->xy[0];
                cur_y = segment->xy[1];
            } else if (segment->verb == QGR_GLYPH_LINE) {
                status = px_path_append(ctx, &combined, segment->xy[0],
                                        segment->xy[1], 0);
                if (status != QW_RENDER_STATUS_OK) return status;
                cur_x = segment->xy[0];
                cur_y = segment->xy[1];
            } else if (segment->verb == QGR_GLYPH_QUAD) {
                int step;
                for (step = 1; step <= 12; ++step) {
                    double t = step / 12.0, omt = 1.0 - t;
                    double qx = omt * omt * cur_x +
                                2.0 * omt * t * segment->xy[0] +
                                t * t * segment->xy[2];
                    double qy = omt * omt * cur_y +
                                2.0 * omt * t * segment->xy[1] +
                                t * t * segment->xy[3];
                    status = px_path_append(ctx, &combined, qx, qy, 0);
                    if (status != QW_RENDER_STATUS_OK) return status;
                }
                cur_x = segment->xy[2];
                cur_y = segment->xy[3];
            } else if (segment->verb == QGR_GLYPH_CLOSE) {
                /* qwr_path_coverage closes each subpath at the next move/end. */
            } else {
                return QW_RENDER_STATUS_ERR_UNSUPPORTED;
            }
        }
    }
    {
        QwRenderStatus status = px_fill(u, ctx, m, QGR_FILL_RULE_NONZERO,
                                        run->fill, run->fill_alpha,
                                        run->blend_mode);
        ctx->path_count = 0u;
        return status;
    }
}

static const QwRenderGlyphBackend consumer_backend = {
    {
    (size_t)sizeof(QwRenderGlyphBackend),
    QW_RENDER_GLYPH_BACKEND_ABI_VERSION,
    0x58505335u,
    "xps-m5-software",
    1u,
    1u,
    NULL,
    px_open, px_finish, px_dispose, px_cancelled,
    px_save, px_restore,
    px_move, px_line, px_curve, px_unsupported3,
    px_rect, px_fill, px_stroke, px_clip, px_reset_path,
    px_draw_image, px_draw_gradient, px_draw_mesh,
    px_group_begin, px_unsupported3,
    px_mask_open, px_mask_commit, px_mask_abort
    },
    px_draw_glyphs
};

static uint8_t *read_file(const char *name, size_t *out_size) {
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;
    snprintf(path, sizeof(path), "%s/%s", QW_XPS_FIXTURE_DIR, name);
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0L, SEEK_END) != 0) return NULL;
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

static QwirSnapshot *import_fixture(QwirContext *ctx, const QwirXpsDialectIds *ids,
                                    const char *name, QwReport *report) {
    size_t size = 0u;
    uint8_t *data = read_file(name, &size);
    QwirSnapshot *snapshot = NULL;
    if (data == NULL) return NULL;
    CHECK(qwir_xps_import_qwir(ctx, ids, data, size, &snapshot, report) == QWIR_OK,
          "fixture imports for rendering");
    free(data);
    return snapshot;
}

static int pixel_is(const QwRenderFrame *frame, int x, int y,
                    int r, int g, int b, int a) {
    const uint8_t *p;
    if (x < 0 || y < 0 || x >= frame->width || y >= frame->height) return 0;
    p = frame->pixels + ((size_t)y * (size_t)frame->width + (size_t)x) * 4u;
    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

static QwRenderStatus render_fixture(QwirContext *ctx, const QwirXpsDialectIds *ids,
                                     const char *name, uint32_t page, int width,
                                     int height, double origin_y,
                                     QwRenderFrame *frame, QwReport *report) {
    QwirSnapshot *snapshot = import_fixture(ctx, ids, name, report);
    QgrDisplayList *graphics = NULL;
    QwRenderRequest request;
    QwRenderStatus status;
    if (snapshot == NULL) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    qw_report_reset(report);
    CHECK(qwir_xps_page_to_graphics(snapshot, ids, page, &graphics, report) ==
              QW_STATUS_OK && graphics != NULL,
          "fixture projects to a finished list");
    qwrender_request_init(&request);
    request.width = width;
    request.height = height;
    request.scale = 96.0 / 72.0;
    request.origin_x = 0.0;
    request.origin_y = origin_y;
    status = graphics == NULL ? QW_RENDER_STATUS_ERR_INVALID_ARGUMENT
                              : qwrender_graphics(graphics, &request, frame);
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    return status;
}

static QwRenderStatus render_snapshot(const QwirSnapshot *snapshot,
                                      const QwirXpsDialectIds *ids,
                                      int width, int height, double origin_y,
                                      QwRenderFrame *frame, QwReport *report) {
    QgrDisplayList *graphics = NULL;
    QwRenderRequest request;
    QwStatus projection;
    QwRenderStatus status;
    qw_report_reset(report);
    projection = qwir_xps_page_to_graphics(snapshot, ids, 0u, &graphics, report);
    CHECK(projection == QW_STATUS_OK && graphics != NULL,
          "snapshot projects for render");
    if (projection != QW_STATUS_OK || graphics == NULL) return QW_RENDER_STATUS_ERR_INVALID_ARGUMENT;
    qwrender_request_init(&request);
    request.width = width;
    request.height = height;
    request.scale = 96.0 / 72.0;
    request.origin_x = 0.0;
    request.origin_y = origin_y;
    status = qwrender_graphics(graphics, &request, frame);
    qgr_display_list_destroy(graphics);
    return status;
}

static void test_transform_frame(QwirContext *ctx, const QwirXpsDialectIds *ids,
                                 QwReport *report) {
    QwRenderFrame frame;
    QwRenderStatus status = render_fixture(ctx, ids, "m5_transform.xps", 0u,
                                           400, 300, 225.0, &frame, report);
    int x, y, bad = 0;
    if (status != QW_RENDER_STATUS_OK) fprintf(stderr, "xps_render_consumer: transform render status=%d\n", (int)status);
    CHECK(status == QW_RENDER_STATUS_OK, "transformed/clipped page renders");
    if (status != QW_RENDER_STATUS_OK) return;
    CHECK(frame.width == 400 && frame.height == 300 && frame.bytes == 400u * 300u * 4u,
          "full frame dimensions and byte count");
    CHECK(frame.ops_applied == 7u && frame.ops_skipped == 0u &&
              frame.backend_id == 0x58505335u &&
              strcmp(frame.backend_name, "xps-m5-software") == 0,
          "Render dispatched all seven commands to the independent backend");
    for (y = 0; y < 300; ++y) {
        for (x = 0; x < 400; ++x) {
            int blue = x >= 80 && x < 410 && y >= 55 && y < 265;
            if (!pixel_is(&frame, x, y, blue ? 51 : 255, blue ? 102 : 255,
                          blue ? 204 : 255, 255)) ++bad;
        }
    }
    CHECK(bad == 0, "every pixel is white outside the clipped transformed fill");
    if (bad != 0) fprintf(stderr, "xps_render_consumer: transform bad pixels=%d\n", bad);
    qwrender_frame_free(&frame);
}

static void test_brush_frame(QwirContext *ctx, const QwirXpsDialectIds *ids,
                             QwReport *report) {
    QwRenderFrame frame;
    QwRenderStatus status = render_fixture(ctx, ids, "m5_brush.xps", 0u,
                                           400, 300, 225.0, &frame, report);
    static const struct { int x, y, r, g, b; const char *what; } probes[] = {
        {10, 10, 255, 255, 255, "background"},
        {50, 50, 128, 128, 128, "solid fill inside"},
        {95, 100, 128, 128, 128, "just left of image viewport"},
        {96, 100, 255, 0, 0, "top-left pattern quadrant"},
        {155, 100, 255, 0, 0, "red quadrant right edge"},
        {156, 100, 0, 255, 0, "green quadrant begins at midpoint"},
        {215, 100, 0, 255, 0, "green quadrant right edge"},
        {216, 100, 128, 128, 128, "just right of image viewport"},
        {156, 119, 0, 255, 0, "last clipped image row"},
        {156, 120, 128, 128, 128, "clipped-out blue/yellow rows reveal gray fill"},
        {156, 153, 128, 128, 128, "bottom of viewport is not stretched into clip"}
    };
    size_t i;
    if (status != QW_RENDER_STATUS_OK) fprintf(stderr, "xps_render_consumer: brush render status=%d\n", (int)status);
    CHECK(status == QW_RENDER_STATUS_OK, "partial ImageBrush page renders");
    if (status != QW_RENDER_STATUS_OK) return;
    CHECK(frame.ops_applied == 8u && frame.ops_skipped == 0u,
          "solid + clipped image command count through Render");
    for (i = 0u; i < sizeof(probes) / sizeof(probes[0]); ++i) {
        int ok = pixel_is(&frame, probes[i].x, probes[i].y, probes[i].r,
                          probes[i].g, probes[i].b, 255);
        CHECK(ok, probes[i].what);
        if (!ok) {
            const uint8_t *p = frame.pixels + ((size_t)probes[i].y * frame.width +
                                               (size_t)probes[i].x) * 4u;
            fprintf(stderr, "xps_render_consumer: %s at (%d,%d) got (%u,%u,%u,%u)\n",
                    probes[i].what, probes[i].x, probes[i].y,
                    p[0], p[1], p[2], p[3]);
        }
    }
    qwrender_frame_free(&frame);
}

static void test_shared_frame(QwirContext *ctx, const QwirXpsDialectIds *ids,
                              QwReport *report) {
    QwRenderFrame frame;
    QwRenderStatus status = render_fixture(ctx, ids, "m5_shared.xps", 0u,
                                           400, 300, 225.0, &frame, report);
    static const struct { int x, y, r, g, b; const char *what; } probes[] = {
        {10, 10, 255, 255, 255, "shared page background"},
        {40, 40, 255, 0, 0, "first use TL red"},
        {89, 79, 255, 0, 0, "first use red quadrant far corner"},
        {90, 40, 0, 255, 0, "first use TR green"},
        {40, 80, 0, 0, 255, "first use BL blue"},
        {90, 80, 255, 255, 0, "first use BR yellow"},
        {139, 119, 255, 255, 0, "first use far corner"},
        {140, 80, 255, 255, 255, "gap after first use"},
        {200, 80, 255, 0, 0, "second use TL red"},
        {249, 119, 255, 0, 0, "second use TL far corner"},
        {250, 80, 0, 255, 0, "second use TR green"},
        {200, 120, 0, 0, 255, "second use BL blue"},
        {299, 159, 255, 255, 0, "second use BR yellow"},
        {300, 120, 255, 255, 255, "after second use"}
    };
    size_t i;
    if (status != QW_RENDER_STATUS_OK) fprintf(stderr, "xps_render_consumer: shared render status=%d\n", (int)status);
    CHECK(status == QW_RENDER_STATUS_OK, "shared ImageBrush page renders");
    if (status != QW_RENDER_STATUS_OK) return;
    CHECK(frame.ops_applied == 12u && frame.ops_skipped == 0u,
          "two shared-resource uses dispatch twelve commands");
    for (i = 0u; i < sizeof(probes) / sizeof(probes[0]); ++i) {
        int ok = pixel_is(&frame, probes[i].x, probes[i].y, probes[i].r,
                          probes[i].g, probes[i].b, 255);
        CHECK(ok, probes[i].what);
        if (!ok) {
            const uint8_t *p = frame.pixels + ((size_t)probes[i].y * frame.width +
                                               (size_t)probes[i].x) * 4u;
            fprintf(stderr, "xps_render_consumer: %s at (%d,%d) got (%u,%u,%u,%u)\n",
                    probes[i].what, probes[i].x, probes[i].y,
                    p[0], p[1], p[2], p[3]);
        }
    }
    qwrender_frame_free(&frame);
}

static QwirObjectId get_ref(const QwirSnapshot *snapshot, QwirObjectId object,
                            const char *key) {
    QwirValue value;
    if (qwir_snapshot_get_property(snapshot, object, key, &value) != QWIR_OK ||
        value.kind != QWIR_VALUE_OBJECT_REF) return QWIR_OBJECT_ID_NONE;
    return value.as.object;
}

static QwirStatus put_string(QwirTransaction *txn, QwirObjectId object,
                             const char *key, const char *text) {
    QwirValue value = qwir_value_string(text, strlen(text));
    return qwir_txn_set_property(txn, object, key, &value);
}

static void test_edit_undo_save_reopen(QwirContext *ctx,
                                       const QwirXpsDialectIds *ids,
                                       QwReport *report) {
    QwirSnapshot *old_snapshot = import_fixture(ctx, ids, "m5_shared.xps", report);
    QwirObjectId draw1 = QWIR_OBJECT_ID_NONE, draw2 = QWIR_OBJECT_ID_NONE;
    QwirObjectId old_image = QWIR_OBJECT_ID_NONE, new_image = QWIR_OBJECT_ID_NONE;
    QwirTransaction *txn = NULL;
    QwirSnapshot *edited = NULL, *reopened_binary = NULL, *reopened_text = NULL;
    QwirSnapshot *reopened_xps = NULL;
    QwRenderFrame old_frame, undo_frame, edited_frame, reopened_frame;
    uint8_t *xps_bytes = NULL;
    size_t xps_size = 0u;
    size_t cyan_size = 0u;
    uint8_t *cyan;
    uint8_t *binary = NULL;
    size_t binary_size = 0u;
    char *text = NULL;
    size_t text_size = 0u;
    QwRenderStatus status;
    memset(&old_frame, 0, sizeof(old_frame));
    memset(&undo_frame, 0, sizeof(undo_frame));
    memset(&edited_frame, 0, sizeof(edited_frame));
    memset(&reopened_frame, 0, sizeof(reopened_frame));
    if (old_snapshot == NULL) return;
    CHECK(qwir_snapshot_find_object(old_snapshot, "xps", "image-draw-1", &draw1) == QWIR_OK &&
              qwir_snapshot_find_object(old_snapshot, "xps", "image-draw-2", &draw2) == QWIR_OK &&
              qwir_snapshot_find_object(old_snapshot, "xps", "image-1", &old_image) == QWIR_OK,
          "shared fixture symbols resolve for editing");
    CHECK(get_ref(old_snapshot, draw1, "image") == old_image &&
              get_ref(old_snapshot, draw2, "image") == old_image,
          "before edit both draws reference the original Image object");
    CHECK(qwir_snapshot_revision(old_snapshot) == 2u, "import publishes revision 2");
    status = render_snapshot(old_snapshot, ids, 400, 300, 225.0, &old_frame, report);
    CHECK(status == QW_RENDER_STATUS_OK && old_frame.bytes == 400u * 300u * 4u,
          "original shared snapshot renders");
    if (status != QW_RENDER_STATUS_OK) {
        qwir_snapshot_release(old_snapshot);
        return;
    }
    CHECK(pixel_is(&old_frame, 50, 50, 255, 0, 0, 255) &&
              pixel_is(&old_frame, 275, 100, 0, 255, 0, 255),
          "original uses pattern for both placements");

    cyan = read_file("cyan.png", &cyan_size);
    CHECK(cyan != NULL && cyan_size > 0u, "replacement PNG payload loads");
    if (cyan == NULL) {
        qwrender_frame_free(&old_frame);
        qwir_snapshot_release(old_snapshot);
        return;
    }
    CHECK(qwir_txn_begin(ctx, old_snapshot, &txn) == QWIR_OK && txn != NULL,
          "edit transaction opens on published snapshot");
    CHECK(txn != NULL &&
              qwir_txn_add_object(txn, ids->image, "xps", "replacement-cyan",
                                  &new_image) == QWIR_OK &&
              put_string(txn, new_image, "media_type", "image/png") == QWIR_OK &&
              put_string(txn, new_image, "source", "tests/fixtures/cyan.png") == QWIR_OK,
          "new distinct Image resource is created in the draft");
    if (txn != NULL) {
        QwirValue bytes = qwir_value_bytes(cyan, cyan_size);
        CHECK(qwir_txn_set_property(txn, new_image, "data", &bytes) == QWIR_OK,
              "replacement image payload is stored");
        {
            QwirValue ref = qwir_value_object_ref(ids->image, new_image);
            CHECK(qwir_txn_set_property(txn, draw1, "image", &ref) == QWIR_OK,
                  "only the first ImageDraw reference is rebound");
        }
        CHECK(qwir_txn_commit(txn, &edited) == QWIR_OK && edited != NULL,
              "edit commits atomically");
        txn = NULL;
    }
    free(cyan);
    if (edited == NULL) {
        qwrender_frame_free(&old_frame);
        qwir_snapshot_release(old_snapshot);
        return;
    }
    CHECK(qwir_snapshot_revision(edited) == 3u, "edit publishes next revision");
    CHECK(get_ref(old_snapshot, draw1, "image") == old_image &&
              get_ref(old_snapshot, draw2, "image") == old_image,
          "old snapshot retains both original references");
    CHECK(get_ref(edited, draw1, "image") == new_image &&
              get_ref(edited, draw2, "image") == old_image,
          "edited snapshot rebinds one placement and leaves the other intact");
    {
        QwirValue media;
        QwirValue source;
        CHECK(qwir_snapshot_find_object(edited, "xps", "replacement-cyan", &new_image) == QWIR_OK &&
                  qwir_snapshot_get_property(edited, new_image, "source", &source) == QWIR_OK &&
                  source.kind == QWIR_VALUE_STRING &&
                  source.as.string.size == strlen("tests/fixtures/cyan.png") &&
                  memcmp(source.as.string.data, "tests/fixtures/cyan.png",
                         strlen("tests/fixtures/cyan.png")) == 0 &&
                  qwir_snapshot_get_property(edited, new_image, "media_type", &media) == QWIR_OK,
              "replacement resource identity and metadata persist in the new snapshot");
    }
    /* Undo is selecting the retained older immutable snapshot. */
    status = render_snapshot(old_snapshot, ids, 400, 300, 225.0, &undo_frame, report);
    CHECK(status == QW_RENDER_STATUS_OK && undo_frame.bytes == old_frame.bytes &&
              memcmp(undo_frame.pixels, old_frame.pixels, old_frame.bytes) == 0 &&
              get_ref(old_snapshot, draw1, "image") == old_image,
          "undo snapshot is byte-identical to the frame before the edit");

    status = render_snapshot(edited, ids, 400, 300, 225.0, &edited_frame, report);
    CHECK(status == QW_RENDER_STATUS_OK, "edited snapshot renders");
    if (status == QW_RENDER_STATUS_OK) {
        CHECK(pixel_is(&edited_frame, 50, 50, 0, 255, 255, 255) &&
                  pixel_is(&edited_frame, 139, 119, 0, 255, 255, 255) &&
                  pixel_is(&edited_frame, 90, 80, 0, 255, 255, 255),
              "rebound first placement paints cyan instead of the pattern");
        CHECK(pixel_is(&edited_frame, 200, 80, 255, 0, 0, 255) &&
                  pixel_is(&edited_frame, 250, 80, 0, 255, 0, 255) &&
                  pixel_is(&edited_frame, 200, 120, 0, 0, 255, 255) &&
                  pixel_is(&edited_frame, 299, 159, 255, 255, 0, 255),
              "second placement keeps the original pattern quadrants");
    }
    /* Opaque cyan fill over the same opaque background also checks blending
     * arithmetic: alpha coverage 255 must produce exact (0,255,255,255). */
    CHECK(pixel_is(&edited_frame, 60, 60, 0, 255, 255, 255),
          "opaque replacement color remains exact after normal blending");

    CHECK(qwir_binary_encode(ctx, edited, &binary, &binary_size) == QWIR_OK &&
              binary != NULL && binary_size > 0u,
          "edited snapshot saves as current QWB binary");
    if (binary != NULL) {
        CHECK(qwir_binary_decode(ctx, binary, binary_size, &reopened_binary) == QWIR_OK &&
                  reopened_binary != NULL &&
                  qwir_snapshot_revision(reopened_binary) == 3u,
              "QWB reopens as the same revision");
        qwir_binary_free(ctx, binary);
        if (reopened_binary != NULL) {
            status = render_snapshot(reopened_binary, ids, 400, 300, 225.0,
                                     &reopened_frame, report);
            CHECK(status == QW_RENDER_STATUS_OK && reopened_frame.bytes == edited_frame.bytes &&
                      memcmp(reopened_frame.pixels, edited_frame.pixels, edited_frame.bytes) == 0,
                  "QWB reopen renders byte-identically to the edited frame");
            qwrender_frame_free(&reopened_frame);
        }
    }
    CHECK(qwir_text_encode(ctx, edited, &text, &text_size) == QWIR_OK &&
              text != NULL && text_size > 0u,
          "edited snapshot saves as current QWIR text");
    if (text != NULL) {
        CHECK(qwir_text_decode(ctx, text, text_size, &reopened_text) == QWIR_OK &&
                  reopened_text != NULL,
              "QWIR text reopens");
        qwir_text_free(ctx, text);
        if (reopened_text != NULL) {
            memset(&reopened_frame, 0, sizeof(reopened_frame));
            status = render_snapshot(reopened_text, ids, 400, 300, 225.0,
                                     &reopened_frame, report);
            CHECK(status == QW_RENDER_STATUS_OK && reopened_frame.bytes == edited_frame.bytes &&
                      memcmp(reopened_frame.pixels, edited_frame.pixels, edited_frame.bytes) == 0,
                  "QWIR text reopen preserves both resource bindings and full-frame pixels");
            qwrender_frame_free(&reopened_frame);
        }
    }
    CHECK(qwir_xps_export_qwir(edited, ids, &xps_bytes, &xps_size) == QWIR_OK &&
              xps_bytes != NULL && xps_size > 0u,
          "edited snapshot writes back as a self-contained XPS package");
    if (xps_bytes != NULL) {
        qw_report_reset(report);
        CHECK(qwir_xps_import_qwir(ctx, ids, xps_bytes, xps_size,
                                   &reopened_xps, report) == QWIR_OK &&
                  reopened_xps != NULL && qw_report_warning_count(report) == 0u,
              "written-back XPS with replacement resource reopens cleanly");
        if (reopened_xps != NULL) {
            CHECK(snapshot_type_count(reopened_xps, ids->image) == 2u &&
                      snapshot_type_count(reopened_xps, ids->image_draw) == 2u,
                  "edited XPS contains both distinct image resources and both draws");
            memset(&reopened_frame, 0, sizeof(reopened_frame));
            status = render_snapshot(reopened_xps, ids, 400, 300, 225.0,
                                     &reopened_frame, report);
            CHECK(status == QW_RENDER_STATUS_OK && reopened_frame.bytes == edited_frame.bytes &&
                      memcmp(reopened_frame.pixels, edited_frame.pixels, edited_frame.bytes) == 0,
                  "XPS writeback preserves the edited reference and rendered pixels");
            qwrender_frame_free(&reopened_frame);
        }
        qwir_xps_export_free(xps_bytes);
    }
    qwir_snapshot_release(reopened_xps);
    qwir_snapshot_release(reopened_text);
    qwir_snapshot_release(reopened_binary);
    qwrender_frame_free(&edited_frame);
    qwrender_frame_free(&undo_frame);
    qwrender_frame_free(&old_frame);
    qwir_snapshot_release(edited);
    qwir_snapshot_release(old_snapshot);
}

static uint64_t frame_fnv64(const QwRenderFrame *frame) {
    uint64_t hash = UINT64_C(1469598103934665603);
    size_t i;
    for (i = 0u; i < frame->bytes; ++i) {
        hash ^= frame->pixels[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static void test_glyph_frame(QwirContext *ctx, const QwirXpsDialectIds *ids,
                             QwReport *report) {
    QwirSnapshot *snapshot = import_fixture(ctx, ids, "m5_glyphs.xps", report);
    QwRenderFrame frame;
    QwRenderStatus status;
    int x, y, bad = 0, nonwhite = 0;
    uint64_t hash;
    memset(&frame, 0, sizeof(frame));
    if (snapshot == NULL) return;
    status = render_snapshot(snapshot, ids, 400, 300, 225.0, &frame, report);
    CHECK(status == QW_RENDER_STATUS_OK, "embedded TrueType glyph page renders");
    if (status != QW_RENDER_STATUS_OK) {
        qwir_snapshot_release(snapshot);
        return;
    }
    CHECK(qw_report_warning_count(report) == 0u,
          "glyph rendering emits no not-projected warning");
    CHECK(frame.ops_applied == 1u && frame.ops_skipped == 0u &&
              qwrender_backend_name() != NULL,
          "Render dispatched one DRAW_GLYPHS command to glyph-capable backend");
    for (y = 0; y < 300; ++y) {
        for (x = 0; x < 400; ++x) {
            int first_box = x >= 40 && x < 72 && y >= 128 && y < 160;
            int second_box = x >= 264 && x < 296 && y >= 128 && y < 160;
            int white = pixel_is(&frame, x, y, 255, 255, 255, 255);
            if (!white) ++nonwhite;
            if (!first_box && !second_box && !white) ++bad;
        }
    }
    CHECK(bad == 0, "every pixel outside the two glyph boxes stays opaque white");
    CHECK(nonwhite > 300 && nonwhite < 1800,
          "both anti-aliased triangles cover a plausible nonzero subset");
    CHECK(pixel_is(&frame, 56, 156, 51, 102, 204, 255) &&
              pixel_is(&frame, 280, 156, 51, 102, 204, 255),
          "deep interior of both outlines is exact opaque fill color");
    CHECK(pixel_is(&frame, 56, 155, 51, 102, 204, 255) &&
              pixel_is(&frame, 280, 155, 51, 102, 204, 255),
          "second scanline interior is covered for both placements");
    CHECK(pixel_is(&frame, 40, 159, 51, 102, 204, 255) == 0 &&
              pixel_is(&frame, 56, 128, 51, 102, 204, 255) == 0,
          "edge and near-apex pixels carry partial coverage, not fake full fill");
    hash = frame_fnv64(&frame);
    CHECK(hash == UINT64_C(0xa2b4c7581baa8803),
          "full 400x300 glyph frame matches the frozen first-verification digest");
    printf("xps_render_consumer: glyph_frame_fnv64=%016llx nonwhite=%d\n",
           (unsigned long long)hash, nonwhite);
    qwrender_frame_free(&frame);
    qwir_snapshot_release(snapshot);
}

static uint32_t snapshot_type_count(const QwirSnapshot *snapshot, QwirTypeId type) {
    uint32_t index, total = qwir_snapshot_object_count(snapshot), count = 0u;
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        if (qwir_snapshot_object_at(snapshot, index, &info) == QWIR_OK &&
            info.type == type) ++count;
    }
    return count;
}

static int snapshot_has_glyph_text(const QwirSnapshot *snapshot,
                                   const QwirXpsDialectIds *ids,
                                   const char *expected) {
    size_t expected_size = strlen(expected);
    uint32_t index, total = qwir_snapshot_object_count(snapshot);
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        QwirValue text;
        if (qwir_snapshot_object_at(snapshot, index, &info) == QWIR_OK &&
            info.type == ids->glyph_draw &&
            qwir_snapshot_get_property(snapshot, info.id, "text", &text) == QWIR_OK &&
            text.kind == QWIR_VALUE_STRING &&
            text.as.string.size == expected_size &&
            memcmp(text.as.string.data, expected, expected_size) == 0) return 1;
    }
    return 0;
}

static void test_export_roundtrip(QwirContext *ctx, const QwirXpsDialectIds *ids,
                                  QwReport *report) {
    static const struct {
        const char *name;
        int width, height;
        double origin_y;
    } cases[] = {
        {"sample.xps", 816, 1056, 792.0},
        {"m5_text.xps", 420, 220, 165.0},
        {"m5_brush.xps", 400, 300, 225.0},
        {"m5_shared.xps", 400, 300, 225.0},
        {"m5_transform.xps", 400, 300, 225.0},
        {"m5_glyphs.xps", 400, 300, 225.0},
        {"m5_escape.xps", 400, 300, 225.0}
    };
    size_t c;
    for (c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        QwirSnapshot *original = import_fixture(ctx, ids, cases[c].name, report);
        QwirSnapshot *reopened = NULL;
        uint8_t *packed = NULL, *again = NULL;
        size_t packed_size = 0u, again_size = 0u;
        QwRenderFrame before, after;
        QwRenderStatus status;
        QwirStatus exported;
        const QwirTypeId types[] = {
            ids->page, ids->image, ids->font, ids->rect_fill,
            ids->image_draw, ids->glyph_draw, ids->issue
        };
        size_t t;
        memset(&before, 0, sizeof(before));
        memset(&after, 0, sizeof(after));
        if (original == NULL) continue;
        exported = qwir_xps_export_qwir(original, ids, &packed, &packed_size);
        CHECK(exported == QWIR_OK && packed != NULL && packed_size > 64u &&
                  packed[0] == 'P' && packed[1] == 'K',
              "supported snapshot exports deterministic XPS pair");
        if (exported != QWIR_OK || packed == NULL) {
            if (packed != NULL) qwir_xps_export_free(packed);
            qwir_snapshot_release(original);
            continue;
        }
        {
            const char *dir = getenv("QW_M5_EXPORT_DIR");
            if (dir != NULL && dir[0] != '\0') {
                char path[1024];
                FILE *file;
                snprintf(path, sizeof(path), "%s/%s", dir, cases[c].name);
                file = fopen(path, "wb");
                CHECK(file != NULL, "optional exported package dump opens");
                if (file != NULL) {
                    CHECK(fwrite(packed, 1u, packed_size, file) == packed_size,
                          "optional exported package dump completes");
                    fclose(file);
                }
            }
        }
        status = render_snapshot(original, ids, cases[c].width, cases[c].height,
                                 cases[c].origin_y, &before, report);
        CHECK(status == QW_RENDER_STATUS_OK, "original snapshot renders before export");
        qw_report_reset(report);
        CHECK(qwir_xps_import_qwir(ctx, ids, packed, packed_size, &reopened, report) ==
                  QWIR_OK && reopened != NULL && qwir_snapshot_revision(reopened) == 2u,
              "exported XPS package re-imports into QWIR");
        if (reopened != NULL) {
            CHECK(qw_report_warning_count(report) == 0u,
                  "export round-trip introduces no import warning");
            if (strcmp(cases[c].name, "m5_escape.xps") == 0) {
                CHECK(snapshot_has_glyph_text(reopened, ids,
                    "<A&B> \"Q\" 'x' \xe4\xb8\xad\xf0\x9f\x98\x80"),
                    "XML attribute escaping round-trips ampersand, angle brackets, quotes and Unicode");
            }
            for (t = 0u; t < sizeof(types) / sizeof(types[0]); ++t) {
                CHECK(snapshot_type_count(original, types[t]) ==
                          snapshot_type_count(reopened, types[t]),
                      "export round-trip preserves each XPS dialect object count");
            }
            memset(&after, 0, sizeof(after));
            status = render_snapshot(reopened, ids, cases[c].width, cases[c].height,
                                     cases[c].origin_y, &after, report);
            CHECK(status == QW_RENDER_STATUS_OK && after.bytes == before.bytes &&
                      memcmp(after.pixels, before.pixels, before.bytes) == 0,
                  "re-imported XPS renders byte-identical full frame");
            if (qwir_xps_export_qwir(reopened, ids, &again, &again_size) == QWIR_OK &&
                again != NULL) {
                CHECK(again_size == packed_size &&
                          memcmp(again, packed, packed_size) == 0,
                      "export after re-import is byte-identical deterministic archive");
            } else {
                CHECK(0, "re-export succeeds");
            }
        }
        qwir_xps_export_free(again);
        qwir_xps_export_free(packed);
        if (status == QW_RENDER_STATUS_OK) qwrender_frame_free(&after);
        qwrender_frame_free(&before);
        qwir_snapshot_release(reopened);
        qwir_snapshot_release(original);
    }
    {
        QwirSnapshot *unsupported = import_fixture(ctx, ids, "m5_unsupported.xps", report);
        uint8_t *out = (uint8_t *)(uintptr_t)1u;
        size_t size = 99u;
        if (unsupported != NULL) {
            CHECK(qwir_xps_export_qwir(unsupported, ids, &out, &size) ==
                      QWIR_E_UNSUPPORTED && out == NULL && size == 0u,
                  "snapshot with preserved unsupported Issues refuses export without output");
            qwir_snapshot_release(unsupported);
        }
        {
            QwirSnapshot *missing_page =
                import_fixture(ctx, ids, "m5_missing_page.xps", report);
            if (missing_page != NULL) {
                QwirTransaction *txn = NULL;
                QwirSnapshot *without_issue = NULL;
                QwirObjectId issue_object = QWIR_OBJECT_ID_NONE;
                uint32_t i, n = qwir_snapshot_object_count(missing_page);
                out = (uint8_t *)(uintptr_t)1u;
                size = 99u;
                CHECK(qwir_xps_export_qwir(missing_page, ids, &out, &size) ==
                          QWIR_E_UNSUPPORTED && out == NULL && size == 0u,
                      "Issue outranks an earlier missing-page placeholder");
                for (i = 0u; i < n; ++i) {
                    QwirObjectInfo info;
                    if (qwir_snapshot_object_at(missing_page, i, &info) == QWIR_OK &&
                        info.type == ids->issue) {
                        issue_object = info.id;
                        break;
                    }
                }
                CHECK(issue_object != QWIR_OBJECT_ID_NONE &&
                          qwir_txn_begin(ctx, missing_page, &txn) == QWIR_OK &&
                          txn != NULL &&
                          qwir_txn_delete_object(txn, issue_object) == QWIR_OK &&
                          qwir_txn_commit(txn, &without_issue) == QWIR_OK &&
                          without_issue != NULL,
                      "test fixture removes its only Issue to isolate malformed state");
                if (without_issue != NULL) {
                    out = (uint8_t *)(uintptr_t)1u;
                    size = 99u;
                    CHECK(qwir_xps_export_qwir(without_issue, ids, &out, &size) ==
                              QWIR_E_CORRUPT && out == NULL && size == 0u,
                          "missing placeholder without any Issue is still corrupt");
                    qwir_snapshot_release(without_issue);
                }
                qwir_snapshot_release(missing_page);
            }
        }
        out = (uint8_t *)(uintptr_t)1u;
        size = 99u;
        CHECK(qwir_xps_export_qwir(NULL, ids, &out, &size) == QWIR_E_INVALID_ARGUMENT &&
                  out == NULL && size == 0u,
              "export rejects NULL snapshot and clears output");
    }
}

int main(void) {
    QwirContext *ctx = NULL;
    QwirXpsDialectIds ids = QWIR_XPS_DIALECT_IDS_INIT;
    QwReport *report = qw_report_create();
    QwRenderFrame frame;
    QwRenderRequest request;
    QwirSnapshot *missing;
    QgrDisplayList *graphics = NULL;
    QwRenderStatus status;
    CHECK(report != NULL && qwir_context_create(NULL, &ctx) == QWIR_OK,
          "consumer context and report create");
    if (ctx == NULL || report == NULL) return 1;
    CHECK(qwir_xps_register_dialect(ctx, &ids) == QWIR_OK, "dialect registers");
    CHECK(qwrender_backend_register(&consumer_backend.base) == QW_RENDER_STATUS_OK &&
              qwrender_backend_available() != 0,
          "independent software backend registers");
    test_transform_frame(ctx, &ids, report);
    test_brush_frame(ctx, &ids, report);
    test_shared_frame(ctx, &ids, report);
    test_edit_undo_save_reopen(ctx, &ids, report);
    test_glyph_frame(ctx, &ids, report);
    test_export_roundtrip(ctx, &ids, report);

    missing = import_fixture(ctx, &ids, "m5_missing_image.xps", report);
    CHECK(missing != NULL, "missing-image page imports");
    if (missing != NULL) {
        memset(&frame, 0, sizeof(frame));
        qw_report_reset(report);
        CHECK(qwir_xps_page_to_graphics(missing, &ids, 0u, &graphics, report) ==
                  QW_STATUS_OK && graphics != NULL,
              "missing-image page still projects supported content");
        CHECK(graphics == NULL || qgr_display_list_command_count(graphics) == 0u,
              "no command fabricates a missing image");
        qwrender_request_init(&request);
        request.width = 400;
        request.height = 300;
        request.scale = 96.0 / 72.0;
        request.origin_y = 225.0;
        status = graphics == NULL ? QW_RENDER_STATUS_ERR_INVALID_ARGUMENT
                                  : qwrender_graphics(graphics, &request, &frame);
        CHECK(status == QW_RENDER_STATUS_OK && frame.width == 400 &&
                  frame.ops_applied == 0u && frame.ops_skipped == 0u &&
                  pixel_is(&frame, 100, 100, 255, 255, 255, 255),
              "empty supported list renders the white frame with zero applied ops");
        if (status == QW_RENDER_STATUS_OK) qwrender_frame_free(&frame);
        qgr_display_list_destroy(graphics);
        qwir_snapshot_release(missing);
    }

    qwrender_backend_unregister(&consumer_backend.base);
    qw_report_destroy(report);
    qwir_context_release(ctx);
    printf("xps_render_consumer: checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
