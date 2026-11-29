#ifndef V2H_PROCESS_SDK_H
#define V2H_PROCESS_SDK_H
#include <stdint.h>
/* Snapshot of the loaded main executable's process parameter +0x0c.
 * Zero when absent; distinct from the parameter structure's version. */
uint32_t v2h_process_sdk_version(void);
#endif
