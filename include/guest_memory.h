#ifndef VITA2HOS_GUEST_MEMORY_H
#define VITA2HOS_GUEST_MEMORY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { GUEST_MEMORY_READ=1,GUEST_MEMORY_WRITE=2,GUEST_MEMORY_EXECUTE=4 };
/* Mapping/permission snapshot, not an ownership pin or security boundary.
 * The caller keeps validated mappings alive throughout their use. */
bool guest_memory_range(const void *data,size_t size,unsigned permissions);
/* Copies at most capacity bytes including NUL. Failure can modify the private
 * destination; callers must not use a truncated result. Buffers are disjoint. */
bool guest_memory_string(char *out,size_t capacity,const char *source);
bool guest_memory_function(uintptr_t address);

/* Query transport used by the platform implementation and focused host tests. */
typedef struct {uint64_t address,size;unsigned permissions;} GuestMemoryRegion;
#endif
