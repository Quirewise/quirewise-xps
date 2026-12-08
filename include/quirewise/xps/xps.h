#ifndef QUIREWISE_XPS_XPS_H
#define QUIREWISE_XPS_XPS_H

/*
 * Quirewise::Xps - XPS/OpenXPS fixed-page provider for v0.4.
 *
 * XPS is an OPC ZIP of FixedPage XML. This provider reads the package with the
 * v0.4 core ZIP/XML utilities and projects Glyphs as Fixed text and
 * ImageBrush resources as Fixed images. Read-only T2/B.
 */

#include "quirewise/core/core.h"

#ifdef __cplusplus
extern "C" {
#endif

QW_API const QwProvider *quirewise_xps_provider(void);
QW_API QwStatus quirewise_xps_register(QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_XPS_XPS_H */
