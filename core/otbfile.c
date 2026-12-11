#include "otbfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int rd_u32(FILE *f, uint32_t *v)
{
    unsigned char b[4];
    if (fread(b, 1, 4, f) != 4)
        return -1;
    *v = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    return 0;
}

int otb_load_ecg(const char *path, otb_ecg_t *out)
{
    memset(out, 0, sizeof *out);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    char magic[4];
    int rc = -1;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "OTB1", 4) != 0)
        goto done;
    if (rd_u32(f, &out->n) || rd_u32(f, &out->fs) || out->n == 0 || out->n > 100000000u)
        goto done;
    out->v = malloc((size_t)out->n * sizeof(int16_t));
    if (!out->v)
        goto done;
    for (uint32_t i = 0; i < out->n; i++) {
        unsigned char b[2];
        if (fread(b, 1, 2, f) != 2)
            goto done;
        out->v[i] = (int16_t)(uint16_t)(b[0] | b[1] << 8);
    }
    rc = 0;
done:
    fclose(f);
    if (rc)
        otb_free_ecg(out);
    return rc;
}

int otb_load_ann(const char *path, otb_anns_t *out)
{
    memset(out, 0, sizeof *out);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    char magic[4];
    int rc = -1;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "OTA1", 4) != 0)
        goto done;
    if (rd_u32(f, &out->n) || out->n > 10000000u)
        goto done;
    out->a = calloc(out->n ? out->n : 1, sizeof(otb_ann_t));
    if (!out->a)
        goto done;
    for (uint32_t i = 0; i < out->n; i++) {
        unsigned char pad[4];
        if (rd_u32(f, &out->a[i].sample) || fread(pad, 1, 4, f) != 4)
            goto done;
        out->a[i].sym = (char)pad[0];
    }
    rc = 0;
done:
    fclose(f);
    if (rc)
        otb_free_ann(out);
    return rc;
}

void otb_free_ecg(otb_ecg_t *e)
{
    free(e->v);
    memset(e, 0, sizeof *e);
}

void otb_free_ann(otb_anns_t *a)
{
    free(a->a);
    memset(a, 0, sizeof *a);
}
