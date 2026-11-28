#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../../source/video_frame.c"
static unsigned seed=0x1827ab;
static unsigned random_byte(void) { seed^=seed<<13; seed^=seed>>17; seed^=seed<<5; return seed&255; }
static int reference(double n) { return n<0?0:n>255?255:(int)floor(n+0.5); }
/* Frozen per-pixel arithmetic from the original scalar converter. Comparing
 * whole padded buffers exercises the optimized chroma traversal independently. */
static uint8_t old_channel(int value)
{
    value=(value+32768)/65536;
    return value<0?0:value>255?255:(uint8_t)value;
}
static void exact_rgb(void)
{
    const unsigned widths[]={1,2,7,8,9,15,16,17,23,24,25,31,32,33,63,64,65};
    for(unsigned trial=0;trial<400;++trial) {
        unsigned w=widths[trial%(sizeof(widths)/sizeof(widths[0]))],h=1+random_byte()%17,pitch=w+random_byte()%5,height=h+3;
        unsigned cw=(w+1)/2,ch=(h+1)/2,size=w*h+2*cw*ch;
        uint8_t input_storage[4096],actual[8192],expected[8192];
        uint8_t *input=input_storage+1;
        assert(size<sizeof(input_storage));
        for(unsigned i=0;i<size;++i)input[i]=random_byte();
        V2hAvcFrame frame={.width=w,.height=h,.full_range=trial&1,.matrix=trial&2?1:6};
        for(unsigned format=0;format<3;++format)for(unsigned coefficient=0;coefficient<5;++coefficient) {
            unsigned bpp=format?2:4,alpha=random_byte();
            memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
            V2hVideoOutput out={format,pitch,pitch,height,alpha,coefficient,actual+9,pitch*height*bpp};
            assert(v2h_video_frame(&frame,input,size,&out)==V2H_AVC_OK);
            bool full=coefficient?coefficient>=3:frame.full_range!=0;
            bool bt709=coefficient?coefficient==2 || coefficient==4:frame.matrix==1;
            int yy=full?65536:76309,rv=full?(bt709?103206:91881):(bt709?117489:104597);
            int gu=full?(bt709?12276:22554):(bt709?13975:25675),gv=full?(bt709?30679:46802):(bt709?34925:53279);
            int bu=full?(bt709?121609:116130):(bt709?138438:132201);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                int l=yy*((int)input[y*w+x]-(full?0:16));
                int d=(int)input[w*h+(y/2)*cw+x/2]-128,e=(int)input[w*h+cw*ch+(y/2)*cw+x/2]-128;
                unsigned r=old_channel(l+rv*e),g=old_channel(l-gu*d-gv*e),b=old_channel(l+bu*d);
                uint8_t *p=expected+9+(y*pitch+x)*bpp;
                if(!format) {p[0]=r;p[1]=g;p[2]=b;p[3]=alpha;}
                else {
                    unsigned pixel=format==1?(r>>3)|((g>>2)<<5)|((b>>3)<<11):
                        (r>>3)|((g>>3)<<5)|((b>>3)<<10)|((alpha>=128)<<15);
                    p[0]=pixel;p[1]=pixel>>8;
                }
            }
            assert(!memcmp(actual,expected,sizeof(actual)));
        }
    }
}
static void page_edges(void)
{
    long page=sysconf(_SC_PAGESIZE);assert(page>0);
    uint8_t *source=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    uint8_t *dest=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(source!=MAP_FAILED && dest!=MAP_FAILED);
    assert(!mprotect(source+page,(size_t)page,PROT_NONE) && !mprotect(dest+page,(size_t)page,PROT_NONE));
    const unsigned widths[]={7,8,9,15,16,17,23,24,25,31,32,33};
    for(unsigned i=0;i<sizeof(widths)/sizeof(widths[0]);++i)for(unsigned h=1;h<=3;++h) {
        unsigned w=widths[i],input=w*h+2*((w+1)/2)*((h+1)/2),pitch=w+1,capacity=pitch*h*4;
        uint8_t *data=source+page-input,*pixels=dest+page-capacity;
        memset(data,81,w*h);memset(data+w*h,90,((w+1)/2)*((h+1)/2));
        memset(data+w*h+((w+1)/2)*((h+1)/2),240,((w+1)/2)*((h+1)/2));
        memset(pixels,0xa5,capacity);
        V2hAvcFrame frame={.width=w,.height=h};
        V2hVideoOutput out={0,pitch,pitch,h,239,1,pixels,capacity};
        assert(v2h_video_frame(&frame,data,input,&out)==V2H_AVC_OK);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<pitch;++x) {
            const uint8_t *p=pixels+(y*pitch+x)*4;
            if(x==w)for(unsigned c=0;c<4;++c)assert(p[c]==0xa5);
            else {assert(p[0]==old_channel(76309*(81-16)+104597*(240-128)));
                  assert(!p[1] && !p[2] && p[3]==239);}
        }
    }
    assert(!munmap(source,(size_t)page*2) && !munmap(dest,(size_t)page*2));
}
int main(void)
{
    exact_rgb();
    page_edges();
    uint8_t src[]={1,2,3,4,5,6,7,8,9,10,20,30,40,50,60,70,80};
    V2hAvcFrame frame={.width=3,.height=3,.size=17};
    for(unsigned packed=0;packed<2;++packed) {
        uint8_t dst[59],expected[59]; memset(dst,0xa5,sizeof(dst)); memset(expected,0xa5,sizeof(expected));
        V2hVideoOutput out={packed?0x20:0x10,5,5,5,UINT32_MAX,UINT32_MAX,dst+8,43};
        for(unsigned y=0;y<3;++y)for(unsigned x=0;x<3;++x)expected[8+y*5+x]=src[y*3+x];
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x) {
            if(packed) { expected[8+25+y*6+x*2]=src[9+y*2+x]; expected[8+25+y*6+x*2+1]=src[13+y*2+x]; }
            else { expected[8+25+y*3+x]=src[9+y*2+x]; expected[8+34+y*3+x]=src[13+y*2+x]; }
        }
        assert(v2h_video_frame(&frame,src,sizeof(src),&out)==V2H_AVC_OK && !memcmp(dst,expected,sizeof(dst)));
        memset(dst,0xa5,sizeof(dst)); memset(expected,0xa5,sizeof(expected)); out.capacity=42;
        assert(v2h_video_frame(&frame,src,sizeof(src),&out)==V2H_AVC_LIMIT && !memcmp(dst,expected,sizeof(dst)));
    }
    for(unsigned i=0;i<5000;++i)for(unsigned coefficient=0;coefficient<5;++coefficient) {
        uint8_t yuv[6],dst[80]; for(unsigned j=0;j<6;++j)yuv[j]=random_byte(); memset(dst,0xa5,sizeof(dst));
        frame=(V2hAvcFrame){.width=2,.height=2,.size=6,.full_range=i&1,.matrix=i&2?1:6};
        V2hVideoOutput out={0,4,4,3,i&255,coefficient,dst+8,48};
        assert(v2h_video_frame(&frame,yuv,sizeof(yuv),&out)==V2H_AVC_OK);
        bool full=coefficient?coefficient>=3:!!frame.full_range,bt709=coefficient?coefficient==2 || coefficient==4:frame.matrix==1;
        double kr=bt709?0.2126:0.299,kb=bt709?0.0722:0.114,kg=1-kr-kb;
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x) {
            double l=full?yuv[y*2+x]:(yuv[y*2+x]-16)*255.0/219;
            double u=(yuv[4]-128)*(full?1:255.0/224),v=(yuv[5]-128)*(full?1:255.0/224);
            int expected[]={reference(l+2*(1-kr)*v),reference(l-2*kb*(1-kb)/kg*u-2*kr*(1-kr)/kg*v),reference(l+2*(1-kb)*u)};
            const uint8_t *p=dst+8+(y*4+x)*4;
            for(unsigned c=0;c<3;++c)assert(abs(p[c]-expected[c])<=1);
            assert(p[3]==(i&255));
        }
        for(unsigned j=0;j<8;++j)assert(dst[j]==0xa5 && dst[56+j]==0xa5);
        for(unsigned j=16;j<24;++j)assert(dst[j]==0xa5 && dst[j+16]==0xa5);
        for(unsigned j=40;j<56;++j)assert(dst[j]==0xa5);
    }
    uint8_t red[]={81,81,81,81,90,240},dst[8]; frame=(V2hAvcFrame){.width=2,.height=2};
    V2hVideoOutput out={1,2,2,2,255,1,dst,sizeof(dst)};
    assert(v2h_video_frame(&frame,red,sizeof(red),&out)==V2H_AVC_OK);
    for(unsigned i=0;i<8;i+=2)assert(dst[i]==0x1f && dst[i+1]==0);
    out.format=2;
    for(unsigned alpha=127;alpha<=128;++alpha) {
        out.alpha=alpha; assert(v2h_video_frame(&frame,red,sizeof(red),&out)==V2H_AVC_OK);
        for(unsigned i=0;i<8;i+=2)assert(dst[i]==0x1f && dst[i+1]==(alpha==128?0x80:0));
    }
    uint32_t size=123;
    assert(v2h_video_output_size(0,UINT32_MAX,UINT32_MAX,&size)==V2H_AVC_LIMIT && size==123);
    out.format=7; memset(dst,0xa5,sizeof(dst)); uint8_t before[8]; memcpy(before,dst,8);
    assert(v2h_video_frame(&frame,red,6,&out)==V2H_AVC_UNSUPPORTED && !memcmp(before,dst,8));
    out.format=1; out.data=red;
    assert(v2h_video_frame(&frame,red,6,&out)==V2H_AVC_INVALID);
    puts("Video frame conversion: PASS"); return 0;
}
