/* otb_live: the real On the Beat engine on a development host, printing the dashboard's
 * event stream (docs/EVENTS.md) as JSON lines on stdout. tools/devserver.py turns those
 * lines into Server-Sent Events. Not a benchmark (use otb_sync) and not the QNX system
 * (targets/qnx): it exists so the dashboard is always driven by real detector, interlock
 * and alarm output, even before the QNX target is available.
 *
 * Threads: producer (360 Hz, loops the record, fault injection), safety consumer
 * (detector + interlock + alarms, pushes fixed-size events, never prints), reporter
 * (low priority: ECG batches, events, classifier advisories, 1 s stats), command reader
 * (stdin: "hog on|off", "fault normal|asystole|leadoff", "mode sync|watch").
 *
 * Usage: otb_live -r ml/data/bin/201 [-L 60] [-E "env label"]
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __QNX__
#define _QNX_SOURCE   /* _SC_NPROCESSORS_ONLN is a QNX extension in <confname.h> */
#endif
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "../../core/alarms.h"
#include "../../core/cnn.h"
#include "../../core/evq.h"
#include "../../core/histogram.h"
#include "../../core/otbfile.h"
#include "../../core/rdetect.h"
#include "../../core/ring.h"
#include "../../core/sync.h"

enum { FAULT_NORMAL = 0, FAULT_ASYSTOLE, FAULT_LEADOFF };

static const char   *g_rec, *g_env = "development host";
static uint64_t      g_limit_us = SYNC_DEFAULT_LIMIT_US;
static otb_ecg_t     g_ecg;
static unsigned char *g_ann;        /* annotation symbol per sample, 0 if none */
static otb_ring_t   *g_ring;
static otb_evq_t    *g_q;
static sem_t         g_sem;
static uint64_t      g_t0;
static atomic_int    g_fault, g_hog_on, g_watch_mode;
static int           g_ncpu = 1;

/* safety-path statistics (written by the consumer, read racily by the reporter for display) */
static hist_t g_wake, g_age, g_shock, g_eps;
static sync_tracker_t g_trk;
static _Atomic uint32_t g_true_beats, g_skips, g_escapes, g_gated;
static _Atomic uint32_t g_hr_x10;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t ideal_ns(uint32_t i) { return g_t0 + (uint64_t)i * 1000000000ull / OTB_FS_HZ; }

static void push(uint32_t type, uint32_t idx, uint32_t a, uint32_t b, int64_t v)
{
    otb_event_t e = { type, idx, a, b, v };
    evq_push(g_q, &e);   /* never blocks; drops are counted */
}

static void *producer(void *arg)
{
    (void)arg;
    for (uint32_t i = 0;; i++) {
        uint64_t dl = ideal_ns(i);
        struct timespec ts = { (time_t)(dl / 1000000000ull), (long)(dl % 1000000000ull) };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
            ;
        uint64_t t = now_ns();
        hist_add(&g_wake, t > dl ? t - dl : 0);
        uint32_t k = i % g_ecg.n;
        otb_sample_t s = { g_ecg.v[k], g_ann[k] ? OTB_F_ANN_BEAT : 0, i, t };
        switch (atomic_load(&g_fault)) {
        case FAULT_ASYSTOLE: s.v = (int16_t)(i % 7) - 3; s.flags = OTB_F_FAULT_INJ; break;
        case FAULT_LEADOFF:  s.v = OTB_ADC_RAIL + 20;    s.flags = OTB_F_FAULT_INJ; break;
        default: break;
        }
        otb_ring_push(g_ring, &s);
        sem_post(&g_sem);
    }
    return NULL;
}

static void verdicts(const sync_result_t *r, uint32_t k)
{
    for (uint32_t i = 0; i < k; i++) {
        if (r[i].verdict != SV_MISSED && r[i].verdict != SV_SPURIOUS && r[i].delay_us >= 0)
            hist_add(&g_shock, (uint64_t)r[i].delay_us * 1000u);
        uint32_t ridx = r[i].r_us ? (uint32_t)(((r[i].r_us * 1000u) - g_t0) * OTB_FS_HZ / 1000000000ull) : 0;
        push(EV_VERDICT, ridx, (uint32_t)r[i].verdict, 0, r[i].delay_us);
    }
}

