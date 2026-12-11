/* otb_sync: Sync-mode timing benchmark, plain POSIX so the SAME source builds for
 * QNX 8.0 (qcc) and, as a Linux port kept for portability, Linux (gcc). No Linux results
 * are published, per the organisers' licence guidance. The QNX-native multi-process
 * system lives in targets/qnx.
 *
 *   producer thread  wakes at 360 Hz on absolute deadlines (clock_nanosleep), pushes the
 *                    next MIT-BIH sample into the ring, posts a semaphore
 *   consumer thread  drains the ring, runs the R detector and, when a beat is detected,
 *                    applies the skip-if-late interlock: the shock line fires only if it can
 *                    still land within the window of the detector's R estimate; otherwise
 *                    the beat is skipped. The edge is re-timestamped after firing and any
 *                    shock that still landed late is counted as an escape.
 *   hog threads      optional CPU load, at a priority between the two above, or normal
 *   main thread      FIFO 41 (just above the hogs) so it can always end the run
 *
 * With -T, the consumer does not drive the edge itself: it asks a separate driver process
 * (therapy.c) to shock, and the shock happens when the driver acts. -T pi / -T fixed
 * (QNX): MsgSend to a normal channel or to one created with _NTO_CHF_FIXED_PRIORITY;
 * -T socket (Linux): a Unix socket to a daemon. Each act is judged at the time it really
 * happened; epsilon then measures interlock check -> driver act. -K adds the deadline
 * check: each request carries the end of its window and the driver refuses it once past.
 *
 * Ground truth: a heartbeat happens at the IDEAL time of its annotated sample
 * (t0 + idx/360 s), when a real ADC would have sampled it. Producer lateness therefore
 * counts against the system, as it would on real hardware.
 *
 * Usage: otb_sync -r ml/data/bin/201 [-s 60] [-o 0] [-p fifo|other] [-H 4] [-c shocks.csv]
 *                 [-j summary.json] [-L 60] [-T pi|fixed|socket]
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "../../core/alarms.h"
#include "../../core/histogram.h"
#include "../../core/otbfile.h"
#include "../../core/rdetect.h"
#include "../../core/ring.h"
#include "../../core/sync.h"
#include "therapy.h"

#define PRIO_PRODUCER 50
#define PRIO_CONSUMER 62
#define PRIO_HOG      40
#define MAX_RESULTS   65536u

typedef struct {
    const char *rec;
    uint32_t    seconds, offset_s, hogs;
    int         fifo;
    uint64_t    limit_us;
    const char *csv, *json;
    const char *env;   /* where this ran, stamped into every result (e.g. "WSL2 VM, ...") */
    th_mode_t   therapy;
    int         check_deadline;
} opts_t;

static opts_t        g_o;
static otb_ecg_t     g_ecg;
static unsigned char *g_is_r;      /* per-sample: 1 if an annotated beat sits here */
static otb_ring_t   *g_ring;
static sem_t         g_sem;
static uint64_t      g_t0;         /* ns, ideal time of sample 0 */
static atomic_int    g_stop;
static atomic_int    g_producer_done;
static atomic_uint   g_hog_timeouts;  /* hogs that stopped on their own deadline */

static hist_t g_wake;              /* producer: actual wake - deadline */
static hist_t g_age;               /* consumer: processed - ideal sample time */
static hist_t g_shock;             /* shock - true R, ON-time and late shocks */
static hist_t g_eps;               /* epsilon: interlock check -> shock edge */
static hist_t g_blk;               /* -T: how long the consumer was blocked in one request */

static uint32_t      g_true_beats;  /* annotated beats after the detector warm-up, as seen by the consumer */
static uint32_t      g_ann_beats;   /* the same, counted from the annotations (= g_true_beats unless samples were lost) */
static uint64_t      g_lost;        /* samples the consumer lost to ring overrun */
static uint32_t      g_inhibited;   /* beats skipped by the skip-if-late interlock */
static uint32_t      g_escapes;     /* permitted, but the edge still landed past the window */
static uint32_t      g_gated;       /* beats blocked by the signal-quality gate (bad signal) */
#define WARMUP_SAMPLES (2u * OTB_FS_HZ + 54u)   /* detector learning period + match tolerance */

