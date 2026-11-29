#ifndef V2H_THREAD_PROBE_REQUEST_H
#define V2H_THREAD_PROBE_REQUEST_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define THREAD_PROBE_REQUEST_SIZE 32
typedef struct {uint64_t sequence;uint32_t uid;} ThreadProbeRequest;
/* Exact little-endian record: magic[8], launch epoch u64, sequence u64,
 * positive signed guest UID u32, zero reserved u32. Output changes only on
 * success. Epoch is a freshness tag; SD access supplies authentication. */
bool thread_probe_request_decode(const void *data,size_t size,uint64_t epoch,
                                 uint64_t previous,ThreadProbeRequest *out);
#endif
