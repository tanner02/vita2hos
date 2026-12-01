#include <string.h>
#include "load_preflight.h"
#include "load_fixed.h"
#include "sce-elf.h"
#include "self.h"

static bool span(uint64_t total,uint64_t offset,uint64_t size)
{return offset<=total && size<=total-offset;}
static void hash_bytes(uint64_t *tag,const void *data,size_t size)
{
    const unsigned char *p=data;
    for(size_t i=0;i<size;++i)*tag=(*tag^p[i])*UINT64_C(1099511628211);
}
bool load_preflight_conflict_detail(LoadPreflightRead read,void *user,uint64_t file_size,
    const LoadPreflightRegion *regions,size_t region_count,uint64_t *layout_tag,
    LoadPreflightConflict *detail)
{
    if(detail)*detail=(LoadPreflightConflict){0};
    if(layout_tag)*layout_tag=0;
    if(!read || !regions || !region_count || !layout_tag || file_size>UINT32_MAX)return false;
    for(size_t i=0;i<region_count;++i)
        if(regions[i].size>UINT64_MAX-regions[i].start)return false;
    unsigned char magic[4];
    if(!span(file_size,0,sizeof(magic)) || !read(user,0,magic,sizeof(magic)))return false;
    SCE_header self={0};Elf32_Ehdr elf;bool is_self=!memcmp(magic,"SCE\0",4);
    uint64_t elf_offset=0,phdr_offset;
    if(is_self) {
        if(!span(file_size,0,sizeof(self)) || !read(user,0,&self,sizeof(self)) ||
           self.magic!=0x00454353 || self.version!=3 || self.header_type!=1 || self.elf_offset%_Alignof(Elf32_Ehdr) ||
           self.phdr_offset%_Alignof(Elf32_Phdr))return false;
        elf_offset=self.elf_offset;
    } else if(memcmp(magic,"\177ELF",4))return false;
    if(!span(file_size,elf_offset,sizeof(elf)) || !read(user,elf_offset,&elf,sizeof(elf)) ||
       memcmp(elf.e_ident,"\177ELF",4) || elf.e_ident[EI_CLASS]!=ELFCLASS32 ||
       elf.e_ident[EI_DATA]!=ELFDATA2LSB || elf.e_ident[EI_VERSION]!=EV_CURRENT ||
       elf.e_version!=EV_CURRENT || elf.e_machine!=EM_ARM || elf.e_type!=ET_SCE_EXEC ||
       !elf.e_phnum || elf.e_phnum>64 || elf.e_phentsize!=sizeof(Elf32_Phdr))return false;
    phdr_offset=is_self?self.phdr_offset:elf.e_phoff;
    if(phdr_offset%_Alignof(Elf32_Phdr))return false;
    Elf32_Phdr headers[64];segment_info descriptors[64];segment_info_t segments[64]={0};
    size_t header_bytes=elf.e_phnum*sizeof(headers[0]);
    if(!span(file_size,phdr_offset,header_bytes) || !read(user,phdr_offset,headers,header_bytes))return false;
    if(is_self && (!span(file_size,self.section_info_offset,elf.e_phnum*sizeof(descriptors[0])) ||
       !read(user,self.section_info_offset,descriptors,elf.e_phnum*sizeof(descriptors[0]))))return false;
    for(unsigned i=0;i<elf.e_phnum;++i) {
        Elf32_Phdr *h=&headers[i];
        segments[i]=(segment_info_t){.p_type=h->p_type,.p_vaddr=h->p_vaddr,.p_filesz=h->p_filesz,
            .p_memsz=h->p_memsz,.p_flags=h->p_flags,.p_align=h->p_align};
        if(h->p_type!=PT_LOAD && h->p_type!=PT_LOOS)continue;
        if(is_self) {
            segment_info *d=&descriptors[i];
            if(d->encryption!=2 || (d->compression!=1 && d->compression!=2))return false;
            if(d->compression==2) {if(!span(file_size,d->offset,d->length))return false;}
            else if(!span(file_size,self.header_len,h->p_offset) ||
                    !span(file_size,self.header_len+h->p_offset,h->p_filesz))return false;
        } else if(!span(file_size,h->p_offset,h->p_filesz))return false;
    }
    if(load_fixed_layout(segments,elf.e_phnum))return false;
    uint64_t tag=UINT64_C(14695981039346656037);
    const char domain[]="vita2hos layout preflight v1";hash_bytes(&tag,domain,sizeof(domain));
    hash_bytes(&tag,&file_size,sizeof(file_size));hash_bytes(&tag,&elf,sizeof(elf));
    hash_bytes(&tag,headers,header_bytes);
    if(is_self) {hash_bytes(&tag,&self,sizeof(self));hash_bytes(&tag,descriptors,elf.e_phnum*sizeof(descriptors[0]));}
    *layout_tag=tag?tag:1;
    for(unsigned i=0;i<elf.e_phnum;++i) {
        if(headers[i].p_type!=PT_LOAD || !headers[i].p_memsz)continue;
        uint64_t begin=headers[i].p_vaddr,end=begin+(((uint64_t)headers[i].p_memsz+4095)&~UINT64_C(4095));
        for(size_t r=0;r<region_count;++r)
            if(regions[r].size && begin<regions[r].start+regions[r].size && regions[r].start<end) {
                if(detail)*detail=(LoadPreflightConflict){(uint32_t)i,(uint32_t)r,begin,end,
                    regions[r].start,regions[r].start+regions[r].size};
                return true;
            }
    }
    return false;
}
bool load_preflight_conflict(LoadPreflightRead read,void *user,uint64_t file_size,
    const LoadPreflightRegion *regions,size_t region_count,uint64_t *layout_tag)
{
    return load_preflight_conflict_detail(read,user,file_size,regions,region_count,layout_tag,NULL);
}
