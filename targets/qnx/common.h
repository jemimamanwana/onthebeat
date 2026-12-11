/* Shared definitions for the QNX-native processes of On the Beat.
 *
 * Three shared-memory objects, each with exactly one writer:
 *   /otb_ring   sample ring (core/ring.h)           writer: ecg_src
 *   /otb_state  safety-path results and control    writers: one field group per process (below)
 *   /otb_ai     advisory classifier output         writer: ai_analyst
 * ai_analyst maps /otb_ring and /otb_state PROT_READ: the advisory process cannot write
 * anything the safety path reads.
 *
 * Notification is by pulses: ecg_src -> syncd/guardian after every block of samples,
 * ai_analyst -> supervisor as a heartbeat, supervisor's reaper thread -> supervisor on a
 * child's death. Readers of /otb_state (vitalsd) may see a histogram mid-update; that only
 * affects what is displayed, never the safety path.
 */
#ifndef OTB_QNX_COMMON_H
#define OTB_QNX_COMMON_H

#include <stdatomic.h>
#include <stdint.h>
#include <sys/neutrino.h>
#include <sys/types.h>

#include "../../core/evq.h"
#include "../../core/histogram.h"
#include "../../core/otb.h"
#include "../../core/ring.h"
#include "../../core/sync.h"

#define OTB_SHM_RING   "/otb_ring"
#define OTB_SHM_STATE  "/otb_state"
#define OTB_SHM_AI     "/otb_ai"
#define OTB_SHM_THERAPY "/otb_therapy"

/* name_attach() names, visible under /dev/name/local/ */
#define OTB_NAME_SUPERVISOR "otb_supervisor"
#define OTB_NAME_SYNCD      "otb_syncd"
#define OTB_NAME_GUARDIAN   "otb_guardian"

/* SCHED_FIFO priorities (listed in docs/QNX_EVIDENCE.md) */
#define PRIO_SUPERVISOR 63
#define PRIO_SYNCD      62
#define PRIO_GUARDIAN   60
#define PRIO_ECG_SRC    50
#define PRIO_HOG        40
#define PRIO_VITALSD    30
#define PRIO_NETGUARD   22   /* supervisor's network-stack guard thread (io-sock runs at 21) */
#define PRIO_GATEWAY    20
#define PRIO_AI         10
#define PRIO_THERAPYD   10   /* the shock driver: a default-priority process (QNX default is 10) */

/* Pulse codes */
#define OTB_PC_TICK       (_PULSE_CODE_MINAVAIL + 1)  /* ecg_src's own periodic timer */
#define OTB_PC_SAMPLES    (_PULSE_CODE_MINAVAIL + 2)  /* new samples in the ring */
#define OTB_PC_HEARTBEAT  (_PULSE_CODE_MINAVAIL + 3)  /* ai_analyst is alive; value = pid */
#define OTB_PC_CHILD_DIED (_PULSE_CODE_MINAVAIL + 4)  /* value = index into state->child */
#define OTB_PC_PROC_DEATH (_PULSE_CODE_MINAVAIL + 5)  /* procmgr: some process died; value = pid */
#define OTB_PC_SUP_TICK   (_PULSE_CODE_MINAVAIL + 6)  /* supervisor's 20 ms watchdog timer */

enum { ECG_NORMAL = 0, ECG_ASYSTOLE, ECG_LEADOFF };
enum { AI_OK = 0, AI_CRASH, AI_HANG, AI_LEAK };
enum { MODE_SYNC = 0, MODE_WATCH };

#define OTB_STATE_MAGIC 0x4F545354u  /* "OTST" */
#define OTB_AI_MAGIC    0x4F544149u  /* "OTAI" */
#define OTB_SYNC_LOG    64u
#define OTB_ALARM_LOG   16u
#define OTB_AI_LOG      32u
#define OTB_MAX_CHILD   8u
#define OTB_EVLOG       256u   /* syncd's broadcast event log, read by the gateway */
#define OTB_WARMUP_SAMPLES (2u * OTB_FS_HZ + 54u)  /* detector learning + match tolerance */

typedef struct {
    char             name[16];
    _Atomic int32_t  pid;              /* 0 while not running */
    _Atomic uint32_t restarts;
    _Atomic uint32_t heartbeat_kills;  /* killed by the supervisor for a missed heartbeat */
    _Atomic int32_t  last_status;      /* waitpid status of the last death */
    _Atomic uint64_t last_death_ns;
    _Atomic uint64_t last_recovery_us; /* death -> new instance running (AI: first heartbeat) */
    _Atomic uint64_t max_recovery_us;
} otb_child_t;

