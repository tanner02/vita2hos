#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define API(prefix) \
bool prefix##_load(const char *,const char *,uint32_t,const char *,uint32_t,void **,uint32_t *); \
void prefix##_store(const char *,const char *,uint32_t,const char *,const void *,uint32_t)
API(baseline);API(buffered);
static void compare(const char *left,const char *right)
{
    FILE *a=fopen(left,"rb"),*b=fopen(right,"rb");assert(a && b);
    unsigned char x[4096],y[4096];
    for(;;){size_t n=fread(x,1,sizeof(x),a);assert(fread(y,1,sizeof(y),b)==n && !memcmp(x,y,n));if(!n)break;}
    assert(!ferror(a) && !ferror(b) && fgetc(b)==EOF);assert(!fclose(a) && !fclose(b));
}
int main(void)
{
    char root[]="/tmp/vita2hos-cache-compat-XXXXXX";assert(mkdtemp(root));
    char a[768],b[768];assert(snprintf(a,sizeof(a),"%s/baseline",root)>0);assert(snprintf(b,sizeof(b),"%s/buffered",root)>0);
    size_t lengths[]={0,16716,70000},sizes[]={32,5888,131072};
    for(unsigned i=0;i<3;++i) {
        char *source=malloc(lengths[i]+1);unsigned char *binary=malloc(sizes[i]);assert(source && binary);
        memset(source,'a'+i,lengths[i]);source[lengths[i]]=0;memset(binary,0x38,sizes[i]);
        uint32_t header[]={0x48534b44,24,24,(uint32_t)sizes[i]-24,0,0};memcpy(binary,header,sizeof(header));
        baseline_store(a,"unchanged-compiler",4,source,binary,(uint32_t)sizes[i]);
        buffered_store(b,"unchanged-compiler",4,source,binary,(uint32_t)sizes[i]);
        void *output=NULL;uint32_t size=0;
        assert(baseline_load(b,"unchanged-compiler",4,source,UINT32_MAX,&output,&size));
        assert(size==sizes[i] && !memcmp(output,binary,size));free(output);
        assert(buffered_load(a,"unchanged-compiler",4,source,UINT32_MAX,&output,&size));
        assert(size==sizes[i] && !memcmp(output,binary,size));free(output);
        assert(!buffered_load(b,"wrong-compiler",4,source,UINT32_MAX,&output,&size) && !output && !size);
        free(binary);free(source);
    }
    DIR *dir=opendir(a);assert(dir);struct dirent *entry;unsigned count=0;
    while((entry=readdir(dir))) {
        if(entry->d_name[0]=='.')continue;
        char left[1200],right[1200];assert(snprintf(left,sizeof(left),"%s/%s",a,entry->d_name)>0);
        assert(snprintf(right,sizeof(right),"%s/%s",b,entry->d_name)>0);compare(left,right);
        assert(!unlink(left) && !unlink(right));++count;
    }
    assert(!closedir(dir) && count==3 && !rmdir(a) && !rmdir(b) && !rmdir(root));
    puts("Cache streams: baseline/buffered files byte-identical; cross-reader and revision checks passed.");
}
