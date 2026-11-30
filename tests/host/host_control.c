#define _GNU_SOURCE
#define TEST_THREAD_RUNTIME
#define TEST_THREAD_RUNTIME_PTHREAD
#include <switch.h>
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "gxm/cache_async.h"
#include "gxm/compiled_cache.h"
#include "uam_shader_cache.h"
static atomic_bool cache_busy;
bool v2h_gxp_cache_try_stats(V2hGxpCacheStats *out)
{
    if(atomic_load(&cache_busy))return false;
    *out=(V2hGxpCacheStats){.enqueued=UINT64_MAX,.completed=UINT64_MAX,.discarded=UINT64_MAX,
        .deduplicated=UINT64_MAX,.pending_hits=UINT64_MAX,.disk_reads=UINT64_MAX,
        .bytes=UINT64_MAX,.peak_bytes=UINT64_MAX,.jobs=UINT64_MAX,
        .start_result=UINT32_MAX,.wait_result=UINT32_MAX,.foreground_calls=UINT32_MAX,
        .quiet_ns=UINT64_MAX,.backend_write_ns=UINT64_MAX,.backend_write_max_ns=UINT64_MAX,
        .forced_attempts=UINT64_MAX,
        .writer_cpu={.sampled=false,.current=UINT32_MAX,.preferred=INT32_MIN,
            .affinity=UINT64_MAX,.allowed=UINT64_MAX,
            .affinity_result=UINT32_MAX,.allowed_result=UINT32_MAX,.set_result=UINT32_MAX},
        .active=false,.accepting=false};return true;
}
void uam_cache_store_progress_get(UamCacheStoreProgress *out)
{ *out=(UamCacheStoreProgress){.phase=12,.scan_entries=UINT32_MAX,.owned_entries=UINT32_MAX,.error=UINT32_MAX}; }
void gxm_compiled_cache_store_progress(UamCacheStoreProgress *out)
{ *out=(UamCacheStoreProgress){.phase=12,.scan_entries=UINT32_MAX,.owned_entries=UINT32_MAX,.error=UINT32_MAX}; }
static char flag_path[512],status_path[512],temp_path[512];
static unsigned test_port;
#define HOST_CONTROL_FLAG flag_path
#define HOST_CONTROL_STATUS status_path
#define HOST_CONTROL_TEMP temp_path
#define HOST_CONTROL_PORT test_port
Result threadWaitForExit(Thread *);
void randomGet(void *,size_t);
#include "../../source/host_control.c"
static unsigned random_generation,created,closed;
static bool fail_create,fail_start,fail_join;
static atomic_uint terminated;
void randomGet(void *out,size_t size)
{
    ++random_generation;unsigned char *bytes=out;
    for(size_t i=0;i<size;++i)bytes[i]=(unsigned char)(random_generation+i);
}
static void *launch_thread(void *argument)
{
    Thread *thread=argument;thread->entry(thread->argument);return NULL;
}
Result threadCreate(Thread *thread,void (*entry)(void *),void *argument,void *stack,size_t size,int priority,int core)
{
    assert(!stack && size>=0x8000 && priority==0x1c && core==-2);
    if(fail_create)return 1;
    *thread=(Thread){.entry=entry,.argument=argument};++created;return 0;
}
Result threadStart(Thread *thread)
{
    if(fail_start)return 1;
    assert(!pthread_create(&thread->native,NULL,launch_thread,thread));thread->started=true;return 0;
}
Result threadWaitForExit(Thread *thread)
{
    if(fail_join)return 1;
    assert(thread->started && !thread->joined && !pthread_join(thread->native,NULL));thread->joined=true;return 0;
}
Result threadClose(Thread *thread)
{
    assert(!thread->started || thread->joined);++closed;return 0;
}
static void terminate_mock(void) {atomic_fetch_add(&terminated,1);}
static void touch_flag(void) {FILE *file=fopen(flag_path,"wb");assert(file && !fclose(file));}
static void read_ready(char request[46],unsigned *port)
{
    FILE *file=fopen(status_path,"rb");assert(file);char json[256],nonce[33];
    assert(fgets(json,sizeof(json),file) && !fclose(file));
    assert(sscanf(json,"{\"protocol\":1,\"port\":%u,\"nonce\":\"%32[0123456789abcdef]",port,nonce)==2);
    assert(strlen(nonce)==32 && *port && *port<=65535);
    memcpy(request,"V2HOS-STOP/1 ",13);memcpy(request+13,nonce,32);request[45]='\n';
}
static void send_packet(int socket_fd,unsigned port,const void *data,size_t size)
{
    struct sockaddr_in peer={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr={.s_addr=htonl(INADDR_LOOPBACK)}};
    assert(sendto(socket_fd,data,size,0,(struct sockaddr *)&peer,sizeof(peer))==(ssize_t)size);
}
static void no_reply(int fd)
{
    struct pollfd pending={.fd=fd,.events=POLLIN};assert(!poll(&pending,1,100));
}
static void get_reply(int fd)
{
    struct pollfd pending={.fd=fd,.events=POLLIN};assert(poll(&pending,1,2000)==1);
    char bytes[64];ssize_t count=recv(fd,bytes,sizeof(bytes),0);
    static const char expected[]="V2HOS-STOPPING/1\n";
    assert(count==(ssize_t)sizeof(expected)-1 && !memcmp(bytes,expected,sizeof(expected)-1));
}
static void get_cache_reply(int fd,bool busy)
{
    struct pollfd pending={.fd=fd,.events=POLLIN};assert(poll(&pending,1,2000)==1);
    char bytes[1025];ssize_t n=recv(fd,bytes,sizeof(bytes)-1,0);assert(n>0);bytes[n]=0;
    /* Largest supported counters and diagnostics fit the 1024-byte reply. */
    assert((size_t)n<1024 && n>=2 && bytes[n-2]=='}' && bytes[n-1]=='\n');
    assert(strstr(bytes,"\"kind\":\"cache\"") && strstr(bytes,busy?"\"busy\":true":"\"busy\":false"));
    assert(strstr(bytes,"\"uam_store\":{\"phase\":12,\"scan_entries\":4294967295,\"owned_entries\":4294967295,\"error\":4294967295}"));
    assert(strstr(bytes,"\"gxp_store\":{\"phase\":12,\"scan_entries\":4294967295,\"owned_entries\":4294967295,\"error\":4294967295}"));
    if(!busy)assert(strstr(bytes,"\"enqueued\":18446744073709551615") &&
        strstr(bytes,"\"quiet_ns\":18446744073709551615") &&
        strstr(bytes,"\"foreground_calls\":4294967295") &&
        strstr(bytes,"\"backend_write_ns\":18446744073709551615") &&
        strstr(bytes,"\"backend_write_max_ns\":18446744073709551615") &&
        strstr(bytes,"\"forced_attempts\":18446744073709551615") &&
        strstr(bytes,"\"writer_cpu\":{\"sampled\":false,\"current\":4294967295,\"preferred\":-2147483648,\"affinity\":18446744073709551615,\"allowed\":18446744073709551615,\"affinity_result\":4294967295,\"allowed_result\":4294967295,\"set_result\":4294967295}"));
}
int main(void)
{
    char directory[]="/tmp/codex-host-control-XXXXXX";assert(mkdtemp(directory));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/flag",directory)>0);
    assert(snprintf(status_path,sizeof(status_path),"%s/status",directory)>0);
    assert(snprintf(temp_path,sizeof(temp_path),"%s/temp",directory)>0);
    assert(!host_control_enabled() && !host_control_start(terminate_mock) && !created && access(status_path,F_OK));
    touch_flag();assert(host_control_enabled() && host_control_start(NULL)<0 && !created);
    fail_create=true;assert(host_control_start(terminate_mock)<0 && !running);fail_create=false;
    fail_start=true;assert(host_control_start(terminate_mock)<0 && created==closed);fail_start=false;
    int client=socket(AF_INET,SOCK_DGRAM,0);assert(client>=0);
    struct sockaddr_in occupied={.sin_family=AF_INET,.sin_port=0,.sin_addr={.s_addr=htonl(INADDR_LOOPBACK)}};
    assert(!bind(client,(struct sockaddr *)&occupied,sizeof(occupied)));socklen_t length=sizeof(occupied);
    assert(!getsockname(client,(struct sockaddr *)&occupied,&length));test_port=ntohs(occupied.sin_port);
    assert(host_control_start(terminate_mock)==1 && running);
    char fallback[46];unsigned fallback_port;read_ready(fallback,&fallback_port);
    assert(fallback_port!=test_port);
    send_packet(client,fallback_port,fallback,sizeof(fallback));get_reply(client);
    assert(!host_control_finish() && atomic_load(&terminated)==1 && access(status_path,F_OK));
    atomic_store(&terminated,0);test_port=0;
    assert(host_control_start(terminate_mock)==1 && host_control_start(terminate_mock)==1);
    char command[46],old[46];unsigned port;read_ready(command,&port);memcpy(old,command,sizeof(old));
    assert(valid_request(command,sizeof(command)) && !valid_request(command,45) && !valid_request(command,47));
    for(unsigned i=0;i<46;++i) {command[i]^=1;assert(!valid_request(command,sizeof(command)));command[i]^=1;}
    char bad[97];memset(bad,'x',sizeof(bad));send_packet(client,port,bad,sizeof(bad));
    send_packet(client,port,command,45);command[20]^=1;send_packet(client,port,command,46);command[20]^=1;
    no_reply(client);assert(!atomic_load(&terminated));
    char query[48];memcpy(query,"V2HOS-STATUS/1 ",15);memcpy(query+15,command+13,33);
    query[18]^=1;send_packet(client,port,query,sizeof(query));no_reply(client);query[18]^=1;
    send_packet(client,port,query,sizeof(query));get_cache_reply(client,false);
    atomic_store(&cache_busy,true);send_packet(client,port,query,sizeof(query));get_cache_reply(client,true);
    assert(!atomic_load(&terminated));
    send_packet(client,port,command,sizeof(command));get_reply(client);
    assert(!host_control_finish() && atomic_load(&terminated)==1 && access(status_path,F_OK));
    assert(host_control_start(terminate_mock)==1);read_ready(command,&port);assert(memcmp(command,old,46));
    send_packet(client,port,old,46);no_reply(client);assert(atomic_load(&terminated)==1);
    send_packet(client,port,command,46);get_reply(client);
    fail_join=true;int retained=control_socket;unsigned before=closed;
    assert(host_control_finish()<0 && running && closed==before && fcntl(retained,F_GETFD)>=0);
    assert(host_control_start(terminate_mock)<0);fail_join=false;
    assert(!host_control_finish() && atomic_load(&terminated)==2 && created==closed);
    assert(!unlink(flag_path) && !host_control_start(terminate_mock));
    touch_flag();assert(!mkdir(temp_path,0700));assert(host_control_start(terminate_mock)<0 && !running && created==closed);
    assert(!rmdir(temp_path) && !unlink(flag_path));close(client);assert(!rmdir(directory));
    puts("Host control: real UDP, occupied-port fallback, token changes/replay rejection, malformed requests, independent worker, opt-in, setup failures and retained failed-join resources passed.");
}