static void *consumer(void *arg)
{
    (void)arg;
    otb_reader_t rd;
    otb_reader_init(&rd, g_ring);
    rdetect_t det;
    rdetect_init(&det);
    sync_gate_t gate;
    sync_gate_init(&gate, SYNC_GATE_LOCKOUT_BEATS);
    alarms_t alm;
    alarms_init(&alm, 0);
    sync_result_t out[8];
    for (;;) {
        while (sem_wait(&g_sem) == -1 && errno == EINTR)
            ;
        otb_sample_t s;
        while (otb_ring_read(g_ring, &rd, &s) == OTB_RD_OK) {
            uint64_t ideal = ideal_ns(s.idx);
            if ((s.flags & OTB_F_ANN_BEAT) && s.idx >= 2u * OTB_FS_HZ + 54u) {
                atomic_fetch_add(&g_true_beats, 1u);
                push(EV_TRUTH, s.idx, g_ann[s.idx % g_ecg.n], 0, 0);
                verdicts(out, sync_on_r(&g_trk, ideal / 1000u, out, 8));
            }
            sync_gate_sample(&gate, s.idx, s.v);
            rdetect_beat_t b;
            if (rdetect_step(&det, s.v, &b)) {
                alarms_beat(&alm, b.n_peak);
                uint32_t hr = alarms_hr_x10(&alm);
                atomic_store(&g_hr_x10, hr);
                push(EV_BEAT, b.n_peak, b.n_cross, b.n_detect, hr);
                sync_gate_reason_t why = sync_gate_permit(&gate, b.n_peak);
                uint64_t r_est = ideal_ns(b.n_peak), before = now_ns();
                if (why != SG_PERMIT) {
                    atomic_fetch_add(&g_gated, 1u);   /* saturated / lead-off: no shock */
                    push(EV_GATE, b.n_peak, (uint32_t)why, 0, 0);
                } else if (sync_interlock_permit(r_est / 1000u, before / 1000u, g_limit_us)) {
                    uint64_t edge = now_ns();   /* the shock line edge would be driven here */
                    hist_add(&g_eps, edge - before);
                    if (edge - r_est > g_limit_us * 1000u)
                        atomic_fetch_add(&g_escapes, 1u);
                    push(EV_SHOCK, b.n_peak, 0, 0, (int64_t)((edge - r_est) / 1000u));
                    verdicts(out, sync_on_shock(&g_trk, edge / 1000u, out, 8));
                } else {
                    atomic_fetch_add(&g_skips, 1u);
                    push(EV_SKIP, b.n_peak, 0, 0, (int64_t)((before - r_est) / 1000u) - (int64_t)g_limit_us);
                }
            }
            alarm_change_t c;
            if (alarms_step(&alm, s.idx, s.v, &c)) {
                for (uint32_t bit = 1; bit <= ALM_LEADOFF; bit <<= 1) {
                    if (c.raised & bit)
                        push(EV_ALARM, s.idx, bit, 1, 0);
                    if (c.cleared & bit)
                        push(EV_ALARM, s.idx, bit, 0, 0);
                }
            }
            uint64_t t = now_ns();
            hist_add(&g_age, t > ideal ? t - ideal : 0);
            verdicts(out, sync_poll(&g_trk, t / 1000u, out, 8));
        }
    }
    return NULL;
}

static void *hog(void *arg)
{
    (void)arg;
    volatile uint64_t x = 1;
    for (;;) {
        if (atomic_load(&g_hog_on)) {
            for (int i = 0; i < 1000000; i++)
                x = x * 6364136223846793005ull + 1442695040888963407ull;
        } else {
            struct timespec ts = { 0, 50000000 };
            nanosleep(&ts, NULL);
        }
    }
    return NULL;
}

static void *commands(void *arg)
{
    (void)arg;
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "hog on", 6))
            atomic_store(&g_hog_on, 1);
        else if (!strncmp(line, "hog off", 7))
            atomic_store(&g_hog_on, 0);
        else if (!strncmp(line, "fault asystole", 14))
            atomic_store(&g_fault, FAULT_ASYSTOLE);
        else if (!strncmp(line, "fault leadoff", 13))
            atomic_store(&g_fault, FAULT_LEADOFF);
        else if (!strncmp(line, "fault normal", 12))
            atomic_store(&g_fault, FAULT_NORMAL);
        else if (!strncmp(line, "mode watch", 10))
            atomic_store(&g_watch_mode, 1);
        else if (!strncmp(line, "mode sync", 9))
            atomic_store(&g_watch_mode, 0);
    }
    return NULL;
}

static void print_hist(const char *name, const hist_t *h, int comma)
{
    printf("\"%s\":{\"p50_us\":%.1f,\"p99_us\":%.1f,\"max_us\":%.1f}%s", name,
           (double)hist_quantile(h, 500) / 1e3, (double)hist_quantile(h, 990) / 1e3, (double)h->max / 1e3,
           comma ? "," : "");
}

