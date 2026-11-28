#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"

static uint8_t bytes[4096];
static size_t used,ref_flags,description_ref,stsc_entry,stts_entry,ctts_version,stss_entry,size_header,chunk_entries;
static uint64_t file_size,payload;
static unsigned reads,fail_read;
static Mp4Track fixture_track;
static void put32(uint32_t v) { assert(used+4<=sizeof(bytes)); bytes[used++]=v>>24; bytes[used++]=v>>16; bytes[used++]=v>>8; bytes[used++]=v; }
static void put64(uint64_t v) { put32(v>>32); put32(v); }
static void patch32(size_t p,uint32_t v) { bytes[p]=v>>24; bytes[p+1]=v>>16; bytes[p+2]=v>>8; bytes[p+3]=v; }
static size_t box_start(uint32_t type) { size_t p=used; put32(0); put32(type); return p; }
static void box_end(size_t p) { patch32(p,used-p); }
static bool memory_read(void *ctx,uint64_t p,void *data,size_t n)
{
    (void)ctx; if(++reads==fail_read)return false;
    assert(p<=used && n<=used-p); memcpy(data,bytes+(size_t)p,n); return true;
}
static Mp4Reader fixture_reader(void) { return (Mp4Reader){memory_read,NULL,file_size}; }
static void make(unsigned bits,bool wide,bool signed_offsets)
{
    used=0; reads=0; fail_read=0; memset(bytes,0,sizeof(bytes));
    size_t trak=box_start(FCC('t','r','a','k'));
    size_t mdia=box_start(FCC('m','d','i','a'));
    size_t minf=box_start(FCC('m','i','n','f'));
    size_t dinf=box_start(FCC('d','i','n','f'));
    size_t dref=box_start(FCC('d','r','e','f')); put32(0); put32(1);
    size_t url=box_start(FCC('u','r','l',' ')); ref_flags=used; put32(1); box_end(url); box_end(dref); box_end(dinf);
    size_t stbl=box_start(FCC('s','t','b','l'));
    size_t stsd=box_start(FCC('s','t','s','d')); put32(0); put32(1);
    size_t avc1=box_start(FCC('a','v','c','1')); put32(0); description_ref=used; put32(1); box_end(avc1); box_end(stsd);
    size_t stsc=box_start(FCC('s','t','s','c')); put32(0); put32(2); stsc_entry=used;
    put32(1); put32(2); put32(1); put32(3); put32(1); put32(1); box_end(stsc);
    size_t stts=box_start(FCC('s','t','t','s')); put32(0); put32(2); stts_entry=used;
    put32(3); put32(10); put32(2); put32(20); box_end(stts);
    size_t ctts=box_start(FCC('c','t','t','s')); ctts_version=used; put32(signed_offsets?0x01000000:0); put32(2);
    put32(2); put32(7); put32(3); put32(signed_offsets?UINT32_C(0xfffffffb):5); box_end(ctts);
    size_t stss=box_start(FCC('s','t','s','s')); put32(0); put32(2); stss_entry=used; put32(1); put32(4); box_end(stss);
    size_t stsz=box_start(bits && bits!=32?FCC('s','t','z','2'):FCC('s','t','s','z'));
    size_header=used; put32(0); put32(bits && bits!=32?bits:bits?0:2); put32(5);
    if(bits==4) { bytes[used++]=0x32; bytes[used++]=0x41; bytes[used++]=0x20; }
    if(bits==8) { memcpy(bytes+used,"\3\2\4\1\2",5); used+=5; }
    if(bits==16) { memcpy(bytes+used,"\0\3\0\2\0\4\0\1\0\2",10); used+=10; }
    if(bits==32) { put32(3); put32(2); put32(4); put32(1); put32(2); }
    box_end(stsz);
    size_t offsets=box_start(wide?FCC('c','o','6','4'):FCC('s','t','c','o')); put32(0); put32(3); chunk_entries=used;
    for(unsigned i=0;i<3;++i) { if(wide)put64(0); else put32(0); }
    box_end(offsets); box_end(stbl); box_end(minf); box_end(mdia); box_end(trak);
    fixture_track=(Mp4Track){.container={.offset=0,.size=used,.payload_offset=8,.payload_size=used-8,.type=FCC('t','r','a','k')}};
    size_t mdat=box_start(FCC('m','d','a','t'));
    if(wide) { patch32(mdat,1); put64(UINT64_C(0x100000030)); }
    payload=used+(wide?UINT64_C(0x100000000):0);
    file_size=wide?mdat+UINT64_C(0x100000030):used+32;
    if(!wide) { used+=32; box_end(mdat); }
    for(unsigned i=0;i<3;++i) {
        uint64_t offset=payload+i*8;
        if(wide) { patch32(chunk_entries+i*8,offset>>32); patch32(chunk_entries+i*8+4,offset); }
        else patch32(chunk_entries+i*4,offset);
    }
}
static Mp4SampleResult fixture_open(Mp4Samples *s) { Mp4Reader r=fixture_reader(); return mp4_samples_open(&r,&fixture_track,s); }
static void open_error(Mp4SampleResult expected)
{
    Mp4Samples s,before; memset(&s,0xa5,sizeof(s)); memcpy(&before,&s,sizeof(s));
    assert(fixture_open(&s)==expected && !memcmp(&s,&before,sizeof(s)));
}
static void next_error(Mp4Samples *s,Mp4SampleCursor *c,Mp4SampleResult expected)
{
    Mp4SampleCursor before=*c; Mp4Sample sample,old; memset(&sample,0xa5,sizeof(sample)); memcpy(&old,&sample,sizeof(old));
    assert(mp4_sample_next(s,c,&sample)==expected);
    assert(!memcmp(c,&before,sizeof(before)) && !memcmp(&sample,&old,sizeof(old)));
}
static bool file_read(void *ctx,uint64_t p,void *data,size_t n)
{
    return p<=INT64_MAX && !fseeko(ctx,(off_t)p,SEEK_SET) && fread(data,1,n,ctx)==n;
}
int main(int argc,char **argv)
{
    const unsigned formats[]={0,4,8,16,32};
    for(unsigned f=0;f<5;++f)for(unsigned wide=0;wide<2;++wide)for(unsigned sign=0;sign<2;++sign) {
        make(formats[f],wide,sign); Mp4Samples s; assert(fixture_open(&s)==MP4_SAMPLE_OK);
        assert(s.sample_count==5 && s.description_count==1);
        Mp4Box description,old; memset(&description,0xa5,sizeof(description)); memcpy(&old,&description,sizeof(old));
        assert(mp4_sample_description(&s,0,&description)==MP4_SAMPLE_INVALID && !memcmp(&description,&old,sizeof(old)));
        assert(mp4_sample_description(&s,2,&description)==MP4_SAMPLE_INVALID && !memcmp(&description,&old,sizeof(old)));
        reads=0; fail_read=1;
        assert(mp4_sample_description(&s,1,&description)==MP4_SAMPLE_IO_ERROR && !memcmp(&description,&old,sizeof(old)));
        fail_read=0;
        assert(mp4_sample_description(&s,1,&description)==MP4_SAMPLE_OK && description.type==FCC('a','v','c','1') && description.payload_size==8);
        Mp4SampleCursor c={0}; const uint32_t sizes[]={3,2,4,1,2},times[]={0,10,20,30,50},durations[]={10,10,10,20,20};
        for(unsigned i=0;i<5;++i) {
            Mp4SampleCursor start=c; unsigned first_reads=reads; Mp4Sample sample;
            assert(mp4_sample_next(&s,&c,&sample)==MP4_SAMPLE_OK);
            assert(sample.size==(formats[f]?sizes[i]:2));
            uint64_t expected=payload+(i<2?(i?formats[f]?3:2:0):i<4?8+(i==3?(formats[f]?4:2):0):16);
            assert(sample.offset==expected && sample.dts==times[i] && sample.duration==durations[i]);
            assert(sample.pts==(int64_t)times[i]+(i<2?7:sign?-5:5));
            assert(sample.sync==(i==0 || i==3) && sample.description_index==1);
            unsigned calls=reads-first_reads;
            for(unsigned call=1;call<=calls;++call) {
                Mp4SampleCursor retry=start; reads=0; fail_read=call; next_error(&s,&retry,MP4_SAMPLE_IO_ERROR);
            }
            reads=0; fail_read=0;
        }
        next_error(&s,&c,MP4_SAMPLE_END);
        next_error(&s,&c,MP4_SAMPLE_END);
        c=(Mp4SampleCursor){0}; Mp4Sample reset;
        assert(mp4_sample_next(&s,&c,&reset)==MP4_SAMPLE_OK && reset.offset==payload && !reset.dts);
    }
    make(32,false,true); Mp4Samples s; assert(fixture_open(&s)==MP4_SAMPLE_OK); unsigned total=reads;
    for(unsigned call=1;call<=total;++call) { reads=0; fail_read=call; open_error(MP4_SAMPLE_IO_ERROR); }
    make(32,false,true); patch32(stsc_entry,2); open_error(MP4_SAMPLE_INVALID);
    make(32,false,true); patch32(stsc_entry+12,1); open_error(MP4_SAMPLE_INVALID);
    make(32,false,true); patch32(stsc_entry+8,2); open_error(MP4_SAMPLE_INVALID);
    make(32,false,true); patch32(stts_entry,4); open_error(MP4_SAMPLE_INVALID);
    make(32,false,true); patch32(stss_entry+4,1); open_error(MP4_SAMPLE_INVALID);
    make(32,false,true); patch32(ref_flags,0); open_error(MP4_SAMPLE_UNSUPPORTED);
    make(32,false,true); patch32(description_ref,0); open_error(MP4_SAMPLE_INVALID);
    make(4,false,true); bytes[size_header+7]=12; open_error(MP4_SAMPLE_UNSUPPORTED);
    make(32,false,true); bytes[ctts_version]=2; open_error(MP4_SAMPLE_UNSUPPORTED);
    make(32,false,true); patch32(size_header+8,ENTRY_LIMIT+1); open_error(MP4_SAMPLE_LIMIT);
    make(0,false,true); patch32(size_header+8,ENTRY_LIMIT);
    patch32(ctts_version+8,ENTRY_LIMIT-3);
    patch32(stts_entry,ENTRY_LIMIT-2); patch32(stsc_entry+4,(ENTRY_LIMIT-2)/2); patch32(stsc_entry+16,2);
    assert(fixture_open(&s)==MP4_SAMPLE_OK && s.sample_count==ENTRY_LIMIT);
    make(32,false,true);
    for(unsigned i=1;i<64;++i) { size_t p=box_start(FCC('m','d','a','t')); box_end(p); }
    file_size=used; assert(fixture_open(&s)==MP4_SAMPLE_OK && s.media_count==64);
    size_t extra=box_start(FCC('m','d','a','t')); box_end(extra); file_size=used;
    open_error(MP4_SAMPLE_LIMIT);
    make(32,false,true); patch32(chunk_entries,1); assert(fixture_open(&s)==MP4_SAMPLE_OK);
    Mp4SampleCursor c={0}; next_error(&s,&c,MP4_SAMPLE_INVALID); /* header is not media */
    make(32,false,true); patch32(size_header+12,33); assert(fixture_open(&s)==MP4_SAMPLE_OK);
    c=(Mp4SampleCursor){0}; next_error(&s,&c,MP4_SAMPLE_INVALID); /* extent crosses mdat */
    make(32,false,true); patch32(ctts_version+12,UINT32_C(0xfffffff9)); assert(fixture_open(&s)==MP4_SAMPLE_OK);
    c=(Mp4SampleCursor){0}; Mp4Sample negative;
    assert(mp4_sample_next(&s,&c,&negative)==MP4_SAMPLE_OK && negative.pts==-7 && !negative.dts);
    make(32,false,true); patch32(stss_entry-12,FCC('f','r','e','e')); patch32(ctts_version-4,FCC('f','r','e','e'));
    assert(fixture_open(&s)==MP4_SAMPLE_OK); c=(Mp4SampleCursor){0};
    for(unsigned i=0;i<5;++i) { Mp4Sample sample; assert(mp4_sample_next(&s,&c,&sample)==MP4_SAMPLE_OK && sample.sync && sample.pts==(int64_t)sample.dts); }
    if(argc==2) {
        FILE *file=fopen(argv[1],"rb"); assert(file && !fseeko(file,0,SEEK_END)); off_t length=ftello(file); assert(length>=0);
        Mp4Reader r={file_read,file,(uint64_t)length}; Mp4Movie movie; assert(mp4_movie_read(&r,&movie)==MP4_MOVIE_OK);
        for(unsigned i=0;i<movie.track_count;++i) {
            Mp4SampleResult opened=mp4_samples_open(&r,&movie.tracks[i],&s);
            if(movie.fragmented) { assert(opened==MP4_SAMPLE_UNSUPPORTED); continue; }
            assert(opened==MP4_SAMPLE_OK); c=(Mp4SampleCursor){0};
            for(;;) { Mp4Sample sample; Mp4SampleResult result=mp4_sample_next(&s,&c,&sample); if(result==MP4_SAMPLE_END)break; assert(result==MP4_SAMPLE_OK);
                printf("SAMPLE %u %u %llu %u %llu %lld %u %u\n",i,c.index,(unsigned long long)sample.offset,sample.size,(unsigned long long)sample.dts,(long long)sample.pts,sample.duration,sample.sync);
            }
        }
        if(movie.fragmented)puts("MP4 fragmented sample tables: UNSUPPORTED");
        fclose(file);
    }
    puts("MP4 samples: PASS"); return 0;
}
