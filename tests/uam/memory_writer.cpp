#include <uam/compiler_iface.h>
#include "uam_memory_writer.h"
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

static void require(bool value,const char *message)
{ if(!value)throw std::runtime_error(message); }

int main(int argc,char **argv)
{
    try {
        require(argc>=2,"expected private output directory");
        const bool reference_only=std::getenv("V2H_UAM_FILE_ONLY")!=nullptr;
        struct Case { pipeline_stage stage;std::string source; };
        std::vector<Case> cases={
            {pipeline_stage_vertex,"#version 430\nlayout(location=0) in vec4 p;void main(){gl_Position=p;}"},
            {pipeline_stage_fragment,"#version 430\nlayout(location=0) out vec4 c;void main(){c=vec4(.25,.5,.75,1.0);}"},
            {pipeline_stage_geometry,"#version 430\nlayout(points) in;layout(points,max_vertices=1) out;void main(){gl_Position=gl_in[0].gl_Position;EmitVertex();EndPrimitive();}"},
            {pipeline_stage_tess_ctrl,"#version 430\nlayout(vertices=3) out;void main(){gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;gl_TessLevelOuter[0]=1.0;gl_TessLevelOuter[1]=1.0;gl_TessLevelOuter[2]=1.0;gl_TessLevelInner[0]=1.0;}"},
            {pipeline_stage_tess_eval,"#version 430\nlayout(triangles,equal_spacing,cw) in;void main(){gl_Position=gl_in[0].gl_Position*gl_TessCoord.x+gl_in[1].gl_Position*gl_TessCoord.y+gl_in[2].gl_Position*gl_TessCoord.z;}"},
            {pipeline_stage_compute,"#version 430\nlayout(local_size_x=1) in;layout(binding=0,std430) buffer B{uint x[];};void main(){x[gl_GlobalInvocationID.x]=17u;}"},
        };
        std::string constants="#version 430\nlayout(location=0) in vec2 uv;layout(location=0) out vec4 c;const vec4 a[32]=vec4[32](";
        for(unsigned i=0;i<32;++i)constants+=(i?",":"")+std::string("vec4(")+std::to_string(i)+".0,0.25,0.5,1.0)";
        constants+=");void main(){c=a[int(uv.x)&31];}";
        cases.push_back({pipeline_stage_fragment,constants});
        for(int i=2;i<argc;++i) {
            std::ifstream file(argv[i],std::ios::binary);
            require(bool(file),"input GLSL open failed");
            cases.push_back({pipeline_stage_fragment,std::string(std::istreambuf_iterator<char>(file),{})});
            require(cases.back().source.size()<=2U*1024U*1024U,"input GLSL too large");
        }
        unsigned with_data=0;
        for(unsigned index=0;index<cases.size();++index) {
            DekoCompiler compiler(cases[index].stage,3);
            uint32_t size=123;
            if(!reference_only)require(!v2h_uam_output(compiler,nullptr,0,&size) && !size,"uncompiled output accepted");
            require(compiler.CompileGlsl(cases[index].source.c_str()),"owned GLSL compile failed");
            if(!reference_only)require(v2h_uam_output(compiler,nullptr,0,&size) && size>0,"size query failed");
            uint32_t required=size;
            std::string path=std::string(argv[1])+"/reference-"+std::to_string(index)+".dksh";
            compiler.OutputDksh(path.c_str());
            std::ifstream input(path,std::ios::binary);
            require(bool(input),"reference output open failed");
            std::vector<unsigned char> disk(std::istreambuf_iterator<char>(input),{});
            input.close();require(std::remove(path.c_str())==0,"reference cleanup failed");
            if(reference_only) {
                require(disk.size()>=24,"empty reference output");
                std::cout<<"REFERENCE file-only case="<<index<<" bytes="<<disk.size()<<std::endl;
                continue;
            }
            require(disk.size()==required,"size query disagrees with original file writer");
            std::vector<unsigned char> storage(required+34,0xa5),before=storage;
            void *destination=storage.data()+17; // unaligned on purpose
            size=123;
            require(!v2h_uam_output(compiler,destination,required-1,&size) && !size && storage==before,
                    "short output modified destination");
            require(!v2h_uam_output(compiler,destination,required,nullptr) && storage==before,"null size output modified buffer");
            size=123;require(!v2h_uam_output(compiler,nullptr,1,&size) && !size,"invalid query accepted");
            require(!v2h_uam_output(compiler,reinterpret_cast<void *>(UINTPTR_MAX-7),required,&size) && !size,"wrapped output accepted");
            require(!v2h_uam_output(compiler,&compiler,required,&size) && !size,"compiler storage alias accepted");
            require(v2h_uam_output(compiler,destination,required,&size) && size==required,"bounded output failed");
            require(!std::memcmp(destination,disk.data(),required),"memory output differs from file writer");
            for(unsigned i=0;i<17;++i)require(storage[i]==0xa5 && storage[required+17+i]==0xa5,"output guard changed");
            DkshHeader header;DkshProgramHeader program;
            std::memcpy(&header,destination,sizeof(header));
            std::memcpy(&program,static_cast<unsigned char *>(destination)+sizeof(header),sizeof(program));
            require(uint64_t(header.control_sz)+header.code_sz==required,"header sections do not cover output");
            if(program.constbuf1_sz) {
                require(!(program.constbuf1_off&255U) &&
                    uint64_t(program.constbuf1_off)+program.constbuf1_sz<=header.code_sz,"constant data out of bounds");
                ++with_data;
            }
            std::cout<<"PASS output case="<<index<<" stage="<<cases[index].stage<<" bytes="<<required<<'\n';
        }
        if(!reference_only)require(with_data>=1,"no compiled constant-data section was exercised");
        std::cout<<(reference_only ? "PASS reference file baseline cases=" : "PASS bounded memory/file output equivalence cases=")<<cases.size()<<std::endl;
        return 0;
    } catch(const std::exception &error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