#define HISTLEN 2048u   /* reporter's private copy of recent samples, for the classifier */

static void *reporter(void *arg)
{
    (void)arg;
    otb_reader_t rd;
    otb_reader_init(&rd, g_ring);
    static int16_t hist[HISTLEN];
    static cnn_ws_t ws;
    uint32_t pending[64], npend = 0;
    uint32_t latest = 0;
    uint64_t next_stats = now_ns() + 1000000000ull;

    printf("{\"type\":\"hello\",\"source\":\"dev\",\"record\":\"%s\",\"fs\":%u,\"mode\":\"sync\",\"limit_ms\":%.0f,"
           "\"env\":\"%s\"}\n", g_rec, OTB_FS_HZ, (double)g_limit_us / 1e3, g_env);
    for (;;) {
        struct timespec ts = { 0, 50000000 };
        nanosleep(&ts, NULL);

        /* ECG batch */
        otb_sample_t s;
        int first = 1;
        while (otb_ring_read(g_ring, &rd, &s) == OTB_RD_OK) {
            if (first) {
                printf("{\"type\":\"ecg\",\"idx0\":%u,\"v\":[%d", s.idx, s.v);
                first = 0;
            } else {
                printf(",%d", s.v);
            }
            hist[s.idx % HISTLEN] = s.v;
            latest = s.idx;
        }
        if (!first)
            printf("]}\n");

        /* safety-path events */
        otb_event_t e;
        while (evq_pop(g_q, &e)) {
            switch (e.type) {
            case EV_BEAT:
                printf("{\"type\":\"beat\",\"idx\":%u,\"cross_idx\":%u,\"detect_idx\":%u,\"hr_x10\":%lld}\n", e.idx,
                       e.a, e.b, (long long)e.v);
                if (npend < 64)
                    pending[npend++] = e.idx;
                break;
            case EV_TRUTH:
                printf("{\"type\":\"truth\",\"idx\":%u,\"sym\":\"%c\"}\n", e.idx, (char)e.a);
                break;
            case EV_SHOCK:
                printf("{\"type\":\"shock\",\"r_est_idx\":%u,\"edge_after_r_est_us\":%lld}\n", e.idx, (long long)e.v);
                break;
            case EV_GATE:
                printf("{\"type\":\"gate\",\"r_est_idx\":%u,\"reason\":\"%s\"}\n", e.idx,
                       sync_gate_reason_name((sync_gate_reason_t)e.a));
                break;
            case EV_SKIP:
                printf("{\"type\":\"skip\",\"r_est_idx\":%u,\"late_by_us\":%lld}\n", e.idx, (long long)e.v);
                break;
            case EV_VERDICT:
                printf("{\"type\":\"verdict\",\"verdict\":\"%s\",\"r_idx\":%u,\"delay_us\":%lld}\n",
                       sync_verdict_name((sync_verdict_t)e.a), e.idx, (long long)e.v);
                break;
            case EV_ALARM:
                printf("{\"type\":\"alarm\",\"name\":\"%s\",\"state\":\"%s\",\"idx\":%u}\n",
                       alarm_name(e.a), e.b ? "raised" : "cleared", e.idx);
                break;
            default:
                break;
            }
        }

        /* advisory classification once 128 samples after the beat have arrived */
        uint32_t keep = 0;
        for (uint32_t i = 0; i < npend; i++) {
            uint32_t r = pending[i];
            if (r < 128u || latest - r > HISTLEN - 300u)
                continue;   /* too early in the stream, or too old: drop */
            if (r + 128u > latest) {
                pending[keep++] = r;
                continue;
            }
            int16_t w[CNN_IN];
            for (uint32_t k = 0; k < CNN_IN; k++)
                w[k] = hist[(r - 128u + k) % HISTLEN];
            float in[CNN_IN], lg[CNN_CLASSES];
            cnn_prepare(w, in);
            int c = cnn_forward(&ws, in, lg);
            printf("{\"type\":\"advisory\",\"idx\":%u,\"class\":\"%s\",\"logits\":[%.3f,%.3f,%.3f,%.3f,%.3f]}\n", r,
                   cnn_class_name(c), (double)lg[0], (double)lg[1], (double)lg[2], (double)lg[3], (double)lg[4]);
        }
        npend = keep;

        uint64_t now = now_ns();
        if (now >= next_stats) {
            next_stats += 1000000000ull;
            uint32_t tb = atomic_load(&g_true_beats);
            uint32_t *cnt = g_trk.count;
            printf("{\"type\":\"stats\",\"beats\":%u,\"shockable_pct\":%.2f,\"skips\":%u,\"gated\":%u,\"escapes\":%u,"
                   "\"hog\":%d,\"fault\":%d,\"mode\":\"%s\",\"dropped_events\":%u,", tb,
                   tb ? 100.0 * cnt[SV_ON_BEAT] / tb : 0.0, atomic_load(&g_skips), atomic_load(&g_gated), atomic_load(&g_escapes),
                   atomic_load(&g_hog_on), atomic_load(&g_fault),
                   atomic_load(&g_watch_mode) ? "watch" : "sync", atomic_load(&g_q->dropped));
            print_hist("wake", &g_wake, 1);
            print_hist("age", &g_age, 1);
            print_hist("shock", &g_shock, 1);
            print_hist("eps", &g_eps, 1);
            printf("\"counts\":{");
            for (int v = 0; v < SV__COUNT; v++)
                printf("\"%s\":%u%s", sync_verdict_name((sync_verdict_t)v), cnt[v], v + 1 < SV__COUNT ? "," : "}}\n");
            printf("{\"type\":\"health\",\"procs\":[{\"name\":\"otb_live (dev host, one process)\",\"state\":\"running\","
                   "\"restarts\":0,\"last_restart_ms\":null}]}\n");
        }
        fflush(stdout);
    }
    return NULL;
}

