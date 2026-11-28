#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/mp4_input.c"
#include "../../source/mp4_box.c"

typedef struct {
    Mp4Input *owner;
    SceAvPlayerFileReplacement *table;
    uint64_t bytes,last_offset;
    unsigned opens,sizes,reads,closes;
    int open_result,close_result,mode;
    bool atoms,recursive;
} File;
static void recursion(File *f)
{
    if(!f->recursive)return;
    assert(mp4_input_close(f->owner)==MP4_INPUT_BUSY);
    assert(mp4_input_open(f->owner,"nested",f->table)==MP4_INPUT_BUSY);
    if(f->owner->reader.read_at)assert(!f->owner->reader.read_at(f->owner,0,NULL,0));
}
static int opened(void *context,const char *path)
{
    File *f=context;assert(!strcmp(path,"owned"));++f->opens;recursion(f);return f->open_result;
}
static uint64_t sized(void *context)
{
    File *f=context;++f->sizes;recursion(f);return f->bytes;
}
static int closed(void *context)
{
    File *f=context;++f->closes;recursion(f);return f->close_result;
}
static unsigned char byte_at(uint64_t offset)
{
    return (unsigned char)((offset*17)^(offset>>32));
}
static int read_offset(void *context,uint8_t *data,uint64_t offset,uint32_t size)
{
    File *f=context;recursion(f);++f->reads;f->last_offset=offset;
    assert(size && size<=INT_MAX && offset<=f->bytes && size<=f->bytes-offset);
    if(f->mode==1)return -1;
    if(f->mode==2 && f->reads>1)return 0;
    if(f->mode==3)return (int)size+1;
    uint32_t n=size>3?3:size;
    static const unsigned char atoms[]={0,0,0,8,'f','r','e','e',0,0,0,8,'s','k','i','p'};
    for(unsigned i=0;i<n;++i)data[i]=f->atoms?atoms[offset+i]:byte_at(offset+i);
    return (int)n;
}
static SceAvPlayerFileReplacement callbacks(File *file)
{
    return (SceAvPlayerFileReplacement){file,opened,closed,read_offset,sized};
}
int main(void)
{
    Mp4Input input={0};File file={.owner=&input,.bytes=UINT64_C(0x100000123),.open_result=7};
    SceAvPlayerFileReplacement cb=callbacks(&file);file.table=&cb;
    assert(mp4_input_open(NULL,"owned",&cb)==MP4_INPUT_INVALID);
    assert(mp4_input_open(&input,NULL,&cb)==MP4_INPUT_INVALID);
    assert(mp4_input_open(&input,"owned",NULL)==MP4_INPUT_INVALID);
    for(unsigned missing=0;missing<4;++missing) {
        SceAvPlayerFileReplacement bad=cb;
        if(missing==0)bad.open=NULL;
        if(missing==1)bad.close=NULL;
        if(missing==2)bad.readOffset=NULL;
        if(missing==3)bad.size=NULL;
        assert(mp4_input_open(&input,"owned",&bad)==MP4_INPUT_INVALID);
    }
    assert(!file.opens && !file.closes);
    file.open_result=-1;
    assert(mp4_input_open(&input,"owned",&cb)==MP4_INPUT_OPEN_ERROR);
    assert(file.opens==1 && !file.sizes && !file.closes && !input.opened && !input.in_callback);
    file.open_result=7;file.recursive=true;
    assert(mp4_input_open(&input,"owned",&cb)==MP4_INPUT_OK && input.reader.size==file.bytes);
    assert(mp4_input_open(&input,"owned",&cb)==MP4_INPUT_INVALID && file.opens==2);
    cb.readOffset=NULL; /* the table was copied, not retained */
    unsigned char data[16];memset(data,0xa5,sizeof(data));
    Mp4Reader saved=input.reader;
    assert(saved.read_at(saved.context,UINT64_C(0xfffffffe),data+2,8));
    assert(file.reads==3 && file.last_offset==UINT64_C(0x100000004));
    for(unsigned i=0;i<8;++i)assert(data[2+i]==byte_at(UINT64_C(0xfffffffe)+i));
    assert(data[0]==0xa5 && data[1]==0xa5 && data[10]==0xa5);
    assert(saved.read_at(saved.context,file.bytes,NULL,0) && file.reads==3);
    assert(!saved.read_at(saved.context,file.bytes,data,1));
    assert(!saved.read_at(saved.context,UINT64_MAX,data,2));
    assert(!saved.read_at(saved.context,0,NULL,1));
    assert(!saved.read_at(saved.context,0,(void *)(UINTPTR_MAX-1),4));
    assert(file.reads==3);
    file.mode=1;assert(!saved.read_at(saved.context,0,data,1) && !input.in_callback);
    file.mode=2;file.reads=0;
    assert(!saved.read_at(saved.context,0,data,8) && file.reads==2 && !input.in_callback);
    file.mode=3;assert(!saved.read_at(saved.context,0,data,8) && !input.in_callback);
    file.mode=0;assert(saved.read_at(saved.context,0,data,8));
    file.close_result=-1;
    assert(mp4_input_close(&input)==MP4_INPUT_CLOSE_ERROR && file.closes==1 && !input.opened && !input.in_callback);
    assert(!saved.read_at(saved.context,0,data,1));
    assert(mp4_input_close(&input)==MP4_INPUT_INVALID && file.closes==1);
    cb=callbacks(&file);file.recursive=false;file.close_result=0;file.bytes=16;file.atoms=true;
    assert(mp4_input_open(&input,"owned",&cb)==MP4_INPUT_OK);
    Mp4BoxCursor cursor=mp4_box_root(&input.reader);Mp4Box box;
    assert(mp4_box_next(&input.reader,&cursor,&box)==MP4_BOX_OK && box.type==MP4_FOURCC('f','r','e','e') && box.offset==0);
    assert(mp4_box_next(&input.reader,&cursor,&box)==MP4_BOX_OK && box.type==MP4_FOURCC('s','k','i','p') && box.offset==8);
    assert(mp4_box_next(&input.reader,&cursor,&box)==MP4_BOX_END);
    assert(mp4_input_close(&input)==MP4_INPUT_OK && file.closes==2);
    file.bytes=0;file.reads=0;
    assert(mp4_input_open(&input,"owned",&cb)==MP4_INPUT_OK);
    assert(input.reader.read_at(&input,0,NULL,0) && !file.reads);
    assert(!input.reader.read_at(&input,0,data,1) && !file.reads);
    assert(mp4_input_close(&input)==MP4_INPUT_OK && file.closes==3);
    puts("MP4 callback input: PASS");return 0;
}
