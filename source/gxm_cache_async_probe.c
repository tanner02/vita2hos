#include <switch.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "config.h"
#include "gxm/cache_async.h"
#include "gxm/cache_async_probe.h"
#include "gxm/compiled_cache.h"
#include "gxm/shader_identity.h"
#include "uam_dksh.h"
#include "uam_shader_cache.h"
#include "cache_file_layout.h"
#include "vita_sha1.h"
#define FLAG VITA2HOS_ROOT_PATH "/gxp-async-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/gxp-async-probe-v1.txt"
#define DIRECTORY VITA2HOS_ROOT_PATH "/gxp-cache"
static bool uam_mode;
static const char *probe_report,*probe_directory,*probe_revision,*probe_name;
enum {PAIRS=6,BATCH=4,SOURCE=16716,BINARY=5888,FILES=1+PAIRS*BATCH*2};
static char identities[BATCH][SOURCE+1],caller[SOURCE+1];
static unsigned char payload[BINARY],expected[BINARY];
static char paths[FILES][256];
static unsigned owned,readbacks;

static bool report(bool fresh,const char *format,...)
{
    FILE *file=fopen(probe_report,fresh?"wb":"ab");if(!file)return false;
    va_list args;va_start(args,format);int n=vfprintf(file,format,args);va_end(args);
    return fclose(file)==0 && n>0;
}
static uint64_t elapsed(uint64_t start)
{return armTicksToNs(armGetSystemTick()-start)/1000;}
static void store(bool pending,const char *source,const void *data,uint32_t size)
{
    if(uam_mode) {
        if(pending)v2h_uam_cache_store(probe_directory,probe_revision,0,source,data,size);
        else uam_cache_store(probe_directory,probe_revision,0,source,data,size);
    } else {
        if(pending)v2h_gxp_cache_store(probe_revision,0,source,data,size);
        else gxm_compiled_cache_store(probe_revision,0,source,data,size);
    }
}
static bool load(bool pending,const char *source,void **data,uint32_t *size)
{
    if(uam_mode)return pending?v2h_uam_cache_load(probe_directory,probe_revision,0,source,UINT32_MAX,data,size):
        uam_cache_load(probe_directory,probe_revision,0,source,UINT32_MAX,data,size);
    return pending?v2h_gxp_cache_load(probe_revision,0,source,data,size):
        gxm_compiled_cache_load(probe_revision,0,source,data,size);
}
/* Structurally valid cache payload only. Never used as GPU executable code. */
static void binary(unsigned char *p,unsigned seed)
{
    memset(p,0,BINARY);memcpy(p,"DKSH",4);p[4]=24;p[8]=32;
    for(unsigned i=0;i<4;++i)p[12+i]=(unsigned char)((BINARY-32)>>(8*i));
    for(unsigned i=16;i<BINARY;++i)p[i]=(unsigned char)(i*131U+seed);
}
static bool prepare(uint64_t epoch,unsigned pair,unsigned mode,unsigned item)
{
    if(owned>=FILES)return false;
    char *key=identities[item];
    int n=snprintf(key,SOURCE+1,"v2h-%s:%016" PRIx64 ":%u:%u:%u:",probe_name,epoch,pair,mode,item);
    if(n<0 || n>=SOURCE)return false;
    for(unsigned i=(unsigned)n;i<SOURCE;++i)key[i]=(char)('a'+(i*13U+item)%26);
    key[SOURCE]=0;
    unsigned char hash[20];VitaSha1 sha;vita_sha1_init(&sha);vita_sha1_update(&sha,key,SOURCE);vita_sha1_finish(&sha,hash);
    char hex[41];for(unsigned i=0;i<20;++i)snprintf(hex+i*2,3,"%02x",hash[i]);
    char filename[54],shard_directory[256];
    n=snprintf(filename,sizeof(filename),"00000000-%s.vsc",hex);
    if(n!=53 || !v2h_cache_shard_path(probe_directory,filename,shard_directory,
        sizeof(shard_directory),paths[owned],sizeof(paths[owned])))return false;
    errno=0;if(access(paths[owned],F_OK)==0 || errno!=ENOENT){paths[owned][0]=0;return false;}
    if(!report(false,"KEY %u %s\n",owned,paths[owned])){paths[owned][0]=0;return false;}
    ++owned;return true;
}
static bool check(unsigned item,unsigned seed,bool pending)
{
    void *data=NULL;uint32_t size=0;binary(expected,seed);
    bool okay=load(pending,identities[item],&data,&size);
    okay=okay && size==BINARY && !memcmp(data,expected,BINARY);free(data);return okay;
}
static bool batch(uint64_t epoch,unsigned pair,unsigned mode,uint64_t *producer_us,
                  uint64_t *complete_us,uint64_t *pending_hits)
{
    unsigned first=owned;
    for(unsigned i=0;i<BATCH;++i)if(!prepare(epoch,pair,mode,i))return false;
    V2hGxpCacheStats before,after;v2h_gxp_cache_stats(&before);
    uint64_t start=armGetSystemTick();
    for(unsigned i=0;i<BATCH;++i) {
        unsigned seed=pair*32+mode*8+i+17;binary(payload,seed);memcpy(caller,identities[i],SOURCE+1);
        store(mode!=0,caller,payload,BINARY);
        memset(caller,0xcc,SOURCE);memset(payload,0xcc,BINARY);
    }
    *producer_us=elapsed(start);
    if(mode) {
        v2h_gxp_cache_stats(&after);
        if(!report(false,"ACTIVE pair=%u jobs=%" PRIu64 " active=%u tick=%016" PRIx64 "\n",
                   pair,after.jobs,(unsigned)after.active,armGetSystemTick()))return false;
        /* A real renderer can consume a pending entry while persistence is
         * active. This check and the status report are included in async
         * completion wall time, after producer timing has ended. */
        if(!check(BATCH-1,pair*32+mode*8+BATCH-1+17,true))return false;
        uint64_t deadline=armGetSystemTick();
        for(;;) {
            v2h_gxp_cache_stats(&after);if(!after.jobs)break;
            if(elapsed(deadline)>60000000)return false;
            svcSleepThread(1000000);
        }
        if(after.enqueued-before.enqueued!=BATCH || after.completed-before.completed!=BATCH ||
           after.discarded!=before.discarded || after.bytes || after.active)return false;
    } else v2h_gxp_cache_stats(&after);
    *complete_us=elapsed(start);*pending_hits=after.pending_hits-before.pending_hits;
    for(unsigned i=0;i<BATCH;++i) {
        if(!check(i,pair*32+mode*8+i+17,false))return false;
        ++readbacks;
        if(unlink(paths[first+i]))return false;
        paths[first+i][0]=0;
    }
    return true;
}
static int cache_async_probe(bool uam)
{
    FILE *flag=fopen(uam?VITA2HOS_ROOT_PATH "/uam-async-probe.enabled":FLAG,"rb");if(!flag)return 0;
    if(fclose(flag))return -1;
    uam_mode=uam;probe_report=uam?VITA2HOS_ROOT_PATH "/uam-async-probe-v1.txt":REPORT;
    probe_directory=uam?VITA2HOS_ROOT_PATH "/shader-cache":DIRECTORY;
    probe_revision=uam?UAM_CACHE_REVISION:gxm_translation_cache_revision;
    probe_name=uam?"uam-async-probe-v1":"gxp-async-probe-v1";
    if(!report(true,"%s pairs=%u batch=%u source=%u binary=%u\n",probe_name,PAIRS,BATCH,SOURCE,BINARY))return -1;
    owned=0;readbacks=0;memset(paths,0,sizeof(paths));
    bool okay=false,worker=false;
    if(access(VITA2HOS_ROOT_PATH "/uam-pending.enabled",F_OK)==0)goto done;
    if(v2h_gxp_cache_start()!=0) {
        V2hGxpCacheStats failed;v2h_gxp_cache_stats(&failed);
        (void)report(false,"START_FAIL result=%08" PRIx32 "\n",failed.start_result);
        goto done;
    }
    worker=true;uint64_t epoch=armGetSystemTick();
    if(!report(false,"EPOCH %016" PRIx64 "\n",epoch) || !prepare(epoch,99,0,0))goto done;
    /* Warm the original writer's directory budget outside the timed pairs. */
    binary(payload,7);store(false,identities[0],payload,BINARY);
    if(!check(0,7,false) || unlink(paths[0]))goto done;
    paths[0][0]=0;++readbacks;
    if(!report(false,"WARM readbacks=1\n"))goto done;
    for(unsigned pair=0;pair<PAIRS;++pair) {
        uint64_t producer[2]={0},complete[2]={0},hits[2]={0};
        for(unsigned turn=0;turn<2;++turn) {
            unsigned mode=(pair+turn)&1;
            if(!batch(epoch,pair,mode,&producer[mode],&complete[mode],&hits[mode]))goto done;
        }
        if(!report(false,"PAIR %u sync_us=%" PRIu64 " enqueue_us=%" PRIu64 " async_complete_us=%" PRIu64 " pending_hits=%" PRIu64 " disk_readbacks=%u\n",
                   pair,producer[0],producer[1],complete[1],hits[1],BATCH*2))goto done;
    }
    okay=readbacks==FILES;
done:
    if(worker && v2h_gxp_cache_finish()!=0)return -2;
    /* Never delete an unvalidated file, including on failure. All successful
     * pair files were checked and removed before the next pair began. */
    if(!okay){(void)report(false,"FAIL readbacks=%u owned=%u\n",readbacks,owned);return -1;}
    return report(false,"PASS complete pairs=%u disk_readbacks=%u pending_checks=%u cleanup=1\n",PAIRS,readbacks,PAIRS)?1:-1;
}
int gxp_cache_async_probe(void){return cache_async_probe(false);}
int uam_cache_async_probe(void){return cache_async_probe(true);}
