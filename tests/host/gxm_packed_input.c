#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gxm/packed_input.h"

int main(void)
{
    unsigned cases=0;
    for(unsigned bytes=1;bytes<=4;bytes*=2)for(unsigned n=1;n<=64;++n) {
        unsigned char source[256],destination[320];
        for(unsigned i=0;i<sizeof(source);++i)source[i]=(unsigned char)(i*131+17);
        memset(destination,0xa5,sizeof(destination));
        const unsigned start=12;
        for(unsigned slot=0;slot<(n+3)/4;++slot) {
            GxmPackedInputChunk chunk;
            assert(gxm_packed_input_chunk(n,bytes,slot,&chunk));
            assert(chunk.component_mask && !(chunk.component_mask&~15U));
            for(unsigned component=0;component<4;++component) {
                if(!(chunk.component_mask&(1U<<component)))continue;
                unsigned from=(slot*4+component)*bytes;
                unsigned to=start+chunk.register_offset*4+component*bytes;
                assert(from+bytes<=n*bytes && to+bytes<=sizeof(destination));
                memcpy(destination+to,source+from,bytes);
            }
        }
        assert(!memcmp(destination+start,source,n*bytes));
        for(unsigned i=0;i<start;++i)assert(destination[i]==0xa5);
        for(unsigned i=start+n*bytes;i<sizeof(destination);++i)assert(destination[i]==0xa5);
        GxmPackedInputChunk unchanged={99,88},out=unchanged;
        assert(!gxm_packed_input_chunk(n,bytes,(n+3)/4,&out));
        assert(!memcmp(&out,&unchanged,sizeof(out)));
        ++cases;
    }
    GxmPackedInputChunk out={99,88};
    assert(!gxm_packed_input_chunk(0,1,0,&out));
    assert(!gxm_packed_input_chunk(65,1,0,&out));
    assert(!gxm_packed_input_chunk(4,0,0,&out));
    assert(!gxm_packed_input_chunk(4,3,0,&out));
    assert(!gxm_packed_input_chunk(4,8,0,&out));
    assert(!gxm_packed_input_chunk(4,1,0,NULL));
    assert(out.register_offset==99 && out.component_mask==88 && cases==192);
    puts("Packed input: 192 byte/register reconstruction cases, tails, adjacent guards and invalid metadata PASS");
}
