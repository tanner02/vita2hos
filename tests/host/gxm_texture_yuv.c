#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../../source/gxm_texture.c"
#include "../../source/gxm_texture_layout.c"
static FILE *artifact;

static unsigned char reference(double value)
{return value<=0?0:value>=255?255:(unsigned char)(value+0.5);}
static void check(unsigned w,unsigned h,unsigned pitch,bool planar,unsigned mode,unsigned profile,bool strided)
{
    unsigned cp=pitch/2,ch=(h+1)/2,size=pitch*h+2*cp*ch;
    long page=sysconf(_SC_PAGESIZE);size_t mapped=((size+page-1)/page+1)*page;
    unsigned char *mapping=mmap(NULL,mapped,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(mapping!=MAP_FAILED && !mprotect(mapping+mapped-page,(size_t)page,PROT_NONE));
    unsigned char *src=mapping+mapped-page-size;
    memset(src,0xde,size);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)src[y*pitch+x]=(unsigned char)(x*13+y*71);
    /* vitaGL native mappings: P2 YUV=NV21, YVU=NV12; P3 YUV=I420, YVU=YV12.
     * Explicit fixture order stays independent of the converter's bit logic. */
    static const unsigned vu_bytes[2][4]={{1,0,1,0},{0,1,0,1}};
    bool vu=vu_bytes[planar][mode]!=0;
    for(unsigned y=0;y<ch;++y)for(unsigned x=0;x<(w+1)/2;++x) {
        unsigned char u=(unsigned char)(x*89+y*17+23),v=(unsigned char)(x*37+y*113+91);
        if(planar) {src[pitch*h+(vu?cp*ch:0)+y*cp+x]=u;src[pitch*h+(vu?0:cp*ch)+y*cp+x]=v;}
        else {src[pitch*h+y*pitch+x*2+(unsigned)vu]=u;src[pitch*h+y*pitch+x*2+(unsigned)!vu]=v;}
    }
    SceGxmTexture texture;GxmTextureMipChain chain;
    unsigned format=(planar?SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3:SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P2)|(mode<<12);
    if(strided)assert(!sceGxmTextureInitLinearStrided(&texture,NULL,format,w,h,pitch));
    else assert(!sceGxmTextureInitLinear(&texture,NULL,format,w,h,1));
    assert(!gxm_texture_get_mip_chain((void *)&texture,&chain));
    if(!strided)for(unsigned count=0;count<=1;++count) {
        GxmTextureMipChain alias;
        assert(!sceGxmTextureSetMipmapCount(&texture,count));
        assert(!gxm_texture_get_mip_chain((void *)&texture,&alias) && !memcmp(&alias,&chain,sizeof(chain)));
    }
    GxmTextureLayout *l=&chain.levels[0];
    assert(chain.count==1 && !chain.offsets[0] && chain.source_size==size && l->source_size==size);
    assert(l->source_pitch==pitch && l->yuv_format==format && l->yuv_profile==(mode>>1));
    assert(l->width==w && l->height==h && l->format==DkImageFormat_RGBA8_Unorm && l->bytes_per_pixel==4);
    assert(l->swizzle[0]==DkImageSwizzle_Red && l->swizzle[1]==DkImageSwizzle_Green && l->swizzle[2]==DkImageSwizzle_Blue && l->swizzle[3]==DkImageSwizzle_Alpha);
    l->yuv_profile=profile;
    unsigned char *guarded=malloc(l->size+64);assert(guarded);memset(guarded,0xa5,l->size+64);
    unsigned char *dst=guarded+32;
    assert((uint32_t)gxm_texture_pack_linear(l,src,size-1,dst,l->size)==SCE_GXM_ERROR_INVALID_VALUE);
    assert((uint32_t)gxm_texture_pack_linear(l,src,size,dst,l->size-1)==SCE_GXM_ERROR_INVALID_VALUE);
    for(unsigned i=0;i<l->size+64;++i)assert(guarded[i]==0xa5);
    assert(!gxm_texture_pack_linear(l,src,size,dst,l->size));
    bool full=profile>=2,bt709=(profile&1)!=0;
    double kr=bt709?0.2126:0.299,kb=bt709?0.0722:0.114,kg=1-kr-kb;
    for(unsigned y=0;y<h;++y) {
        for(unsigned x=0;x<w;++x) {
            double yy=((int)src[y*pitch+x]-(full?0:16))*(full?1.0:255.0/219.0);
            double u=((int)(unsigned char)((x/2)*89+(y/2)*17+23)-128)*(full?1.0:255.0/224.0);
            double v=((int)(unsigned char)((x/2)*37+(y/2)*113+91)-128)*(full?1.0:255.0/224.0);
            unsigned char expected[]={reference(yy+2*(1-kr)*v),reference(yy-2*kb*(1-kb)/kg*u-2*kr*(1-kr)/kg*v),reference(yy+2*(1-kb)*u),255};
            for(unsigned c=0;c<4;++c) {int delta=(int)dst[y*l->pitch+x*4+c]-expected[c];assert(delta>=-1 && delta<=1);}
        }
        for(unsigned x=w*4;x<l->pitch;++x)assert(!dst[y*l->pitch+x]);
    }
    for(unsigned i=0;i<32;++i)assert(guarded[i]==0xa5 && guarded[32+l->size+i]==0xa5);
    if(artifact)assert(fwrite(dst,1,l->size,artifact)==l->size);
    memset(dst,0xa5,l->size);l->yuv_profile=4;
    assert((uint32_t)gxm_texture_pack_linear(l,src,size,dst,l->size)==SCE_GXM_ERROR_INVALID_VALUE);
    for(unsigned i=0;i<l->size;++i)assert(dst[i]==0xa5);
    free(guarded);assert(!munmap(mapping,mapped));
}
int main(int argc,char **argv)
{
    assert(argc==1 || argc==2);if(argc==2){artifact=fopen(argv[1],"wb");assert(artifact);}
    const unsigned widths[]={1,2,7,8,9,17,32,33},heights[]={1,2,3,8,17};
    for(unsigned p=0;p<2;++p)for(unsigned mode=0;mode<4;++mode)for(unsigned profile=0;profile<4;++profile)
        for(unsigned x=0;x<sizeof(widths)/sizeof(*widths);++x)for(unsigned y=0;y<sizeof(heights)/sizeof(*heights);++y) {
            check(widths[x],heights[y],(widths[x]+7)&~7U,p,mode,profile,false);
            check(widths[x],heights[y],((widths[x]+3)&~3U)+12,p,mode,profile,true);
        }
    for(unsigned p=0;p<2;++p)for(unsigned mode=0;mode<4;++mode) {
        check(960,544,960,p,mode,mode>>1,false);
        check(9,7,64,p,mode,mode>>1,true);
    }
    SceGxmTexture texture;GxmTextureLayout before={0},after=before;
    assert(!sceGxmTextureInitLinear(&texture,NULL,SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC0,8,8,2));
    assert((uint32_t)gxm_texture_get_linear_layout((void *)&texture,&after)==SCE_GXM_ERROR_UNSUPPORTED && !memcmp(&after,&before,sizeof(before)));
    assert(!sceGxmTextureInitTiled(&texture,NULL,SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC0,8,8,1));
    assert((uint32_t)gxm_texture_get_linear_layout((void *)&texture,&after)==SCE_GXM_ERROR_UNSUPPORTED);
    assert(!sceGxmTextureInitLinear(&texture,NULL,SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC0,8,8,1));
    ((SceGxmTextureInner *)&texture)->swizzle_format=4;
    assert((uint32_t)gxm_texture_get_linear_layout((void *)&texture,&after)==SCE_GXM_ERROR_INVALID_VALUE);
    if(artifact)assert(!fclose(artifact));
    puts("GXM YUV420: two/three planes, UV/VU, CSC defaults, four matrix/range profiles, odd/strided layouts, protected input and output guards PASS");
}
