#include <uam/compiler_iface.h>
#include <switch.h>
#include <cerrno>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <fcntl.h>
#include <unistd.h>
#include "config.h"
#include "log.h"
#include "uam_dksh.h"
#include "uam_memory_writer.h"
#include "uam_output_probe.h"

#define FLAG VITA2HOS_ROOT_PATH "/uam-output-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/uam-output-probe-v1.txt"

static bool report(bool fresh,const char *format,...)
{
    FILE *file=std::fopen(REPORT,fresh?"wb":"ab");if(!file)return false;
    va_list arguments;va_start(arguments,format);int n=std::vfprintf(file,format,arguments);va_end(arguments);
    return std::fclose(file)==0 && n>0;
}
static uint64_t elapsed(uint64_t start)
{ return armTicksToNs(armGetSystemTick()-start)/1000; }

static bool compare_output(uint64_t epoch,unsigned index,pipeline_stage stage,const char *source)
{
    DekoCompiler compiler(stage,3);
    uint64_t start=armGetSystemTick();if(!compiler.CompileGlsl(source))return false;
    uint64_t compile_us=elapsed(start);
    uint32_t required=0,written=0;
    if(!v2h_uam_output(compiler,nullptr,0,&required) || required<24 || required>8U*1024U*1024U)return false;
    std::unique_ptr<void,decltype(&std::free)> storage(std::malloc(required+64U),std::free);
    std::unique_ptr<void,decltype(&std::free)> reference(std::malloc(required),std::free);
    if(!storage || !reference)return false;
    auto *bytes=static_cast<unsigned char *>(storage.get());std::memset(bytes,0xa5,required+64U);
    if(v2h_uam_output(compiler,bytes+32,required-1,&written) || written)return false;
    for(uint32_t i=0;i<required+64U;++i)if(bytes[i]!=0xa5)return false;
    char path[256];
    int n=std::snprintf(path,sizeof(path),VITA2HOS_ROOT_PATH "/.uam-output-probe-%016" PRIx64 "-%u.dksh",epoch,index);
    if(n<0 || static_cast<size_t>(n)>=sizeof(path) || !report(false,"FILE %u %s\n",index,path))return false;
    uint64_t memory_us=0,file_us=0;
    auto memory=[&]() {
        uint64_t tick=armGetSystemTick();
        bool okay=v2h_uam_output(compiler,bytes+32,required,&written) && written==required &&
                  uam_dksh_valid(bytes+32,required);
        memory_us=elapsed(tick);return okay;
    };
    auto file=[&]() {
        uint64_t tick=armGetSystemTick();
        /* Only this process's freshly reserved path can be overwritten by the
         * legacy filename API. Failed/unvalidated files remain for inspection. */
        int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0600);if(fd<0)return false;
        if(close(fd))return false;
        compiler.OutputDksh(path);
        FILE *input=std::fopen(path,"rb");
        bool okay=input && !std::fseek(input,0,SEEK_END) && std::ftell(input)==static_cast<long>(required) &&
            !std::fseek(input,0,SEEK_SET) && std::fread(reference.get(),1,required,input)==required;
        if(input && std::fclose(input))okay=false;
        file_us=elapsed(tick);return okay;
    };
    if(index&1) {if(!file() || !memory())return false;}
    else {if(!memory() || !file())return false;}
    if(std::memcmp(bytes+32,reference.get(),required))return false;
    for(unsigned i=0;i<32;++i)if(bytes[i]!=0xa5 || bytes[required+32+i]!=0xa5)return false;
    start=armGetSystemTick();if(unlink(path))return false;file_us+=elapsed(start);
    LOG("UAM_OUTPUT_PAIR pair=%u bytes=%u memory_us=%" PRIu64 " file_us=%" PRIu64,index,required,memory_us,file_us);
    return report(false,"PAIR %u stage=%u bytes=%u compile_us=%" PRIu64 " memory_us=%" PRIu64 " file_us=%" PRIu64 " guards=1 cleanup=1\n",
                  index,static_cast<unsigned>(stage),required,compile_us,memory_us,file_us);
}

extern "C" int uam_output_probe(void)
{
    FILE *flag=std::fopen(FLAG,"rb");if(!flag)return 0;if(std::fclose(flag))return -1;
    if(!report(true,"uam-output-probe-v1 pairs=6 limit=8388608\n"))return -1;
    /* Called only at startup, before guest callers or UAM's shared compiler
     * context can run concurrently. No generated code is executed by this probe. */
    const char *vertex="#version 430\nlayout(location=0) in vec4 p;void main(){gl_Position=p;}";
    const char *fragment="#version 430\nlayout(location=0) out vec4 c;void main(){c=vec4(.25,.5,.75,1.0);}";
#define C(n) "vec4(" #n ".0,0.25,0.5,1.0)"
    const char *constants="#version 430\nlayout(location=0) in vec2 uv;layout(location=0) out vec4 c;const vec4 a[32]=vec4[32]("
        C(0) "," C(1) "," C(2) "," C(3) "," C(4) "," C(5) "," C(6) "," C(7) ","
        C(8) "," C(9) "," C(10) "," C(11) "," C(12) "," C(13) "," C(14) "," C(15) ","
        C(16) "," C(17) "," C(18) "," C(19) "," C(20) "," C(21) "," C(22) "," C(23) ","
        C(24) "," C(25) "," C(26) "," C(27) "," C(28) "," C(29) "," C(30) "," C(31)
        ");void main(){c=a[int(uv.x)&31];}";
#undef C
    uint64_t epoch=armGetSystemTick();
    for(unsigned i=0;i<6;++i) {
        unsigned kind=i%3;
        if(!compare_output(epoch,i,kind?pipeline_stage_fragment:pipeline_stage_vertex,
                            kind==0?vertex:kind==1?fragment:constants)) {
            (void)report(false,"FAIL pair=%u\n",i);return -1;
        }
    }
    return report(false,"PASS complete pairs=6 byte_matches=6 refused_short=6 cleanup=1\n")?1:-1;
}