static int start(pthread_t *t, void *(*fn)(void *), int fifo_prio)
{
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256u * 1024u);
    if (fifo_prio > 0) {
        struct sched_param sp = { .sched_priority = fifo_prio };
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, SCHED_FIFO);
        pthread_attr_setschedparam(&a, &sp);
        if (pthread_create(t, &a, fn, NULL) == 0)
            return 1;   /* real-time priority granted */
        pthread_attr_setinheritsched(&a, PTHREAD_INHERIT_SCHED);   /* fall back: normal policy */
    }
    return pthread_create(t, &a, fn, NULL) == 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
    int c;
    while ((c = getopt(argc, argv, "r:L:E:")) != -1) {
        if (c == 'r')
            g_rec = optarg;
        else if (c == 'L')
            g_limit_us = 1000ull * strtoull(optarg, NULL, 10);
        else if (c == 'E')
            g_env = optarg;
        else
            return 2;
    }
    if (!g_rec) {
        fprintf(stderr, "usage: %s -r RECBASE [-L limit_ms] [-E env]\n", argv[0]);
        return 2;
    }
    char p1[1024], p2[1024];
    snprintf(p1, sizeof p1, "%s.ecg", g_rec);
    snprintf(p2, sizeof p2, "%s.ann", g_rec);
    otb_anns_t ann;
    if (otb_load_ecg(p1, &g_ecg) || otb_load_ann(p2, &ann)) {
        fprintf(stderr, "otb_live: cannot load %s\n", g_rec);
        return 1;
    }
    g_ann = calloc(g_ecg.n, 1);
    g_ring = calloc(1, sizeof *g_ring);
    g_q = calloc(1, sizeof *g_q);
    if (!g_ann || !g_ring || !g_q)
        return 1;
    for (uint32_t i = 0; i < ann.n; i++)
        if (ann.a[i].sample < g_ecg.n)
            g_ann[ann.a[i].sample] = (unsigned char)ann.a[i].sym;
    otb_ring_init(g_ring);
    evq_init(g_q);
    hist_init(&g_wake);
    hist_init(&g_age);
    hist_init(&g_shock);
    hist_init(&g_eps);
    sync_tracker_init(&g_trk, g_limit_us);
    sem_init(&g_sem, 0, 0);
    mlockall(MCL_CURRENT | MCL_FUTURE);
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    g_ncpu = nc > 0 && nc < 64 ? (int)nc : 1;

    pthread_t th[70];
    int n = 0, rt = 0;
    for (int i = 0; i < g_ncpu; i++)
        start(&th[n++], hog, 0);
    g_t0 = now_ns() + 100000000ull;
    rt += start(&th[n++], consumer, 62) == 1;
    rt += start(&th[n++], producer, 50) == 1;
    start(&th[n++], reporter, 0);
    start(&th[n++], commands, 0);
    fprintf(stderr, "otb_live: %s, %d hog threads ready, real-time priority %s\n", g_rec, g_ncpu,
            rt == 2 ? "granted" : "not available (normal scheduling)");
    pthread_join(th[n - 2], NULL);   /* reporter runs forever */
    return 0;
}
