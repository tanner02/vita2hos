#ifndef TEST_UAM_COMPILER_IFACE_H
#define TEST_UAM_COMPILER_IFACE_H
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include "glsl_frontend.h"
extern unsigned int test_compilations, test_outputs;
extern int test_output_mode;
extern uint32_t test_code_size;
void test_compiler_enter();
void test_compiler_leave();
class DekoCompiler {
public:
    explicit DekoCompiler(pipeline_stage, int optLevel = 3) {
        assert(optLevel == 3); /* Build-time clone fix permits normal optimization. */
        test_compiler_enter();
    }
    ~DekoCompiler() { test_compiler_leave(); }
    bool CompileGlsl(const char *source)
    {
        ++test_compilations;
        return std::strcmp(source, "valid") == 0;
    }
    void OutputDksh(const char *)
    {
        assert(!"Normal compiler output must not use a temporary file");
    }
};
inline bool v2h_uam_output(const DekoCompiler &,void *buffer,uint32_t capacity,uint32_t *size)
{
    if (!size) return false;
    *size=0;
    uint64_t needed=24ULL+test_code_size;
    if (test_output_mode==1 || !test_code_size || needed>UINT32_MAX) return false;
    if (!buffer) { if(capacity)return false;*size=(uint32_t)needed;return true; }
    if (capacity<needed) return false;
    ++test_outputs;
    uint32_t header[6]={0,24,24,test_code_size,24,1};
    std::memcpy(header,test_output_mode==2 ? "BAD!" : "DKSH",4);
    std::memcpy(buffer,header,sizeof(header));
    if (test_output_mode==3) { *size=24;return true; }
    for (uint32_t offset=0;offset<test_code_size;++offset)
        static_cast<char *>(buffer)[24+offset]="12345678"[offset%8];
    *size=(uint32_t)needed;
    return true;
}
#endif