/* -T: requests to the driver process and what became of them */
#define CHECK_RING 1024u
static uint64_t      g_check_ns[CHECK_RING];   /* interlock check time, by request number */
static uint32_t      g_sent, g_send_failed, g_reply_timeouts, g_acted_in_run;

static sync_result_t g_res[MAX_RESULTS];
static uint32_t      g_nres;
static sync_tracker_t g_trk;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static struct timespec to_ts(uint64_t ns)
{
    struct timespec ts = { (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
    return ts;
}

static uint64_t ideal_ns(uint32_t i) { return g_t0 + (uint64_t)i * 1000000000ull / OTB_FS_HZ; }

static int set_prio(pthread_attr_t *a, int prio)
{
    /* small fixed stacks: with mlockall(MCL_FUTURE) every stack is locked in RAM */
    if (pthread_attr_setstacksize(a, 256u * 1024u))
        return -1;
    if (!g_o.fifo)
        return 0;
    struct sched_param sp = { .sched_priority = prio };
    if (pthread_attr_setinheritsched(a, PTHREAD_EXPLICIT_SCHED) ||
        pthread_attr_setschedpolicy(a, SCHED_FIFO) || pthread_attr_setschedparam(a, &sp))
        return -1;
    return 0;
}

static void *producer(void *arg)
{
    (void)arg;
    uint32_t first = g_o.offset_s * OTB_FS_HZ;
    uint32_t n = g_o.seconds * OTB_FS_HZ;
    for (uint32_t i = 0; i < n && !atomic_load(&g_stop); i++) {
        uint64_t dl = ideal_ns(i);
        struct timespec ts = to_ts(dl);
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
            ;
        uint64_t t = now_ns();
        hist_add(&g_wake, t > dl ? t - dl : 0);
        otb_sample_t s;
        s.v = g_ecg.v[first + i];
        s.flags = g_is_r[first + i] ? OTB_F_ANN_BEAT : 0;
        s.idx = i;
        s.ts_ns = t;
        otb_ring_push(g_ring, &s);
        sem_post(&g_sem);
    }
    atomic_store(&g_producer_done, 1);
    sem_post(&g_sem);
    return NULL;
}

static void record(const sync_result_t *r, uint32_t k)
{
    for (uint32_t i = 0; i < k; i++) {
        if (r[i].verdict != SV_MISSED && r[i].verdict != SV_SPURIOUS && r[i].delay_us >= 0)
            hist_add(&g_shock, (uint64_t)r[i].delay_us * 1000u);
        if (g_nres < MAX_RESULTS)
            g_res[g_nres++] = r[i];
    }
}

/* Feed the driver's acts up to time `upto` to the tracker, in the order they happened. */
static void feed_acts(uint64_t upto, sync_result_t *out)
{
    th_act_t a;
    while (th_peek(&a) && a.act_ns <= upto) {
        th_pop();
        g_acted_in_run++;
        hist_add(&g_eps, a.act_ns - g_check_ns[a.seq % CHECK_RING]);
        if (a.act_ns - a.r_est_ns > g_o.limit_us * 1000u)
            g_escapes++;
        record(out, sync_on_shock(&g_trk, a.act_ns / 1000u, out, 8));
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
    sync_result_t out[8];
    for (;;) {
        while (sem_wait(&g_sem) == -1 && errno == EINTR)
            ;
        otb_sample_t s;
        while (otb_ring_read(g_ring, &rd, &s) == OTB_RD_OK) {
            uint64_t ideal = ideal_ns(s.idx);
            if (g_o.therapy)
                feed_acts(ideal, out);   /* acts before this sample's time come first */
            if ((s.flags & OTB_F_ANN_BEAT) && s.idx >= WARMUP_SAMPLES) {
                g_true_beats++;
                record(out, sync_on_r(&g_trk, ideal / 1000u, out, 8));
            }
            sync_gate_sample(&gate, s.idx, s.v);
            rdetect_beat_t b;
            int detected = rdetect_step(&det, s.v, &b);
            if (detected && sync_gate_permit(&gate, b.n_peak) != SG_PERMIT) {
                g_gated++;                              /* saturated / lead-off: no shock */
                detected = 0;
            }
            if (detected) {
                /* The detector's own R estimate: the true R is unknown on a live system. */
                uint64_t r_est = ideal_ns(b.n_peak);
                uint64_t before = now_ns();
                if (sync_interlock_permit(r_est / 1000u, before / 1000u, g_o.limit_us) && g_o.therapy) {
                    /* ask the driver; wait for its reply no longer than the window */
                    uint32_t seq = ++g_sent;
                    g_check_ns[seq % CHECK_RING] = before;
                    int r = th_fire(seq, r_est, r_est + g_o.limit_us * 1000u);
                    hist_add(&g_blk, now_ns() - before);
                    if (r < 0)
                        g_send_failed++;
                    else if (r == 0)
                        g_reply_timeouts++;
                } else if (sync_interlock_permit(r_est / 1000u, before / 1000u, g_o.limit_us)) {
                    /* the shock line edge would be driven here */
                    uint64_t edge = now_ns();
                    hist_add(&g_eps, edge - before);
                    if (edge - r_est > g_o.limit_us * 1000u)
                        g_escapes++;
                    record(out, sync_on_shock(&g_trk, edge / 1000u, out, 8));
                } else {
                    g_inhibited++;                      /* skip this beat, wait for the next */
                }
            }
            uint64_t t = now_ns();
            hist_add(&g_age, t > ideal ? t - ideal : 0);
            /* with a driver, judge on the data's clock: acts are fed in sample time order */
            record(out, sync_poll(&g_trk, (g_o.therapy ? ideal : t) / 1000u, out, 8));
        }
        if (atomic_load(&g_producer_done) && otb_ring_read(g_ring, &rd, &s) == OTB_RD_EMPTY)
            break;
    }
    if (g_o.therapy)
        feed_acts(now_ns(), out);
    record(out, sync_poll(&g_trk, UINT64_MAX / 2, out, 8));
    g_lost = rd.dropped;
    return NULL;
}

/* Hogs also stop on their own HOG_GRACE_NS after the run's planned end. FIFO hogs on every
 * CPU freeze everything below them (shell, sshd); if the run ever got stuck, the machine
 * would stay frozen. With this it recovers, and the counters show where the run stuck. */
#define HOG_GRACE_NS 5000000000ull
static uint64_t g_hog_until;

static void *hog(void *arg)
{
    (void)arg;
    volatile uint64_t x = 1;
    for (uint32_t i = 0; !atomic_load(&g_stop); i++) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        if ((i & 0xFFFFu) == 0 && now_ns() > g_hog_until) {
            atomic_fetch_add(&g_hog_timeouts, 1u);
            break;
        }
    }
    return NULL;
}

static void usage(const char *p)
{
    fprintf(stderr, "usage: %s -r RECBASE [-s secs] [-o offset_s] [-p fifo|other] [-H hogs]"
                    " [-L limit_ms] [-c shocks.csv] [-j summary.json] [-E \"environment label\"]"
#ifdef __QNX__
                    " [-T pi|fixed [-K]]\n", p);
#else
                    " [-T socket [-K]]\n", p);
#endif
}

static int parse(int argc, char **argv)
{
    g_o.seconds = 60;
    g_o.limit_us = SYNC_DEFAULT_LIMIT_US;
    g_o.fifo = 1;
    int c;
    g_o.env = "unlabelled environment";
    while ((c = getopt(argc, argv, "r:s:o:p:H:L:c:j:E:T:K")) != -1) {
        switch (c) {
        case 'T':
            if (th_mode_parse(optarg, &g_o.therapy))
                return -1;
            break;
        case 'K': g_o.check_deadline = 1; break;   /* driver refuses requests past their deadline */
        case 'E': g_o.env = optarg; break;
        case 'r': g_o.rec = optarg; break;
        case 's': g_o.seconds = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'o': g_o.offset_s = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'p': g_o.fifo = strcmp(optarg, "other") != 0; break;
        case 'H': g_o.hogs = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'L': g_o.limit_us = 1000ull * strtoull(optarg, NULL, 10); break;
        case 'c': g_o.csv = optarg; break;
        case 'j': g_o.json = optarg; break;
        default: return -1;
        }
    }
    return g_o.rec && g_o.seconds > 0 && g_o.hogs <= 64 ? 0 : -1;
}

static void print_hist(FILE *f, const char *name, const hist_t *h, int last)
{
    fprintf(f, "  \"%s\": {\"count\": %llu, \"p50_us\": %.1f, \"p99_us\": %.1f, \"p999_us\": %.1f, \"max_us\": %.1f}%s\n",
            name, (unsigned long long)h->count, (double)hist_quantile(h, 500) / 1e3,
            (double)hist_quantile(h, 990) / 1e3, (double)hist_quantile(h, 999) / 1e3,
            (double)h->max / 1e3, last ? "" : ",");
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--therapyd"))
        return th_driver_main(argc, argv);   /* this process is the driver */
    if (parse(argc, argv)) {
        usage(argv[0]);
        return 2;
    }
    char p1[1024], p2[1024];
    snprintf(p1, sizeof p1, "%s.ecg", g_o.rec);
    snprintf(p2, sizeof p2, "%s.ann", g_o.rec);
    otb_anns_t ann;
    if (otb_load_ecg(p1, &g_ecg) || otb_load_ann(p2, &ann)) {
        fprintf(stderr, "otb_sync: cannot load %s\n", g_o.rec);
        return 1;
    }
    uint64_t need = (uint64_t)(g_o.offset_s + g_o.seconds) * OTB_FS_HZ;
    if (need > g_ecg.n) {
        fprintf(stderr, "otb_sync: record has only %u s\n", g_ecg.n / OTB_FS_HZ);
        return 1;
    }
    g_is_r = calloc(g_ecg.n, 1);
    g_ring = calloc(1, sizeof *g_ring);
    if (!g_is_r || !g_ring)
        return 1;
    for (uint32_t i = 0; i < ann.n; i++)
        if (ann.a[i].sample < g_ecg.n)
            g_is_r[ann.a[i].sample] = 1;
    for (uint32_t i = WARMUP_SAMPLES; i < g_o.seconds * OTB_FS_HZ; i++)
        g_ann_beats += g_is_r[g_o.offset_s * OTB_FS_HZ + i];
    otb_ring_init(g_ring);
    hist_init(&g_wake);
    hist_init(&g_age);
    hist_init(&g_shock);
    hist_init(&g_eps);
    hist_init(&g_blk);
    sync_tracker_init(&g_trk, g_o.limit_us);
    if (sem_init(&g_sem, 0, 0)) {
        perror("sem_init");
        return 1;
    }

    if (g_o.therapy && th_start(g_o.therapy, argv[0], g_o.check_deadline))   /* before our priority goes up */
        return 1;
    int locked = mlockall(MCL_CURRENT | MCL_FUTURE) == 0;

    /* main creates the threads and ends the run. With FIFO hogs on every CPU nothing at
     * normal priority may ever run again, so main
     * waits just above the hogs. It only sleeps in pthread_join; the measured threads are
     * unaffected. */
    if (g_o.fifo) {
        struct sched_param mp = { .sched_priority = PRIO_HOG + 1 };
        int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &mp);
        if (e) {
            fprintf(stderr, "otb_sync: main thread SCHED_FIFO %d: %s\n", PRIO_HOG + 1, strerror(e));
            return 1;
        }
    }
    pthread_t hogs[64], tp, tc;
    pthread_attr_t ap, ac, ah;
    pthread_attr_init(&ap);
    pthread_attr_init(&ac);
    pthread_attr_init(&ah);
    if (set_prio(&ap, PRIO_PRODUCER) || set_prio(&ac, PRIO_CONSUMER) || set_prio(&ah, PRIO_HOG)) {
        fprintf(stderr, "otb_sync: cannot set SCHED_FIFO attributes\n");
        return 1;
    }
    g_hog_until = now_ns() + (uint64_t)g_o.seconds * 1000000000ull + 100000000ull + HOG_GRACE_NS;
    for (uint32_t i = 0; i < g_o.hogs; i++) {
        int e = pthread_create(&hogs[i], &ah, hog, NULL);
        if (e) {
            fprintf(stderr, "otb_sync: hog thread: %s%s\n", strerror(e),
                    e == EPERM ? " (SCHED_FIFO needs privileges: try -p other or run as root)" : "");
            atomic_store(&g_stop, 1);
            return 1;
        }
    }

    g_t0 = now_ns() + 100000000ull; /* start 100 ms from now */
    int e = pthread_create(&tc, &ac, consumer, NULL);
    if (!e)
        e = pthread_create(&tp, &ap, producer, NULL);
    if (e) {
        fprintf(stderr, "otb_sync: thread: %s%s\n", strerror(e),
                e == EPERM ? " (SCHED_FIFO needs privileges: try -p other or run as root)" : "");
        atomic_store(&g_stop, 1);
        return 1;
    }
    pthread_join(tp, NULL);
    pthread_join(tc, NULL);
    atomic_store(&g_stop, 1);
    for (uint32_t i = 0; i < g_o.hogs; i++)
        pthread_join(hogs[i], NULL);
    uint32_t acted_total = 0, refused = 0;
    if (g_o.therapy) {
        th_stop(3000);   /* the load is gone: let the driver act on whatever it still holds */
        acted_total = th_acted();
        refused = th_refused();
    }

    uint32_t *cnt = g_trk.count;
    uint32_t shocks = cnt[SV_ON_BEAT] + cnt[SV_LATE] + cnt[SV_VULNERABLE] + cnt[SV_EARLY] + cnt[SV_SPURIOUS];
    const char *base = strrchr(g_o.rec, '/') ? strrchr(g_o.rec, '/') + 1 : g_o.rec;

    printf("environment: %s\n", g_o.env);
    if (atomic_load(&g_hog_timeouts))
        printf("WARNING: the run overran; %u hog(s) stopped on their own deadline\n", atomic_load(&g_hog_timeouts));
    printf("record %s, %u s from %u s, policy %s, %u hog thread(s), mlockall %s\n", base, g_o.seconds,
           g_o.offset_s, g_o.fifo ? "SCHED_FIFO" : "SCHED_OTHER", g_o.hogs, locked ? "ok" : "failed");
    double shockable = g_true_beats ? 100.0 * cnt[SV_ON_BEAT] / g_true_beats : 0.0;
    printf("beats %u: shocked within window %.2f%%, skipped by interlock %u, blocked by signal gate %u, escapes %u\n",
           g_true_beats, shockable, g_inhibited, g_gated, g_escapes);
    if (g_lost || g_ann_beats != g_true_beats)
        printf("the consumer lost %llu samples to ring overrun: it saw %u of the %u annotated beats\n",
               (unsigned long long)g_lost, g_true_beats, g_ann_beats);
    printf("shocks %u: on_beat %u, late %u, VULNERABLE %u, early %u, spurious %u; missed beats %u\n", shocks,
           cnt[SV_ON_BEAT], cnt[SV_LATE], cnt[SV_VULNERABLE], cnt[SV_EARLY], cnt[SV_SPURIOUS], cnt[SV_MISSED]);
    printf("time to shock (R -> edge, delivered shocks)  p50 %.1f ms  p99 %.1f ms  max %.1f ms\n", (double)hist_quantile(&g_shock, 500) / 1e6,
           (double)hist_quantile(&g_shock, 990) / 1e6, (double)g_shock.max / 1e6);
    printf("timer wake latency   p50 %.1f us  p99 %.1f us  max %.1f us\n", (double)hist_quantile(&g_wake, 500) / 1e3,
           (double)hist_quantile(&g_wake, 990) / 1e3, (double)g_wake.max / 1e3);
    printf("sample age at use    p50 %.1f us  p99 %.1f us  max %.1f us\n", (double)hist_quantile(&g_age, 500) / 1e3,
           (double)hist_quantile(&g_age, 990) / 1e3, (double)g_age.max / 1e3);
    if (g_o.therapy)
        printf("therapyd (%s, %s, deadline check %s): requests %u, send failed %u, no reply within the window %u,"
               " acted during the run %u, acted after the run %u, stale, refused %u, never acted %u\n",
               th_mode_name(g_o.therapy), th_driver_policy(), g_o.check_deadline ? "ON" : "off", g_sent, g_send_failed,
               g_reply_timeouts, g_acted_in_run, acted_total - g_acted_in_run, refused, g_sent - acted_total - refused);
    if (g_o.therapy)
        printf("sender blocked per request  p50 %.1f us  p99 %.1f us  max %.1f us\n", (double)hist_quantile(&g_blk, 500) / 1e3,
               (double)hist_quantile(&g_blk, 990) / 1e3, (double)g_blk.max / 1e3);
    printf("epsilon check->%s  p50 %.2f us  p99 %.2f us  max %.2f us\n", g_o.therapy ? "driver act" : "edge", (double)hist_quantile(&g_eps, 500) / 1e3,
           (double)hist_quantile(&g_eps, 990) / 1e3, (double)g_eps.max / 1e3);

    if (g_o.csv) {
        FILE *f = fopen(g_o.csv, "w");
        if (f) {
            fprintf(f, "verdict,r_us,shock_us,delay_us\n");
            for (uint32_t i = 0; i < g_nres; i++)
                fprintf(f, "%s,%llu,%llu,%lld\n", sync_verdict_name(g_res[i].verdict),
                        (unsigned long long)(g_res[i].r_us ? g_res[i].r_us - g_t0 / 1000u : 0),
                        (unsigned long long)(g_res[i].shock_us ? g_res[i].shock_us - g_t0 / 1000u : 0),
                        (long long)g_res[i].delay_us);
            fclose(f);
        }
    }
    if (g_o.json) {
        FILE *f = fopen(g_o.json, "w");
        if (f) {
            fprintf(f, "{\n  \"environment\": \"%s\",\n", g_o.env);
            fprintf(f, "  \"record\": \"%s\", \"seconds\": %u, \"offset_s\": %u, \"policy\": \"%s\", \"hogs\": %u,\n",
                    base, g_o.seconds, g_o.offset_s, g_o.fifo ? "fifo" : "other", g_o.hogs);
            fprintf(f, "  \"limit_ms\": %.1f, \"mlockall\": %s,\n", (double)g_o.limit_us / 1e3, locked ? "true" : "false");
            if (g_o.therapy)
                fprintf(f, "  \"therapy\": {\"mode\": \"%s\", \"driver\": \"%s\", \"deadline_check\": %s, \"requests\": %u,"
                           " \"send_failed\": %u, \"reply_timeouts\": %u, \"acted_in_run\": %u, \"acted_after_run\": %u,"
                           " \"refused_stale\": %u, \"never_acted\": %u},\n",
                        th_mode_name(g_o.therapy), th_driver_policy(), g_o.check_deadline ? "true" : "false", g_sent,
                        g_send_failed, g_reply_timeouts, g_acted_in_run, acted_total - g_acted_in_run, refused,
                        g_sent - acted_total - refused);
            fprintf(f, "  \"true_beats\": %u, \"shockable_pct\": %.3f, \"inhibited\": %u, \"gated\": %u, \"escapes\": %u,\n",
                    g_true_beats, shockable, g_inhibited, g_gated, g_escapes);
            fprintf(f, "  \"annotated_beats\": %u, \"samples_lost\": %llu,\n", g_ann_beats, (unsigned long long)g_lost);
            fprintf(f, "  \"verdicts\": {");
            for (int v = 0; v < SV__COUNT; v++)
                fprintf(f, "\"%s\": %u%s", sync_verdict_name((sync_verdict_t)v), cnt[v], v + 1 < SV__COUNT ? ", " : "},\n");
            print_hist(f, "shock_delay", &g_shock, 0);
            print_hist(f, "timer_wake", &g_wake, 0);
            print_hist(f, "sample_age", &g_age, 0);
            if (g_o.therapy)
                print_hist(f, "sender_blocked", &g_blk, 0);
            fprintf(f, "  \"hog_deadline_stops\": %u,\n", atomic_load(&g_hog_timeouts));
            print_hist(f, "epsilon", &g_eps, 1);
            fprintf(f, "}\n");
            fclose(f);
        }
    }
    return 0;
}
