#ifndef VITA2HOS_NET_ERRNO_H
#define VITA2HOS_NET_ERRNO_H

/* Translate a native errno value to positive SCE_NET errno, without changing
 * either errno storage or choosing an exported function's return convention.
 * Zero stays zero; unknown values become SCE_NET_EINTERNAL. */
int v2h_net_errno_from_native(int host_errno);

#endif
