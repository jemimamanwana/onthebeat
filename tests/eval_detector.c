/* Score core/rdetect against MIT-BIH beat annotations.
 *
 * Usage: eval_detector DIR rec [rec...]      (DIR holds <rec>.ecg and <rec>.ann)
 *
 * Matching: a detection (n_peak) matches the nearest unmatched annotation within
 * +/-150 ms, the usual tolerance. The first 2 s (detector warm-up) are excluded, and so
 * are ventricular flutter episodes listed in <rec>.exc, as in ANSI/AAMI EC57.
 * "Decision delay" is n_detect - annotated R sample: how long after the true R peak
 * the detector commits. That number bounds how early a synchronized shock can fire.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/otbfile.h"
#include "../core/rdetect.h"

#define TOL 54u    /* 150 ms at 360 Hz */
#define SKIP 720u  /* 2 s warm-up */

typedef struct { uint32_t s, e; } range_t;

/* Load <rec>.exc if present. Returns number of ranges (max cap). */
static uint32_t load_exc(const char *path, range_t *r, uint32_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    unsigned char h[8];
    uint32_t n = 0;
    if (fread(h, 1, 8, f) == 8 && memcmp(h, "OTX1", 4) == 0) {
        uint32_t want = (uint32_t)h[4] | (uint32_t)h[5] << 8 | (uint32_t)h[6] << 16 | (uint32_t)h[7] << 24;
        while (n < want && n < cap) {
            uint32_t v[2];
            if (fread(v, 4, 2, f) != 2)
                break;
            r[n].s = v[0];
            r[n].e = v[1];
            n++;
        }
    }
    fclose(f);
    return n;
}

static int excluded(uint32_t x, const range_t *r, uint32_t n)
{
    if (x < SKIP + TOL)
        return 1;
    for (uint32_t i = 0; i < n; i++)
        if (x + TOL >= r[i].s && x <= r[i].e + TOL)
            return 1;
    return 0;
}

