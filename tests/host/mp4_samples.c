#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_time.c"

static uint8_t bytes[10000];
static size_t used,ref_flags,description_ref,stsc_entry,stts_entry,ctts_version,stss_entry,size_header,chunk_entries;
static uint64_t file_size,payload;
static unsigned reads,fail_read;
static size_t read_limit;
static bool timing_only;
static Mp4Table allowed_timing,allowed_composition;
static Mp4Track fixture_track;
static void put32(uint32_t v) { assert(used+4<=sizeof(bytes)); bytes[used++]=v>>24; bytes[used++]=v>>16; bytes[used++]=v>>8; bytes[used++]=v; }
static void put64(uint64_t v) { put32(v>>32); put32(v); }
static void patch32(size_t p,uint32_t v) { bytes[p]=v>>24; bytes[p+1]=v>>16; bytes[p+2]=v>>8; bytes[p+3]=v; }
static size_t box_start(uint32_t type) { size_t p=used; put32(0); put32(type); return p; }
static void box_end(size_t p) { patch32(p,used-p); }
static bool memory_read(void *ctx,uint64_t p,void *data,size_t n)
{
    (void)ctx; if(++reads==fail_read)return false;
    if(read_limit && (p>read_limit || n>read_limit-p))return false;
    if(timing_only) {
        bool timing=p>=allowed_timing.offset && p+n<=allowed_timing.offset+(uint64_t)allowed_timing.count*allowed_timing.stride;
        bool composition=p>=allowed_composition.offset && p+n<=allowed_composition.offset+(uint64_t)allowed_composition.count*allowed_composition.stride;
        assert(timing || composition);
    }
    assert(p<=used && n<=used-p); memcpy(data,bytes+(size_t)p,n); return true;
}
static Mp4Reader fixture_reader(void) { return (Mp4Reader){memory_read,NULL,file_size}; }
static void make_count(unsigned bits,bool wide,bool signed_offsets,uint32_t count)
{
    used=0; reads=0; fail_read=0;read_limit=0; memset(bytes,0,sizeof(bytes));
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
    put32(1); put32(count==5?2:1); put32(1); put32(count==5?3:2); put32(count==5?1:(count-1)/2); put32(1); box_end(stsc);
    size_t stts=box_start(FCC('s','t','t','s')); put32(0); put32(2); stts_entry=used;
    put32(3); put32(10); put32(count-3); put32(20); box_end(stts);
    size_t ctts=box_start(FCC('c','t','t','s')); ctts_version=used; put32(signed_offsets?0x01000000:0); put32(2);
    put32(2); put32(7); put32(count-2); put32(signed_offsets?UINT32_C(0xfffffffb):5); box_end(ctts);
    size_t stss=box_start(FCC('s','t','s','s')); put32(0); put32(2); stss_entry=used; put32(1); put32(4); box_end(stss);
    size_t stsz=box_start(bits && bits!=32?FCC('s','t','z','2'):FCC('s','t','s','z'));
    size_header=used; put32(0); put32(bits && bits!=32?bits:bits?0:2); put32(count);
    const uint32_t sizes[]={3,2,4,1,2};
    if(bits==4)for(uint32_t i=0;i<count;i+=2)bytes[used++]=(uint8_t)((sizes[i%5]<<4)|(i+1<count?sizes[(i+1)%5]:0));
    if(bits==8)for(uint32_t i=0;i<count;++i)bytes[used++]=(uint8_t)sizes[i%5];
    if(bits==16)for(uint32_t i=0;i<count;++i){bytes[used++]=0;bytes[used++]=(uint8_t)sizes[i%5];}
    if(bits==32)for(uint32_t i=0;i<count;++i)put32(sizes[i%5]);
    box_end(stsz);
    size_t offsets=box_start(wide?FCC('c','o','6','4'):FCC('s','t','c','o')); put32(0); put32(3); chunk_entries=used;
    for(unsigned i=0;i<3;++i) { if(wide)put64(0); else put32(0); }
    box_end(offsets); box_end(stbl); box_end(minf); box_end(mdia); box_end(trak);
    fixture_track=(Mp4Track){.container={.offset=0,.size=used,.payload_offset=8,.payload_size=used-8,.type=FCC('t','r','a','k')}};
    size_t mdat=box_start(FCC('m','d','a','t'));
    if(wide) { patch32(mdat,1); put64(UINT64_C(0x100000030)); }
    payload=used+(wide?UINT64_C(0x100000000):0);
    file_size=wide?mdat+UINT64_C(0x100000030):used+(count==5?32:4096);
    if(!wide) { used+=count==5?32:4096; box_end(mdat); }
    for(unsigned i=0;i<3;++i) {
        uint64_t offset=payload+i*8;
        if(wide) { patch32(chunk_entries+i*8,offset>>32); patch32(chunk_entries+i*8+4,offset); }
        else patch32(chunk_entries+i*4,offset);
    }
}
static void make(unsigned bits,bool wide,bool sign){make_count(bits,wide,sign,5);}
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
static bool same_sample(const Mp4Sample *a,const Mp4Sample *b)
{
    return a->offset==b->offset && a->dts==b->dts && a->pts==b->pts && a->size==b->size &&
        a->duration==b->duration && a->description_index==b->description_index && a->sync==b->sync;
}
static void seek_error(const Mp4Samples *s,uint64_t target,bool sync,Mp4SampleResult expected)
{
    Mp4SampleCursor c,before;Mp4Sample sample,old;memset(&c,0xa5,sizeof(c));before=c;
    memset(&sample,0xa5,sizeof(sample));old=sample;
    assert(mp4_sample_seek_dts(s,target,sync,&c,&sample)==expected);
    assert(!memcmp(&c,&before,sizeof(c)) && !memcmp(&sample,&old,sizeof(sample)));
}
static void seek_tests(const Mp4Samples *s)
{
    Mp4Sample expected[5];Mp4SampleCursor linear={0};
    for(unsigned i=0;i<5;++i)assert(mp4_sample_next(s,&linear,&expected[i])==MP4_SAMPLE_OK);
    allowed_timing=s->timing;allowed_composition=s->composition;timing_only=true;
    Mp4TimeCursor walk={0};
    for(unsigned i=0;i<5;++i) {
        Mp4SampleTime time,old;memset(&time,0xa5,sizeof(time));old=time;reads=0;
        assert(mp4_sample_time(s,i,&time)==MP4_SAMPLE_OK && time.dts==expected[i].dts && time.pts==expected[i].pts && time.duration==expected[i].duration);
        unsigned calls=reads;
        for(unsigned n=1;n<=calls;++n) {reads=0;fail_read=n;time=old;assert(mp4_sample_time(s,i,&time)==MP4_SAMPLE_IO_ERROR && !memcmp(&time,&old,sizeof(time)));}
        fail_read=0;reads=0;Mp4TimeCursor before=walk;
        assert(mp4_sample_time_next(s,&walk,&time)==MP4_SAMPLE_OK && time.dts==expected[i].dts && time.pts==expected[i].pts && time.duration==expected[i].duration);
        calls=reads;
        for(unsigned n=1;n<=calls;++n) {
            reads=0;fail_read=n;Mp4TimeCursor retry=before;time=old;
            assert(mp4_sample_time_next(s,&retry,&time)==MP4_SAMPLE_IO_ERROR && !memcmp(&retry,&before,sizeof(retry)) && !memcmp(&time,&old,sizeof(time)));
        }
        fail_read=0;
    }
    Mp4SampleTime absent,saved;memset(&absent,0xa5,sizeof(absent));saved=absent;Mp4TimeCursor finished=walk;
    assert(mp4_sample_time(s,5,&absent)==MP4_SAMPLE_END && !memcmp(&absent,&saved,sizeof(saved)));
    assert(mp4_sample_time_next(s,&walk,&absent)==MP4_SAMPLE_END && !memcmp(&walk,&finished,sizeof(walk)) && !memcmp(&absent,&saved,sizeof(saved)));
    timing_only=false;
    for(unsigned i=0;i<5;++i) {
        Mp4SampleCursor cursor;Mp4Sample sample;reads=0;
        assert(mp4_sample_seek_index(s,i,&cursor,&sample)==MP4_SAMPLE_OK && cursor.index==i && same_sample(&sample,&expected[i]));
        unsigned calls=reads;
        for(unsigned n=1;n<=calls;++n) {
            reads=0;fail_read=n;memset(&cursor,0xa5,sizeof(cursor));Mp4SampleCursor old=cursor;
            memset(&sample,0xa5,sizeof(sample));Mp4Sample before=sample;
            assert(mp4_sample_seek_index(s,i,&cursor,&sample)==MP4_SAMPLE_IO_ERROR);
            assert(!memcmp(&cursor,&old,sizeof(cursor)) && !memcmp(&sample,&before,sizeof(sample)));
        }
        fail_read=0;
    }
    for(unsigned i=0;i<=5;++i)for(unsigned direction=0;direction<4;++direction) {
        unsigned selected=5;
        for(unsigned j=0;j<5;++j)if(expected[j].sync) {
            bool eligible=direction==MP4_SYNC_AT_OR_BEFORE?j<=i:direction==MP4_SYNC_BEFORE?j<i:
                          direction==MP4_SYNC_AT_OR_AFTER?j>=i:j>i;
            if(eligible && (selected==5 || (direction<2?j>selected:j<selected)))selected=j;
        }
        uint32_t found=123;reads=0;
        Mp4SampleResult result=mp4_sample_find_sync(s,i,(Mp4SyncDirection)direction,&found);
        assert(result==(selected==5?MP4_SAMPLE_END:MP4_SAMPLE_OK) && found==(selected==5?123:selected));
        unsigned calls=reads;
        for(unsigned n=1;n<=calls;++n) {
            reads=0;fail_read=n;found=123;
            assert(mp4_sample_find_sync(s,i,(Mp4SyncDirection)direction,&found)==MP4_SAMPLE_IO_ERROR && found==123);
        }
        fail_read=0;
    }
    Mp4Samples empty=*s;empty.has_sync=true;empty.sync.count=0;
    uint32_t found=123;assert(mp4_sample_find_sync(&empty,0,MP4_SYNC_AT_OR_AFTER,&found)==MP4_SAMPLE_END && found==123);
    assert(mp4_sample_find_sync(s,6,MP4_SYNC_AFTER,&found)==MP4_SAMPLE_INVALID && found==123);
    assert(mp4_sample_find_sync(s,0,(Mp4SyncDirection)-1,&found)==MP4_SAMPLE_INVALID && found==123);
    Mp4SampleCursor end,old;Mp4Sample tail,before;memset(&end,0xa5,sizeof(end));old=end;memset(&tail,0xa5,sizeof(tail));before=tail;
    assert(mp4_sample_seek_index(s,5,&end,&tail)==MP4_SAMPLE_END && !memcmp(&end,&old,sizeof(end)) && !memcmp(&tail,&before,sizeof(tail)));
    for(unsigned i=0;i<5;++i)for(unsigned position=0;position<3;++position)for(unsigned sync=0;sync<2;++sync) {
        uint64_t target=expected[i].dts+(position==0?0:position==1?expected[i].duration/2:expected[i].duration?expected[i].duration-1:0);
        unsigned selected=5;
        for(unsigned j=0;j<5;++j)if(target>=expected[j].dts && target-expected[j].dts<expected[j].duration)selected=j;
        if(sync && selected<5){while(selected && !expected[selected].sync)--selected;if(!expected[selected].sync)selected=5;}
        if(selected==5){seek_error(s,target,sync,MP4_SAMPLE_END);continue;}
        Mp4SampleCursor c;Mp4Sample preview;reads=0;
        assert(mp4_sample_seek_dts(s,target,sync,&c,&preview)==MP4_SAMPLE_OK && c.index==selected && same_sample(&preview,&expected[selected]));
        unsigned calls=reads;
        for(unsigned n=1;n<=calls;++n){reads=0;fail_read=n;seek_error(s,target,sync,MP4_SAMPLE_IO_ERROR);}fail_read=0;
        for(unsigned j=selected;j<5;++j){Mp4Sample sample;assert(mp4_sample_next(s,&c,&sample)==MP4_SAMPLE_OK && same_sample(&sample,&expected[j]));}
        next_error((Mp4Samples *)s,&c,MP4_SAMPLE_END);
    }
    seek_error(s,expected[4].dts+expected[4].duration,false,MP4_SAMPLE_END);seek_error(s,UINT64_MAX,true,MP4_SAMPLE_END);
}
static bool file_read(void *ctx,uint64_t p,void *data,size_t n)
{
    return p<=INT64_MAX && !fseeko(ctx,(off_t)p,SEEK_SET) && fread(data,1,n,ctx)==n;
}
static void provider_extent_tests(void)
{
    make(32,false,true);
    Mp4Samples strict,s;Mp4SampleCursor cursor={0};Mp4Sample expected,actual;
    assert(fixture_open(&strict)==MP4_SAMPLE_OK);
    assert(mp4_sample_next(&strict,&cursor,&expected)==MP4_SAMPLE_OK);
    Mp4Reader reader=fixture_reader();
    /* Only metadata is readable; the containing file extends beyond 4 GiB. */
    reader.size=UINT64_C(0x100000000)+file_size;read_limit=(size_t)payload-8;
    assert(mp4_samples_open_provider(&reader,&fixture_track,&s)==MP4_SAMPLE_OK);
    cursor=(Mp4SampleCursor){0};
    assert(mp4_sample_next(&s,&cursor,&actual)==MP4_SAMPLE_OK && same_sample(&expected,&actual));
    assert(mp4_samples_open(&reader,&fixture_track,&strict)==MP4_SAMPLE_IO_ERROR);
    read_limit=0;
    patch32((size_t)payload-4,FCC('f','r','e','e'));reader.size=file_size;
    assert(mp4_samples_open_provider(&reader,&fixture_track,&s)==MP4_SAMPLE_OK);
    cursor=(Mp4SampleCursor){0};
    assert(mp4_sample_next(&s,&cursor,&actual)==MP4_SAMPLE_OK && same_sample(&expected,&actual));
    assert(mp4_samples_open(&reader,&fixture_track,&strict)==MP4_SAMPLE_INVALID);
    patch32(chunk_entries,(uint32_t)file_size-1);
    assert(mp4_samples_open_provider(&reader,&fixture_track,&s)==MP4_SAMPLE_OK);
    cursor=(Mp4SampleCursor){0};next_error(&s,&cursor,MP4_SAMPLE_INVALID);
    patch32(stsc_entry+4,0);
    memset(&s,0xa5,sizeof(s));strict=s;
    assert(mp4_samples_open_provider(&reader,&fixture_track,&s)==MP4_SAMPLE_INVALID && !memcmp(&s,&strict,sizeof(s)));
    make(32,true,true);reader=fixture_reader();reader.size=UINT64_MAX;
    patch32(chunk_entries,UINT32_MAX);patch32(chunk_entries+4,UINT32_MAX-1);
    assert(mp4_samples_open_provider(&reader,&fixture_track,&s)==MP4_SAMPLE_OK);
    cursor=(Mp4SampleCursor){0};next_error(&s,&cursor,MP4_SAMPLE_INVALID);
}
int main(int argc,char **argv)
{
    provider_extent_tests();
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
        seek_tests(&s);
        c=(Mp4SampleCursor){0}; Mp4Sample reset;
        assert(mp4_sample_next(&s,&c,&reset)==MP4_SAMPLE_OK && reset.offset==payload && !reset.dts);
    }
    for(unsigned format=0;format<5;++format) {
        make_count(formats[format],false,true,259);Mp4Samples many;assert(fixture_open(&many)==MP4_SAMPLE_OK);
        Mp4Sample expected[259];Mp4SampleCursor walk={0};
        for(unsigned i=0;i<259;++i)assert(mp4_sample_next(&many,&walk,&expected[i])==MP4_SAMPLE_OK);
        for(unsigned i=129;i<259;i+=129) {
            Mp4SampleCursor cursor;Mp4Sample sample;reads=0;
            assert(mp4_sample_seek_dts(&many,expected[i].dts,false,&cursor,&sample)==MP4_SAMPLE_OK && same_sample(&sample,&expected[i]));
            unsigned calls=reads;assert(calls<25);
            for(unsigned n=1;n<=calls;++n){reads=0;fail_read=n;seek_error(&many,expected[i].dts,false,MP4_SAMPLE_IO_ERROR);}fail_read=0;
            assert(mp4_sample_next(&many,&cursor,&sample)==MP4_SAMPLE_OK && same_sample(&sample,&expected[i]));
        }
    }
    make(32,false,true);patch32(stts_entry+4,0);Mp4Samples zero;assert(fixture_open(&zero)==MP4_SAMPLE_OK);seek_tests(&zero);
    make(32,false,true);patch32(stss_entry,2);assert(fixture_open(&zero)==MP4_SAMPLE_OK);seek_tests(&zero);
    make(32,false,true);patch32(stss_entry-12,FCC('f','r','e','e'));assert(fixture_open(&zero)==MP4_SAMPLE_OK);seek_tests(&zero);
    /* Four million constant-size samples: jump by runs, not sample iteration. */
    make(0,true,true);patch32(size_header+8,ENTRY_LIMIT);patch32(ctts_version+8,ENTRY_LIMIT-3);
    patch32(stts_entry,ENTRY_LIMIT-2);patch32(stsc_entry+4,(ENTRY_LIMIT-2)/2);patch32(stsc_entry+16,2);
    size_t mdat_at=(size_t)fixture_track.container.size;patch32(mdat_at+12,0x30+(ENTRY_LIMIT*2));file_size+=ENTRY_LIMIT*2;
    assert(fixture_open(&zero)==MP4_SAMPLE_OK);reads=0;Mp4SampleCursor jump;Mp4Sample preview;
    uint64_t last_dts=(uint64_t)(ENTRY_LIMIT-2)*10+20;
    assert(mp4_sample_seek_dts(&zero,last_dts+19,false,&jump,&preview)==MP4_SAMPLE_OK && jump.index==ENTRY_LIMIT-1 && preview.dts==last_dts);
    assert(reads<20);printf("Indexed seek over %u samples: %u metadata reads, no payload reads\n",ENTRY_LIMIT,reads);
    reads=0;
    assert(mp4_sample_seek_index(&zero,ENTRY_LIMIT-1,&jump,&preview)==MP4_SAMPLE_OK && jump.index==ENTRY_LIMIT-1 && preview.dts==last_dts);
    assert(reads<20);printf("Indexed sample lookup over %u samples: %u metadata reads, no payload reads\n",ENTRY_LIMIT,reads);
    allowed_timing=zero.timing;allowed_composition=zero.composition;timing_only=true;reads=0;
    Mp4TimeCursor timed={0};Mp4SampleTime stamp;
    for(unsigned i=0;i<ENTRY_LIMIT;++i)assert(mp4_sample_time_next(&zero,&timed,&stamp)==MP4_SAMPLE_OK);
    assert(stamp.dts==last_dts && stamp.pts==preview.pts && reads==zero.timing.count+zero.composition.count);
    printf("Timing walk over %u samples: %u timing-table reads, no payload/chunk/size reads\n",ENTRY_LIMIT,reads);
    timing_only=false;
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
            Mp4Timeline timeline;assert(mp4_timeline_open(&r,&movie.tracks[i],movie.timescale,&timeline)==MP4_TIME_OK);
            printf("TIMELINE %u %u %u %llu %u %u\n",i,timeline.movie_scale,timeline.media_scale,(unsigned long long)timeline.duration,timeline.edited,timeline.count);
            unsigned edit=0;if(timeline.edited){while(edit<timeline.count && (timeline.edits[edit].media_start<0 || timeline.edits[edit].dwell))++edit;assert(edit<timeline.count);}

            for(;;) { Mp4Sample sample; Mp4SampleResult result=mp4_sample_next(&s,&c,&sample); if(result==MP4_SAMPLE_END)break; assert(result==MP4_SAMPLE_OK);
                int64_t floor_pts,ceil_pts;
                assert(mp4_timeline_timestamp(&timeline,edit,sample.pts,MP4_TIME_FLOOR,&floor_pts)==MP4_TIME_OK);
                assert(mp4_timeline_timestamp(&timeline,edit,sample.pts,MP4_TIME_CEIL,&ceil_pts)==MP4_TIME_OK);
                printf("TIME %u %u %lld %lld\n",i,c.index,(long long)floor_pts,(long long)ceil_pts);
                Mp4SampleCursor seek;Mp4Sample preview;
                assert(mp4_sample_seek_dts(&s,sample.dts,false,&seek,&preview)==MP4_SAMPLE_OK && same_sample(&sample,&preview));
                Mp4Sample reread;assert(mp4_sample_next(&s,&seek,&reread)==MP4_SAMPLE_OK && same_sample(&reread,&sample));
                printf("SAMPLE %u %u %llu %u %llu %lld %u %u\n",i,c.index,(unsigned long long)sample.offset,sample.size,(unsigned long long)sample.dts,(long long)sample.pts,sample.duration,sample.sync);
            }
        }
        if(movie.fragmented)puts("MP4 fragmented sample tables: UNSUPPORTED");
        fclose(file);
    }
    puts("MP4 samples: PASS"); return 0;
}
