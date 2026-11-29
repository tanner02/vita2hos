#ifndef V2H_UAM_MEMORY_WRITER_H
#define V2H_UAM_MEMORY_WRITER_H
#include <stdint.h>
class DekoCompiler;
/* Query with buffer=nullptr, capacity=0. Otherwise require the complete output
 * capacity before any destination writes. Failure sets written=0. The written
 * pointer must be distinct from destination and compiler storage. No allocation
 * or filesystem operation occurs here. The compiler must remain alive. */
bool v2h_uam_output(const DekoCompiler &, void *buffer, uint32_t capacity, uint32_t *written);
#endif