/* A system service we did not start but restore when it dies: the network stack (io-sock).
 * Written only by the supervisor's netguard thread. Times are from the death notice. */
enum { SVC_UNWATCHED = 0, SVC_UP, SVC_RESTORING, SVC_FAILED };
typedef struct {
    char             name[16];
    _Atomic uint32_t state;            /* SVC_* */
    _Atomic int32_t  pid;
    _Atomic uint32_t restarts;
    _Atomic uint64_t last_death_ns;
    _Atomic uint32_t stack_us;         /* -> new io-sock has /dev/socket */
    _Atomic uint32_t addr_us;          /* -> vtnet0 has an IPv4 address again */
    _Atomic uint32_t ssh_us;           /* -> 127.0.0.1:22 accepts */
    _Atomic uint32_t dash_us;          /* -> 127.0.0.1:8080 (our gateway) accepts */
    _Atomic uint32_t max_addr_us;
    /* the safety path while the network was down (death notice -> dashboard back) */
    _Atomic uint32_t beats_during, on_beat_during, late_during, skipped_during;
    char             step[48];         /* last recovery step, for the health panel */
} otb_svc_t;

typedef struct {
    uint32_t bit;          /* ALM_* */
    uint32_t raised;       /* 1 raised, 0 cleared */
    uint32_t idx;          /* sample at which the criteria were met */
    uint32_t latency_us;   /* criteria met (ideal sample time) -> published */
} otb_alarm_ev_t;

/* One entry of a broadcast log: the writer bumps head after filling the slot; each reader
 * keeps its own position (unlike core/evq.h, which has a single consumer). */
typedef struct {
    uint32_t type;         /* EV_BEAT, EV_SHOCK, EV_SKIP, EV_GATE (core/evq.h) */
    uint32_t idx;          /* stream sample index of the R estimate */
    uint32_t a, b;
    int64_t  v;
} otb_ev_t;

typedef struct {
    uint32_t magic;
    uint32_t limit_us;               /* sync window */

    /* --- control: written by vitalsd (from /dev/beat/ctl), read by everyone --- */
    _Atomic uint32_t mode;           /* MODE_* (what the dashboard emphasises) */
    _Atomic uint32_t ecg_fault;      /* ECG_* */
    _Atomic uint32_t ai_chaos;       /* AI_* requested */
    _Atomic uint32_t ai_chaos_seq;   /* incremented per request; the AI acts on changes */

    /* --- ecg_src --- */
    _Atomic uint64_t t0_ns;          /* CLOCK_MONOTONIC ideal time of sample idx 0 */
    _Atomic uint32_t epoch;          /* incremented each time ecg_src (re)starts */
    _Atomic uint64_t samples;
    hist_t           ecg_wake;       /* timer pulse received - deadline of the oldest due sample */

    /* --- syncd --- */
    _Atomic uint32_t sync_true_beats, sync_inhibited, sync_escapes;
    _Atomic uint32_t sync_gated[4];   /* per sync_gate_reason_t (index 0 unused) */
    _Atomic uint32_t sync_leadoff;    /* signal gate sees lead-off */
    _Atomic uint32_t sync_lockout;    /* beats still locked out after lead-off */
    _Atomic uint32_t sync_count[SV__COUNT];
    hist_t           sync_shock;     /* true R -> shock edge, delivered shocks */
    hist_t           sync_eps;       /* interlock check -> edge (ClockCycles) */
    hist_t           sync_age;       /* ideal sample time -> syncd done with it */
    _Atomic uint64_t shock_edge_ns;  /* the "shock line": time of the last edge */
    _Atomic uint32_t sync_log_head;
    sync_result_t    sync_log[OTB_SYNC_LOG];
    _Atomic uint32_t sync_ev_head;
    otb_ev_t         sync_ev[OTB_EVLOG];

    /* --- syncd -> therapyd (index TH_CH_*) --- */
    _Atomic uint32_t th_pi;          /* control: 1 = send on the inheriting channel (default) */
    _Atomic uint32_t th_req[2];      /* shock requests sent */
    _Atomic uint32_t th_ok[2];       /* replied before the deadline */
    _Atomic uint32_t th_timeout[2];  /* no reply by the deadline: no shock on that beat */
    _Atomic uint32_t th_stale[2];    /* therapyd acted after syncd had given up */
    _Atomic uint32_t th_refused[2];  /* therapyd refused a request past its deadline */
    _Atomic uint32_t th_down;        /* send failed: therapyd not running */
    _Atomic uint32_t th_block_last_us[2], th_block_max_us[2];  /* syncd blocked in one request */

    /* --- guardian --- */
    _Atomic uint32_t hr_x10;
    _Atomic uint32_t alarms_active;  /* ALM_* bits */
    hist_t           guard_age;      /* ideal sample time -> guardian done with it */
    hist_t           alarm_latency;  /* criteria met -> alarm published */
    _Atomic uint32_t alarm_log_head;
    otb_alarm_ev_t   alarm_log[OTB_ALARM_LOG];

    /* --- supervisor --- */
    uint64_t         boot_ns;
    uint32_t         nchild;
    otb_child_t      child[OTB_MAX_CHILD];
    otb_svc_t        net;            /* io-sock, when started with -N */
} otb_state_t;

