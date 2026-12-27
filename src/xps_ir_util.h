#ifndef QUIREWISE_XPS_IR_UTIL_H
#define QUIREWISE_XPS_IR_UTIL_H

/* Private numeric and color parsing helpers for the XPS IR dialect. */
#include "quirewise/core/xml.h"

const char *qw_xps_trim(const char *text);
int qw_xps_parse_doubles(const char *text, double *out, int count);
double qw_xps_attr_double(const QwXmlNode *node, const char *name,
                           double fallback, int *present);
int qw_xps_parse_color(const char *text, double rgba[4]);

#endif
