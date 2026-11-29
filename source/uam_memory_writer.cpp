#include <uam/compiler_iface.h>
#include <cstring>
#include <cstdint>
#include <type_traits>
#include "uam_memory_writer.h"
#include "uam_output_layout.h"

static bool overlaps(uintptr_t start, uint32_t size, const void *source, size_t source_size)
{
    uintptr_t other = reinterpret_cast<uintptr_t>(source);
    if (other > UINTPTR_MAX - source_size) return true;
    return source_size && start < other + source_size && other < start + size;
}

bool v2h_uam_output(const DekoCompiler &compiler, void *buffer, uint32_t capacity,
                    uint32_t *written)
{
    if (!written) return false;
    static_assert(std::is_same<decltype(compiler.m_codeSize),uint32_t>::value &&
                  std::is_same<decltype(compiler.m_dataSize),uint32_t>::value,
                  "Review changed SDK code/data size types");
    *written = 0;
    if (static_cast<unsigned>(compiler.m_stage) > static_cast<unsigned>(pipeline_stage_compute) ||
        !compiler.m_code || !compiler.m_codeSize || (compiler.m_dataSize && !compiler.m_data))
        return false;
    static_assert(sizeof(NvShaderHeader) <= 128, "Review SDK graphics header layout");
    const uint32_t prefix = compiler.m_stage == pipeline_stage_compute ? 0 : 128;
    constexpr uint32_t control = (sizeof(DkshHeader) + sizeof(DkshProgramHeader) + 255U) & ~255U;
    V2hUamOutputLayout plan;
    if (!v2h_uam_output_layout(control,prefix,compiler.m_codeSize,compiler.m_dataSize,&plan))
        return false;
    if (!buffer) {
        if (capacity) return false;
        *written = plan.total_size;
        return true;
    }
    uintptr_t start = reinterpret_cast<uintptr_t>(buffer);
    if (capacity < plan.total_size || start > UINTPTR_MAX - plan.total_size ||
        overlaps(start,plan.total_size,&compiler,sizeof(compiler)) ||
        overlaps(start,plan.total_size,compiler.m_code,compiler.m_codeSize) ||
        overlaps(start,plan.total_size,compiler.m_data,compiler.m_dataSize))
        return false;

    DkshHeader header{};
    header.magic = DKSH_MAGIC;
    header.header_sz = sizeof(DkshHeader);
    header.control_sz = plan.control_size;
    header.code_sz = plan.code_size;
    header.programs_off = sizeof(DkshHeader);
    header.num_programs = 1;
    /* The old unbounded SDK memory method leaves alignment gaps uninitialized.
     * Match the file writer's deterministic zero padding instead. */
    std::memset(buffer,0,plan.total_size);
    auto *destination = static_cast<unsigned char *>(buffer);
    std::memcpy(destination,&header,sizeof(header));
    std::memcpy(destination+sizeof(header),&compiler.m_dkph,sizeof(compiler.m_dkph));
    if (prefix) {
        static const char padding[128-sizeof(NvShaderHeader)] =
            "lol nvidia why did you make us waste space here";
        std::memcpy(destination+plan.control_size,padding,sizeof(padding));
        std::memcpy(destination+plan.control_size+sizeof(padding),&compiler.m_nvsh,sizeof(compiler.m_nvsh));
    }
    std::memcpy(destination+plan.control_size+prefix,compiler.m_code,compiler.m_codeSize);
    if (compiler.m_dataSize)
        std::memcpy(destination+plan.data_offset,compiler.m_data,compiler.m_dataSize);
    *written = plan.total_size;
    return true;
}
