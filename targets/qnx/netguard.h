#ifndef OTB_NETGUARD_H
#define OTB_NETGUARD_H
#include "common.h"

typedef struct {
    const char *iosock_args;   /* as the image's slm.cfg starts it */
    const char *ifname;        /* interface whose IPv4 address means "network usable" */
    const char *start_net;     /* the image's interface/dhcp script */
    const char *start_ssh;     /* the image's sshd script (used if SLM does not restart sshd) */
} netguard_cfg_t;

/* Watch io-sock via procmgr death events and restore the network when it dies. 0 = ok. */
int netguard_start(otb_state_t *st, const netguard_cfg_t *cfg);

#endif
