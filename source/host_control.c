#include <switch.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "config.h"
#include "host_control.h"
#include "gxm/cache_async.h"
#include "gxm/compiled_cache.h"
#include "uam_shader_cache.h"

#ifndef HOST_CONTROL_FLAG
#define HOST_CONTROL_FLAG VITA2HOS_ROOT_PATH "/host-control.enabled"
#endif
#ifndef HOST_CONTROL_STATUS
#define HOST_CONTROL_STATUS VITA2HOS_ROOT_PATH "/host-control.json"
#endif
#ifndef HOST_CONTROL_TEMP
#define HOST_CONTROL_TEMP VITA2HOS_ROOT_PATH "/host-control.json.tmp"
#endif
#ifndef HOST_CONTROL_PORT
#define HOST_CONTROL_PORT 28772
#endif
static Thread control_thread;
static bool running;
static int control_socket=-1;
static atomic_bool stopping;
static char stop_request[46];
static char status_request[48];
static void (*terminate_title)(void);

static bool valid_message(const void *data,size_t size,const char *expected,size_t expected_size)
{
    if(size!=expected_size)return false;
    const unsigned char *bytes=data;unsigned difference=0;
    for(size_t i=0;i<expected_size;++i)difference|=bytes[i]^(unsigned char)expected[i];
    return difference==0;
}
static bool valid_request(const void *data,size_t size)
{ return valid_message(data,size,stop_request,sizeof(stop_request)); }
static void send_cache_status(const struct sockaddr_in *sender,socklen_t length)
{
    V2hGxpCacheStats s;UamCacheStoreProgress uam,gxp;char reply[1024];int n;
    /* These diagnostics are independent lock-free snapshots. They are useful
     * even when the queue mutex is busy, and intentionally do not take it. */
    uam_cache_store_progress_get(&uam);
    gxm_compiled_cache_store_progress(&gxp);
    if(!v2h_gxp_cache_try_stats(&s))
        n=snprintf(reply,sizeof(reply),
            "{\"protocol\":1,\"kind\":\"cache\",\"busy\":true,"
            "\"uam_store\":{\"phase\":%" PRIu32 ",\"scan_entries\":%" PRIu32 ",\"owned_entries\":%" PRIu32 ",\"error\":%" PRIu32 "},"
            "\"gxp_store\":{\"phase\":%" PRIu32 ",\"scan_entries\":%" PRIu32 ",\"owned_entries\":%" PRIu32 ",\"error\":%" PRIu32 "}}\n",
            uam.phase,uam.scan_entries,uam.owned_entries,uam.error,
            gxp.phase,gxp.scan_entries,gxp.owned_entries,gxp.error);
    else n=snprintf(reply,sizeof(reply),
        "{\"protocol\":1,\"kind\":\"cache\",\"busy\":false,"
        "\"enqueued\":%" PRIu64 ",\"completed\":%" PRIu64 ",\"discarded\":%" PRIu64 ","
        "\"deduplicated\":%" PRIu64 ",\"pending_hits\":%" PRIu64 ",\"disk_reads\":%" PRIu64 ","
        "\"bytes\":%" PRIu64 ",\"peak_bytes\":%" PRIu64 ",\"jobs\":%" PRIu64 ","
        "\"start_result\":%" PRIu32 ",\"wait_result\":%" PRIu32 ",\"foreground_calls\":%" PRIu32 ",\"quiet_ns\":%" PRIu64 ","
        "\"backend_write_ns\":%" PRIu64 ",\"backend_write_max_ns\":%" PRIu64 ",\"forced_attempts\":%" PRIu64 ","
        "\"writer_cpu\":{\"sampled\":%s,\"current\":%" PRIu32 ",\"preferred\":%" PRId32 ","
        "\"affinity\":%" PRIu64 ",\"allowed\":%" PRIu64 ",\"affinity_result\":%" PRIu32 ",\"allowed_result\":%" PRIu32 ",\"set_result\":%" PRIu32 "},"
        "\"active\":%s,\"accepting\":%s,"
        "\"uam_store\":{\"phase\":%" PRIu32 ",\"scan_entries\":%" PRIu32 ",\"owned_entries\":%" PRIu32 ",\"error\":%" PRIu32 "},"
        "\"gxp_store\":{\"phase\":%" PRIu32 ",\"scan_entries\":%" PRIu32 ",\"owned_entries\":%" PRIu32 ",\"error\":%" PRIu32 "}}\n",
        s.enqueued,s.completed,s.discarded,s.deduplicated,s.pending_hits,s.disk_reads,
        s.bytes,s.peak_bytes,s.jobs,s.start_result,s.wait_result,s.foreground_calls,s.quiet_ns,
        s.backend_write_ns,s.backend_write_max_ns,s.forced_attempts,
        s.writer_cpu.sampled?"true":"false",s.writer_cpu.current,s.writer_cpu.preferred,
        s.writer_cpu.affinity,s.writer_cpu.allowed,s.writer_cpu.affinity_result,s.writer_cpu.allowed_result,s.writer_cpu.set_result,
        s.active?"true":"false",s.accepting?"true":"false",
        uam.phase,uam.scan_entries,uam.owned_entries,uam.error,
        gxp.phase,gxp.scan_entries,gxp.owned_entries,gxp.error);
    if(n>0 && (size_t)n<sizeof(reply))
        (void)sendto(control_socket,reply,(size_t)n,0,(const struct sockaddr *)sender,length);
}
static void control_main(void *unused)
{
    (void)unused;
    while(!atomic_load_explicit(&stopping,memory_order_acquire)) {
        struct pollfd pending={.fd=control_socket,.events=POLLIN};
        int result=poll(&pending,1,250);
        if(result<0) {if(errno==EINTR)continue;break;}
        if(!result)continue;
        if(!(pending.revents&POLLIN))break;
        unsigned char message[96];struct sockaddr_in sender;socklen_t length=sizeof(sender);
        ssize_t count=recvfrom(control_socket,message,sizeof(message),0,(struct sockaddr *)&sender,&length);
        if(count<0)continue;
        if(!valid_request(message,(size_t)count)) {
            if(valid_message(message,(size_t)count,status_request,sizeof(status_request)))
                send_cache_status(&sender,length);
            continue;
        }
        if(atomic_exchange_explicit(&stopping,true,memory_order_acq_rel))break;
        static const char reply[]="V2HOS-STOPPING/1\n";
        (void)sendto(control_socket,reply,sizeof(reply)-1,0,(struct sockaddr *)&sender,length);
        /* No guest callbacks, file IO or logger lock on the termination path.
         * The native AM handshake closes the whole title, retaining mappings
         * until Horizon reclaims all threads and GPU resources together. */
        terminate_title();
        break;
    }
}
int host_control_finish(void)
{
    if(!running)return 0;
    atomic_store_explicit(&stopping,true,memory_order_release);
    if(R_FAILED(threadWaitForExit(&control_thread)))return -1;
    threadClose(&control_thread);
    close(control_socket);control_socket=-1;running=false;
    (void)unlink(HOST_CONTROL_STATUS);
    return 0;
}
bool host_control_enabled(void)
{
    FILE *flag=fopen(HOST_CONTROL_FLAG,"rb");if(!flag)return false;
    fclose(flag);return true;
}
int host_control_start(void (*terminate)(void))
{
    if(running)return atomic_load_explicit(&stopping,memory_order_acquire)?-1:1;
    (void)unlink(HOST_CONTROL_STATUS);
    if(!host_control_enabled())return 0;
    if(!terminate)return -1;
    int fd=socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return -1;
    struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons(HOST_CONTROL_PORT),.sin_addr={.s_addr=htonl(INADDR_ANY)}};
    if(bind(fd,(struct sockaddr *)&address,sizeof(address))<0) {
        /* A departing process can briefly retain the preferred port. The
         * protocol publishes its actual port, so use an exclusive ephemeral
         * endpoint instead of starting a guest without stop control. */
        if(errno!=EADDRINUSE) {close(fd);return -1;}
        address.sin_port=0;
        if(bind(fd,(struct sockaddr *)&address,sizeof(address))<0) {close(fd);return -1;}
    }
    if(fcntl(fd,F_SETFL,O_NONBLOCK)<0) {close(fd);return -1;}
    socklen_t address_size=sizeof(address);
    if(getsockname(fd,(struct sockaddr *)&address,&address_size)<0) {close(fd);return -1;}
    unsigned char random[16];char nonce[33];static const char hex[]="0123456789abcdef";
    randomGet(random,sizeof(random));
    for(unsigned i=0;i<16;++i) {nonce[i*2]=hex[random[i]>>4];nonce[i*2+1]=hex[random[i]&15];}
    nonce[32]=0;
    memcpy(stop_request,"V2HOS-STOP/1 ",13);memcpy(stop_request+13,nonce,32);stop_request[45]='\n';
    memcpy(status_request,"V2HOS-STATUS/1 ",15);memcpy(status_request+15,nonce,32);status_request[47]='\n';
    control_socket=fd;terminate_title=terminate;atomic_store_explicit(&stopping,false,memory_order_release);
    /* Higher priority than the guest main, sleeping in poll: a busy guest on
     * the same core cannot starve an authenticated stop request. */
    if(R_FAILED(threadCreate(&control_thread,control_main,NULL,NULL,0x8000,0x1c,-2))) {close(fd);control_socket=-1;return -1;}
    if(R_FAILED(threadStart(&control_thread))) {threadClose(&control_thread);close(fd);control_socket=-1;return -1;}
    running=true;
    FILE *status=fopen(HOST_CONTROL_TEMP,"wb");
    bool published=false;
    if(status) {
        int written=fprintf(status,"{\"protocol\":1,\"port\":%u,\"nonce\":\"%s\"}\n",(unsigned)ntohs(address.sin_port),nonce);
        bool closed=fclose(status)==0;
        published=written>0 && closed && rename(HOST_CONTROL_TEMP,HOST_CONTROL_STATUS)==0;
    }
    if(!published) {(void)host_control_finish();(void)unlink(HOST_CONTROL_TEMP);return -1;}
    return 1;
}
