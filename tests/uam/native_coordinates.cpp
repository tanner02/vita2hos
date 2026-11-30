/* Original frontend fixture: no window-system state exists in standalone UAM. */
#include <cstdio>
#include "glsl_frontend.h"
#include "tgsi/tgsi_parse.h"

static bool check(const char *name,const char *source,unsigned ddy,unsigned fine,
                  unsigned ddx,unsigned offsets)
{
    glsl_program p=glsl_program_create(source,pipeline_stage_fragment);
    if(!p){std::fprintf(stderr,"FAIL compile %s\n",name);return false;}
    unsigned size=0,count=0;glsl_program_get_constant_buffer(p,size);
    const tgsi_token *tokens=glsl_program_get_tokens(p,count);
    unsigned observed[4]={};tgsi_parse_context context{};
    bool okay=tokens && count && tgsi_parse_init(&context,tokens)==TGSI_PARSE_OK;
    if(okay){
        while(!tgsi_parse_end_of_tokens(&context)){
            tgsi_parse_token(&context);
            if(context.FullToken.Token.Type!=TGSI_TOKEN_TYPE_INSTRUCTION)continue;
            unsigned op=context.FullToken.FullInstruction.Instruction.Opcode;
            if(op==TGSI_OPCODE_DDY)++observed[0];
            if(op==TGSI_OPCODE_DDY_FINE)++observed[1];
            if(op==TGSI_OPCODE_DDX)++observed[2];
            if(op==TGSI_OPCODE_INTERP_OFFSET)++observed[3];
        }
        tgsi_parse_free(&context);
    }
    okay=okay && !size && observed[0]==ddy && observed[1]==fine && observed[2]==ddx && observed[3]==offsets;
    std::printf("%s %s constants=%u ddy=%u fine=%u ddx=%u offsets=%u\n",okay?"PASS":"FAIL",name,size,observed[0],observed[1],observed[2],observed[3]);
    glsl_program_free(p);return okay;
}
int main()
{
    glsl_frontend_init();
    bool derivatives=check("derivatives",R"(#version 450
layout(location=0) in vec4 value;
layout(location=0) out vec4 color;
void main(){color=vec4(dFdy(value.x),dFdyCoarse(value.y),dFdyFine(value.z),dFdx(value.w));}
)",2,1,1,0);
    bool offsets=check("offsets",R"(#version 450
layout(location=0) in vec4 value;
layout(location=1) in vec2 offset_value;
layout(location=0) out vec4 color;
void main(){color=interpolateAtOffset(value,offset_value);}
)",0,0,0,1);
    glsl_frontend_exit();return derivatives && offsets?0:1;
}
