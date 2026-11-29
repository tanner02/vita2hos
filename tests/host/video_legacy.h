#ifndef TEST_VIDEO_LEGACY_H
#define TEST_VIDEO_LEGACY_H
typedef struct {
    SceUID memory,pool;
    unsigned char *workspace_allocation,*workspace;
    uint32_t workspace_size,frame_size;
    unsigned char *frames[5];
    SceAvcdecCtrl extra[3];
} LegacyVideoTest;
static void prepare_legacy(LegacyVideoTest *test,const SceVideodecQueryInitInfoHwAvcdec *config,uint32_t frame_size)
{
    assert(!SceSysmem_init(NULL) && !SceCodecEngine_init());
    SceVideodecQueryInitInfo query={.hwAvc=*config};query.hwAvc.numOfStreams=4;
    if(query.hwAvc.horizontal<64)query.hwAvc.horizontal=64;
    if(query.hwAvc.vertical<64)query.hwAvc.vertical=64;
    struct {uint32_t before,size,after;} out={0x13579bdf,0xdeadbeef,0x2468ace0};
    query.hwAvc.size=0;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&out.size)==VERR(INVALID_ARGUMENT_SIZE));
    assert(out.size==0xdeadbeef);query.hwAvc.size=sizeof(query.hwAvc);
    SceVideodecQueryInitInfo invalid=query;invalid.hwAvc.horizontal=63;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&invalid,&out.size)==VERR(INVALID_PARAM) && out.size==0xdeadbeef);
    invalid=query;invalid.hwAvc.numOfStreams=5;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&invalid,&out.size)==VERR(INVALID_PARAM) && out.size==0xdeadbeef);
    invalid=query;invalid.hwAvc.horizontal=1920;invalid.hwAvc.vertical=1088;invalid.hwAvc.numOfRefFrames=16;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&invalid,&out.size)==VERR(INVALID_PARAM) && out.size==0xdeadbeef);
    assert(sceVideodecQueryMemSize(0,&query,&out.size)==VERR(INVALID_PARAM) && out.size==0xdeadbeef);
    assert(!sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&out.size));
    assert(out.before==0x13579bdf && out.after==0x2468ace0 && out.size && !(out.size&255));
    assert(module_get_func_export(0x163c3727,0x6731bb2d)==(void *)sceVideodecQueryMemSize);
    assert(module_get_func_export(0x163c3727,0x230a78ff)==(void *)sceVideodecInitLibraryWithUnmapMem);
    test->workspace_size=out.size;test->frame_size=frame_size;
    uint64_t total=(uint64_t)out.size+5*((uint64_t)frame_size+32+(1U<<20))+2*(1U<<20);
    assert(total<=UINT32_MAX-(1U<<20));total=(total+(1U<<20)-1)&~((uint64_t)(1U<<20)-1);
    SceKernelAllocMemBlockOpt options={.size=sizeof(options),.attr=SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT,.alignment=1U<<20};
    test->memory=sceKernelAllocMemBlock("legacy video",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,(uint32_t)total,&options);
    void *base;assert(test->memory>0 && !sceKernelGetMemBlockBase(test->memory,&base));
    test->pool=sceCodecEngineOpenUnmapMemBlock(base,(uint32_t)total);assert(test->pool>0);
    test->workspace_allocation=sceCodecEngineAllocMemoryFromUnmapMemBlock(test->pool,out.size+512,256);assert(test->workspace_allocation);
    test->workspace=test->workspace_allocation+256;
    memset(test->workspace_allocation,0xa5,out.size+512);
    for(unsigned i=0;i<5;++i) {
        test->frames[i]=sceCodecEngineAllocMemoryFromUnmapMemBlock(test->pool,frame_size+32,1U<<20);assert(test->frames[i]);
        memset(test->frames[i],0xa5,frame_size+32);
    }
    SceVideodecMemoryInfo descriptor={{0x11,0x22,0x33},test->workspace,out.size},before=descriptor;
    descriptor.pBuf=test->workspace+1;
    assert(sceVideodecInitLibraryWithUnmapMem(SCE_VIDEODEC_TYPE_HW_AVCDEC,&descriptor,&query)==VERR(INVALID_POINTER));
    descriptor=before;
    descriptor.pBuf=test->workspace_allocation+out.size+768;
    assert(sceVideodecInitLibraryWithUnmapMem(SCE_VIDEODEC_TYPE_HW_AVCDEC,&descriptor,&query)==VERR(INVALID_POINTER));
    descriptor=before;
    descriptor.size=out.size-1;
    assert(sceVideodecInitLibraryWithUnmapMem(SCE_VIDEODEC_TYPE_HW_AVCDEC,&descriptor,&query)==VERR(OUT_OF_MEMORY));
    descriptor=before;
    assert(!sceVideodecInitLibraryWithUnmapMem(SCE_VIDEODEC_TYPE_HW_AVCDEC,&descriptor,&query));
    assert(!memcmp(&descriptor,&before,sizeof(descriptor)));
    uint32_t unchanged=0xdeadbeef;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&unchanged)==VERR(ALREADY_USED) && unchanged==0xdeadbeef);
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(test->pool,test->workspace_allocation)==(int)0x80600009);
    assert(sceCodecEngineCloseUnmapMemBlock(test->pool)==(int)0x80600009);
}
static void create_legacy_peers(LegacyVideoTest *test,const SceAvcdecQueryDecoderInfo *query)
{
    for(unsigned i=0;i<3;++i) {
        test->extra[i]=(SceAvcdecCtrl){.frameBuf={test->frames[i+1]+16,test->frame_size}};
        assert(!sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&test->extra[i],query));
        if(i)assert(test->extra[i].handle!=test->extra[i-1].handle);
    }
    SceAvcdecCtrl overflow={.frameBuf={test->frames[4]+16,test->frame_size}},saved=overflow;
    assert(sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&overflow,query)==AERR(ALREADY_USED));
    assert(!memcmp(&overflow,&saved,sizeof(saved)));
    assert(!sceKernelFreeMemBlock(test->memory) && atomic_load(&codec_test_mappings)==1);
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(test->pool,test->frames[0])==(int)0x80600009);
}
static void mirror_legacy(LegacyVideoTest *test,const SceAvcdecAu *au,SceAvcdecArrayPicture *array,uint8_t *pixels,uint32_t capacity)
{
    unsigned char *expected=malloc((size_t)capacity+32);assert(expected);memcpy(expected,pixels,(size_t)capacity+32);
    uint32_t count=array->numOfOutput;SceAvcdecPicture picture=*array->pPicture[0];
    for(unsigned i=0;i<3;++i) {
        memset(pixels,0xa5,(size_t)capacity+32);*array->pPicture[0]=picture;array->numOfOutput=0xdeadbeef;
        int result=au?sceAvcdecDecode(&test->extra[i],au,array):sceAvcdecDecodeStop(&test->extra[i],array);
        assert(!result && array->numOfOutput==count && !memcmp(pixels,expected,(size_t)capacity+32));
        if(count) {
            assert(array->pPicture[0]->frame.horizontalSize==picture.frame.horizontalSize);
            assert(array->pPicture[0]->frame.verticalSize==picture.frame.verticalSize);
            assert(array->pPicture[0]->info.pts.upper==picture.info.pts.upper && array->pPicture[0]->info.pts.lower==picture.info.pts.lower);
        }
    }
    memcpy(pixels,expected,(size_t)capacity+32);*array->pPicture[0]=picture;array->numOfOutput=count;free(expected);
}
static void finish_legacy(LegacyVideoTest *test)
{
    all_bytes(test->workspace_allocation,256,0xa5);
    all_bytes(test->workspace+test->workspace_size,256,0xa5);
    bool used=false;for(uint32_t i=0;i<test->workspace_size;++i)used|=test->workspace[i]!=0xa5;
    assert(used); /* The queried workspace is consumed by actual frame conversion. */
    assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(test->pool,test->workspace_allocation));
    for(unsigned i=0;i<5;++i) {
        all_bytes(test->frames[i],16,0xa5);all_bytes(test->frames[i]+16+test->frame_size,16,0xa5);
        assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(test->pool,test->frames[i]));
    }
    assert(!sceCodecEngineCloseUnmapMemBlock(test->pool) && !atomic_load(&codec_test_mappings));
    assert(!SceCodecEngine_finish() && !SceSysmem_finish());
}
#endif