/* therapyd: owns the shock output. Two channels, same code behind each:
 * TH_CH_PI    plain ChannelCreate(0): the receiving thread runs at the sender's priority
 * TH_CH_FIXED ChannelCreate(_NTO_CHF_FIXED_PRIORITY): it stays at its own priority (10)
 * Every act is logged here by therapyd; syncd maps this read-only. Created by the
 * supervisor, so the log survives a therapyd restart. */
enum { TH_CH_PI = 0, TH_CH_FIXED = 1 };
#define OTB_THERAPY_MAGIC 0x4F545448u  /* "OTTH" */
#define OTB_TH_LOG        256u
typedef struct {
    _Atomic uint32_t done;  /* = slot number + 1 once the entry is complete */
    uint32_t         seq;   /* syncd's request number */
    uint32_t         ch;    /* TH_CH_* it arrived on */
    uint32_t         refused; /* 1: arrived past its deadline, not acted on (act_ns = arrival) */
    uint64_t         r_est_ns, act_ns;
} otb_act_t;
typedef struct {
    uint32_t         magic;
    _Atomic int32_t  pid;           /* set last, once both channels exist; 0 while down */
    _Atomic int32_t  chid[2];
    _Atomic uint32_t head;
    otb_act_t        log[OTB_TH_LOG];
} otb_therapy_t;
/* deadline_ns: end of the shock window. therapyd refuses a request it gets after that. */
typedef struct { uint16_t type; uint16_t pad; uint32_t seq; uint64_t r_est_ns, deadline_ns; } otb_th_req_t;
typedef struct { uint32_t seq; uint32_t pad; uint64_t act_ns; } otb_th_rep_t;
#define OTB_TH_MSG_SHOCK 0x7401u   /* outside the _IO_* range */

typedef struct {
    uint32_t idx;          /* R peak sample */
    int32_t  cls;          /* AAMI class index, core/cnn.h */
} otb_advisory_t;

typedef struct {
    uint32_t         magic;
    _Atomic int32_t  pid;
    _Atomic uint64_t classified;
    _Atomic uint32_t class_count[5];
    _Atomic uint32_t log_head;
    otb_advisory_t   log[OTB_AI_LOG];
    _Atomic uint64_t leaked_bytes;   /* during the leak fault */
} otb_ai_t;

/* --- helpers (common.c) --- */
void     otb_log_init(const char *name);
void     otb_log(int severity, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define  OTB_ERR  2   /* SLOG2_ERROR */
#define  OTB_WARN 4   /* SLOG2_WARNING */
#define  OTB_INFO 5   /* SLOG2_INFO */

uint64_t otb_now_ns(void);
uint64_t otb_cycles_to_ns(uint64_t cycles);
/* Map a shared-memory object. create: O_CREAT|O_TRUNC + ftruncate. writable=0 maps PROT_READ. */
void    *otb_shm_map(const char *name, size_t size, int create, int writable);
/* Ideal time of sample idx given the state's t0. */
static inline uint64_t otb_ideal_ns(uint64_t t0_ns, uint32_t idx)
{
    return t0_ns + (uint64_t)idx * 1000000000ull / OTB_FS_HZ;
}
/* Lock memory and set this thread's SCHED_FIFO priority; returns 0 or -1 (logged). */
int      otb_rt_init(int prio);
/* Server loop helper for name_attach channels: handles _IO_CONNECT from name_open and the
 * kernel's disconnect pulses. Returns 1 if msg was an application pulse for the caller. */
int      otb_handle_msg(int rcvid, void *msg);

#endif
