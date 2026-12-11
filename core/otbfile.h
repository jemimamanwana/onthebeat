/* Loader for the .ecg/.ann files written by ml/export_records.py.
 * Allocates at load time only (call before the real-time loop starts). */
#ifndef OTB_FILE_H
#define OTB_FILE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int16_t  *v;
    uint32_t  n;
    uint32_t  fs;
} otb_ecg_t;

typedef struct {
    uint32_t  sample;
    char      sym;
} otb_ann_t;

typedef struct {
    otb_ann_t *a;
    uint32_t   n;
} otb_anns_t;

int  otb_load_ecg(const char *path, otb_ecg_t *out);   /* 0 on success */
int  otb_load_ann(const char *path, otb_anns_t *out);  /* 0 on success */
void otb_free_ecg(otb_ecg_t *e);
void otb_free_ann(otb_anns_t *a);

#endif