static int cmp_i32(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s DIR rec [rec...]\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];
    const char *late_env = getenv("OTB_LATE_MS");
    int late_ms = late_env ? atoi(late_env) : 0;   /* -1: list interlock-permitted late shocks */
    const int32_t lim = 60 * 360 / 1000;           /* 60 ms limit in samples (21) */
    unsigned long il_ok = 0, il_skip = 0, il_late = 0, il_early = 0;
    unsigned long tp_all = 0, fn_all = 0, fp_all = 0;
    /* MIT-BIH has ~110k beats; one fixed allocation covers every record */
    const size_t dcap = 250000;
    size_t dn = 0;
    int32_t *delays = malloc(dcap * sizeof *delays);
    int32_t *xdel = malloc(dcap * sizeof *xdel);   /* threshold crossing - true R */
    int32_t *wait = malloc(dcap * sizeof *wait);   /* decision - crossing (peak confirmation) */
    int32_t *rerr = malloc(dcap * sizeof *rerr);   /* detector's R estimate - true R */
    if (!delays || !xdel || !wait || !rerr)
        return 1;

    printf("%-6s %7s %6s %6s %8s %8s %9s\n", "record", "beats", "FN", "FP", "Se%", "+P%", "delay_ms");
    for (int i = 2; i < argc; i++) {
        char p1[512], p2[512];
        snprintf(p1, sizeof p1, "%s/%s.ecg", dir, argv[i]);
        snprintf(p2, sizeof p2, "%s/%s.ann", dir, argv[i]);
        otb_ecg_t e;
        otb_anns_t a;
        if (otb_load_ecg(p1, &e) || otb_load_ann(p2, &a)) {
            fprintf(stderr, "cannot load %s\n", argv[i]);
            return 1;
        }
        char p3[512];
        snprintf(p3, sizeof p3, "%s/%s.exc", dir, argv[i]);
        range_t exc[64];
        uint32_t nexc = load_exc(p3, exc, 64);
        unsigned char *used = calloc(a.n ? a.n : 1, 1);
        rdetect_t d;
        rdetect_init(&d);
        unsigned long tp = 0, fp = 0, nbeats = 0;
        size_t dn0 = dn;
        uint32_t j = 0;
        for (uint32_t n = 0; n < e.n; n++) {
            rdetect_beat_t b;
            if (!rdetect_step(&d, e.v[n], &b))
                continue;
            if (excluded(b.n_peak, exc, nexc))
                continue;
            while (j < a.n && a.a[j].sample + TOL < b.n_peak)
                j++;
            int best = -1;
            uint32_t bestd = TOL + 1;
            for (uint32_t k = j; k < a.n && a.a[k].sample <= b.n_peak + TOL; k++) {
                if (used[k] || excluded(a.a[k].sample, exc, nexc))
                    continue;
                uint32_t dist = a.a[k].sample > b.n_peak ? a.a[k].sample - b.n_peak : b.n_peak - a.a[k].sample;
                if (dist < bestd) {
                    bestd = dist;
                    best = (int)k;
                }
            }
            if (best >= 0) {
                used[best] = 1;
                tp++;
                if (dn == dcap)
                    return 1;
                xdel[dn] = (int32_t)b.n_cross - (int32_t)a.a[best].sample;
                wait[dn] = (int32_t)b.n_detect - (int32_t)b.n_cross;
                rerr[dn] = (int32_t)b.n_peak - (int32_t)a.a[best].sample;
                delays[dn++] = (int32_t)b.n_detect - (int32_t)a.a[best].sample;
                /* ideal-OS interlock: shock exactly at the decision, permitted only if the decision
                 * is no more than the limit after the detector's own R estimate; then judge it
                 * against the true R (EARLY tolerance 40 ms, as in sync.c) */
                if ((int32_t)b.n_detect - (int32_t)b.n_peak > lim) {
                    il_skip++;
                } else if (delays[dn - 1] > lim) {
                    il_late++;
                    if (late_ms < 0)
                        fprintf(stderr, "il_late %s %u %c %d %d\n", argv[i], a.a[best].sample, a.a[best].sym,
                                delays[dn - 1], rerr[dn - 1]);
                } else if (delays[dn - 1] * 1000 < -40 * 360) {
                    il_early++;
                } else {
                    il_ok++;
                }
                /* OTB_LATE_MS=40 lists every beat decided later than that, for diagnosis */
                if (late_ms > 0 && delays[dn - 1] * 1000 > late_ms * 360)
                    fprintf(stderr, "late %s %u %c %d %d\n", argv[i], a.a[best].sample, a.a[best].sym,
                            delays[dn - 1], xdel[dn - 1]);
            } else {
                fp++;
            }
        }
        for (uint32_t k = 0; k < a.n; k++)
            if (!excluded(a.a[k].sample, exc, nexc))
                nbeats++;
        unsigned long fn = nbeats > tp ? nbeats - tp : 0;
        qsort(delays + dn0, dn - dn0, sizeof *delays, cmp_i32);
        double med = dn > dn0 ? delays[dn0 + (dn - dn0) / 2] * 1000.0 / 360.0 : 0;
        printf("%-6s %7lu %6lu %6lu %8.2f %8.2f %9.1f\n", argv[i], nbeats, fn, fp,
               nbeats ? 100.0 * (double)tp / (double)nbeats : 0,
               tp + fp ? 100.0 * (double)tp / (double)(tp + fp) : 0, med);
        tp_all += tp;
        fn_all += fn;
        fp_all += fp;
        free(used);
        otb_free_ecg(&e);
        otb_free_ann(&a);
    }
    qsort(delays, dn, sizeof *delays, cmp_i32);
    double ms = 1000.0 / 360.0;
    printf("TOTAL  %7lu %6lu %6lu %8.2f %8.2f\n", tp_all + fn_all, fn_all, fp_all,
           100.0 * (double)tp_all / (double)(tp_all + fn_all),
           100.0 * (double)tp_all / (double)(tp_all + fp_all));
    if (dn)
        printf("decision delay after true R (ms): p5 %.1f  p50 %.1f  p95 %.1f  p99 %.1f  max %.1f\n",
               delays[dn * 5 / 100] * ms, delays[dn / 2] * ms, delays[dn * 95 / 100] * ms,
               delays[dn * 99 / 100] * ms, delays[dn - 1] * ms);
    qsort(xdel, dn, sizeof *xdel, cmp_i32);
    qsort(wait, dn, sizeof *wait, cmp_i32);
    qsort(rerr, dn, sizeof *rerr, cmp_i32);
    if (dn) {
        printf("  of which crossing after R (ms):  p50 %.1f  p95 %.1f  p99 %.1f  max %.1f\n", xdel[dn / 2] * ms,
               xdel[dn * 95 / 100] * ms, xdel[dn * 99 / 100] * ms, xdel[dn - 1] * ms);
        printf("  and peak confirmation wait (ms): p50 %.1f  p95 %.1f  p99 %.1f  max %.1f\n", wait[dn / 2] * ms,
               wait[dn * 95 / 100] * ms, wait[dn * 99 / 100] * ms, wait[dn - 1] * ms);
        printf("R estimate - true R (ms):          p1 %.1f  p50 %.1f  p99 %.1f  max %.1f\n", rerr[dn / 100] * ms,
               rerr[dn / 2] * ms, rerr[dn * 99 / 100] * ms, rerr[dn - 1] * ms);
        printf("ideal-OS interlock (60 ms, zero scheduling delay), per matched beat:\n"
               "  on the beat %lu (%.3f%%), skipped %lu (%.3f%%), LATE vs true R %lu (%.3f%%), early %lu (%.3f%%)\n",
               il_ok, 100.0 * il_ok / dn, il_skip, 100.0 * il_skip / dn, il_late, 100.0 * il_late / dn, il_early,
               100.0 * il_early / dn);
    }
    free(delays);
    free(xdel);
    free(wait);
    free(rerr);
    return 0;
}
