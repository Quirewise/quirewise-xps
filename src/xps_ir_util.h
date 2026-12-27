#ifndef QUIREWISE_XPS_IR_UTIL_H
#define QUIREWISE_XPS_IR_UTIL_H

/* Private numeric and color parsing helpers for the XPS IR dialect. */
#include "quirewise/core/xml.h"
#include "quirewise/xps/xps_ir.h"

#define QW_XPS_CORE_REL "http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties"
int qw_xps_unique_core_id(const QwXmlNode *root, const QwXmlNode *rel);
QwirStatus qw_xps_check_core_xml(const uint8_t *data, size_t size);

const char *qw_xps_trim(const char *text);
int qw_xps_parse_doubles(const char *text, double *out, int count);
double qw_xps_attr_double(const QwXmlNode *node, const char *name,
                           double fallback, int *present);
int qw_xps_parse_color(const char *text, double rgba[4]);

#endif
