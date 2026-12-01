#define TEST_FIXED_MEMORY
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/load_fixed_layout.c"
#include "../../source/load_preflight.c"

typedef struct {unsigned char bytes[8192];size_t available,read_bytes,calls;bool fail;} Input;
static bool reader(void *opaque,uint64_t offset,void *data,size_t size)
{
    Input *in=opaque;++in->calls;
    if(in->fail || !span(in->available,offset,size))return false;
    memcpy(data,in->bytes+offset,size);in->read_bytes+=size;return true;
}
static Elf32_Ehdr header(void)
{
    Elf32_Ehdr h={0};memcpy(h.e_ident,"\177ELF",4);
    h.e_ident[EI_CLASS]=ELFCLASS32;h.e_ident[EI_DATA]=ELFDATA2LSB;h.e_ident[EI_VERSION]=EV_CURRENT;
    h.e_version=EV_CURRENT;h.e_machine=EM_ARM;h.e_type=ET_SCE_EXEC;
    h.e_phoff=sizeof(h);h.e_phentsize=sizeof(Elf32_Phdr);h.e_phnum=2;return h;
}
int main(void)
{
    Input in={.available=8192};Elf32_Ehdr h=header();
    Elf32_Phdr p[2]={{.p_type=PT_LOAD,.p_offset=4096,.p_vaddr=0x81000000,.p_filesz=16,.p_memsz=4097,.p_flags=PF_R|PF_X,.p_align=4096},
        {.p_type=PT_LOAD,.p_offset=8192,.p_vaddr=0x81002000,.p_filesz=16,.p_memsz=4096,.p_flags=PF_R|PF_W,.p_align=4096}};
    memcpy(in.bytes,&h,sizeof(h));memcpy(in.bytes+h.e_phoff,p,sizeof(p));
    LoadPreflightRegion clear[]={{0x40000000,0x40000000},{0xc0000000,0x40000000}};
    LoadPreflightRegion blocked[]={{0x40000000,0x40000000},{0x80000000,0x40000000}};
    uint64_t tag=99,baseline;const uint64_t file_size=8*1024*1024;
    assert(!load_preflight_conflict(reader,&in,file_size,clear,2,&tag) && tag);baseline=tag;
    assert(in.read_bytes==4+sizeof(h)+sizeof(p));
    in.read_bytes=0;
    assert(load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && tag==baseline);
    assert(in.read_bytes==4+sizeof(h)+sizeof(p)); /* No payload reads, including second segment beyond available. */
    LoadPreflightConflict detail={UINT32_MAX,UINT32_MAX,1,2,3,4};
    assert(load_preflight_conflict_detail(reader,&in,file_size,blocked,2,&tag,&detail) && tag==baseline);
    assert(detail.segment_index==0 && detail.region_index==1 &&
           detail.guest_start==UINT64_C(0x81000000) && detail.guest_end==UINT64_C(0x81002000) &&
           detail.region_start==UINT64_C(0x80000000) && detail.region_end==UINT64_C(0xc0000000));
    LoadPreflightRegion ordered[]={{0x81000000,0x1000},{0x81001000,0x1000}};
    assert(load_preflight_conflict_detail(reader,&in,file_size,ordered,2,&tag,&detail));
    assert(detail.segment_index==0 && detail.region_index==0 &&
           detail.region_start==UINT64_C(0x81000000) && detail.region_end==UINT64_C(0x81001000));
    memset(&detail,0xa5,sizeof(detail));
    assert(!load_preflight_conflict_detail(reader,&in,file_size,clear,2,&tag,&detail) && tag==baseline);
    const LoadPreflightConflict no_detail={0};assert(!memcmp(&detail,&no_detail,sizeof(detail)));
    assert(load_preflight_conflict_detail(reader,&in,file_size,blocked,2,&tag,NULL) && tag==baseline);
    LoadPreflightRegion edges[]={{0x81001000,1}};
    assert(load_preflight_conflict(reader,&in,file_size,edges,1,&tag)); /* Rounded final page. */
    edges[0]=(LoadPreflightRegion){0x81003000,1};
    assert(!load_preflight_conflict(reader,&in,file_size,edges,1,&tag) && tag);
    edges[0]=(LoadPreflightRegion){UINT64_MAX,2};
    assert(!load_preflight_conflict(reader,&in,file_size,edges,1,&tag) && !tag);
    for(size_t i=0;i<sizeof(h)+sizeof(p);++i) {
        in.available=i;assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);
    }
    in.available=8192;in.fail=true;
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);in.fail=false;
    h.e_type=ET_SCE_RELEXEC;memcpy(in.bytes,&h,sizeof(h));
    memset(&detail,0xa5,sizeof(detail));
    assert(!load_preflight_conflict_detail(reader,&in,file_size,blocked,2,&tag,&detail) && !tag);
    assert(!memcmp(&detail,&no_detail,sizeof(detail)));
    h=header();h.e_phnum=65;memcpy(in.bytes,&h,sizeof(h));
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);
    h=header();++h.e_phoff;memcpy(in.bytes,&h,sizeof(h));
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);
    h=header();p[1].p_vaddr=p[0].p_vaddr;memcpy(in.bytes,&h,sizeof(h));memcpy(in.bytes+h.e_phoff,p,sizeof(p));
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);p[1].p_vaddr=0x81002000;

    /* SELF metadata is independent of compressed/uncompressed payload placement. */
    SCE_header self={.magic=0x00454353,.version=3,.header_type=1,.header_len=4096,
        .elf_offset=sizeof(SCE_header),.phdr_offset=sizeof(SCE_header)+sizeof(h),.section_info_offset=512};
    segment_info d[2]={{.offset=4096,.length=100,.compression=2,.encryption=2},
        {.offset=8192,.length=100,.compression=1,.encryption=2}};
    memcpy(in.bytes,&self,sizeof(self));memcpy(in.bytes+self.elf_offset,&h,sizeof(h));
    memcpy(in.bytes+self.phdr_offset,p,sizeof(p));memcpy(in.bytes+self.section_info_offset,d,sizeof(d));
    in.read_bytes=0;assert(load_preflight_conflict(reader,&in,file_size,blocked,2,&tag));
    assert(in.read_bytes==4+sizeof(self)+sizeof(h)+sizeof(p)+sizeof(d));baseline=tag;
    assert(!load_preflight_conflict(reader,&in,file_size,clear,2,&tag) && tag==baseline);
    p[1].p_memsz=8192;memcpy(in.bytes+self.phdr_offset,p,sizeof(p));
    assert(load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && tag!=baseline);
    d[0].offset=UINT64_MAX;memcpy(in.bytes+self.section_info_offset,d,sizeof(d));
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);
    d[0].offset=4096;d[0].encryption=1;memcpy(in.bytes+self.section_info_offset,d,sizeof(d));
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && !tag);
    h.e_phnum=64;self.phdr_offset=256;self.section_info_offset=4096;
    Elf32_Phdr many[64]={0};segment_info info[64]={0};
    memcpy(many,p,sizeof(p));d[0].encryption=2;memcpy(info,d,sizeof(d));
    memcpy(in.bytes,&self,sizeof(self));memcpy(in.bytes+self.elf_offset,&h,sizeof(h));
    memcpy(in.bytes+self.phdr_offset,many,sizeof(many));memcpy(in.bytes+self.section_info_offset,info,sizeof(info));
    in.read_bytes=0;
    assert(load_preflight_conflict(reader,&in,file_size,blocked,2,&tag) && tag);
    assert(in.read_bytes==4+sizeof(self)+sizeof(h)+sizeof(many)+sizeof(info));
    memset(&detail,0xa5,sizeof(detail));
    assert(!load_preflight_conflict_detail(NULL,&in,file_size,blocked,2,&tag,&detail) && !tag);
    assert(!memcmp(&detail,&no_detail,sizeof(detail)));
    assert(!load_preflight_conflict(reader,&in,UINT64_MAX,blocked,2,&tag) && !tag);
    assert(!load_preflight_conflict(reader,&in,file_size,blocked,2,NULL));
    memset(&detail,0xa5,sizeof(detail));
    assert(!load_preflight_conflict_detail(reader,&in,file_size,blocked,2,NULL,&detail));
    assert(!memcmp(&detail,&no_detail,sizeof(detail)));
    puts("Layout preflight: bounded header-only ELF/SELF reads, rounded ranges, identity, malformed/unsupported fallback and no payload access passed.");
}
