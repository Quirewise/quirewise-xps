/* Installed-package C11 smoke: no source tree, PDF or SDK is linked. */
#include <stdio.h>
#include <stdlib.h>

#include "quirewise/render/render.h"
#include "quirewise/xps/xps_ir.h"

int main(int argc, char **argv) {
    QwirContext *context = NULL;
    QwirXpsDialectIds ids = QWIR_XPS_DIALECT_IDS_INIT;
    QwirSnapshot *snapshot = NULL;
    QgrDisplayList *graphics = NULL;
    QwReport *report = qw_report_create();
    FILE *file;
    long length;
    uint8_t *data;
    QwirStatus imported;
    QwStatus projected;
    uint8_t *exported = NULL;
    size_t exported_size = 0u;
    if (argc != 2 || report == NULL) return 2;
    file = fopen(argv[1], "rb");
    if (file == NULL || fseek(file, 0L, SEEK_END) != 0) return 2;
    length = ftell(file);
    if (length <= 0 || fseek(file, 0L, SEEK_SET) != 0) return 2;
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) return 2;
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) return 2;
    fclose(file);
    if (qwir_context_create(NULL, &context) != QWIR_OK ||
        qwir_xps_register_dialect(context, &ids) != QWIR_OK) return 1;
    imported = qwir_xps_import_qwir(context, &ids, data, (size_t)length,
                                    &snapshot, report);
    free(data);
    if (imported != QWIR_OK || snapshot == NULL) return 1;
    projected = qwir_xps_page_to_graphics(snapshot, &ids, 0u, &graphics, report);
    if (projected != QW_STATUS_OK || graphics == NULL) return 1;
    printf("installed xps consumer: page orders=1 graphics_commands=%zu\n",
           qgr_display_list_command_count(graphics));
    if (qwir_xps_export_qwir(snapshot, &ids, &exported, &exported_size) == QWIR_OK &&
        exported != NULL) {
        printf("installed xps consumer: exported_bytes=%zu\n", exported_size);
    }
    qwir_xps_export_free(exported);
    qgr_display_list_destroy(graphics);
    qwir_snapshot_release(snapshot);
    qw_report_destroy(report);
    qwir_context_release(context);
    return 0;
}
