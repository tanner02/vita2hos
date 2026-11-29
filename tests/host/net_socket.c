#define _GNU_SOURCE
#ifndef TEST_THREADED_MUTEX
#define TEST_THREADED_MUTEX
#endif
#include <assert.h>
#include <stdbool.h>
#include <pthread.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>

/* Pause the first blocking poll so close/abort/restart interleavings are
 * deterministic. All transport operations still use real loopback sockets. */
static pthread_mutex_t gate_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_changed=PTHREAD_COND_INITIALIZER;
static bool gate_armed,gate_entered,gate_released;
static int test_poll(struct pollfd *fds,nfds_t count,int timeout)
{
    assert(!pthread_mutex_lock(&gate_lock));
    if(gate_armed && timeout) {
        gate_armed=false;gate_entered=true;
        assert(!pthread_cond_broadcast(&gate_changed));
        while(!gate_released)assert(!pthread_cond_wait(&gate_changed,&gate_lock));
    }
    assert(!pthread_mutex_unlock(&gate_lock));
    return poll(fds,count,timeout);
}
#define poll test_poll
#include "../../source/net_socket.c"
#undef poll

static int err(int number){return (int)(0x80410100u|(unsigned)number);}
static SceNetSockaddrIn loopback(void)
{
    SceNetSockaddrIn address={0};address.sin_len=16;address.sin_family=2;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);return address;
}
static int udp(SceNetSockaddrIn *address)
{
    int id=v2h_net_socket("host-test",2,2,0);assert(id>=0);
    *address=loopback();assert(v2h_net_bind(id,address)==0);
    assert(v2h_net_name(id,address,false)==0 && address->sin_port);
    assert(address->sin_len==16 && address->sin_family==2 && !address->sin_vport);
    return id;
}
static void arm_gate(void)
{
    assert(!pthread_mutex_lock(&gate_lock));gate_armed=true;gate_entered=false;gate_released=false;
    assert(!pthread_mutex_unlock(&gate_lock));
}
static void await_gate(void)
{
    struct timespec limit;assert(!clock_gettime(CLOCK_REALTIME,&limit));limit.tv_sec+=2;
    assert(!pthread_mutex_lock(&gate_lock));
    while(!gate_entered)assert(!pthread_cond_timedwait(&gate_changed,&gate_lock,&limit));
    assert(!pthread_mutex_unlock(&gate_lock));
}
static void release_gate(void)
{
    assert(!pthread_mutex_lock(&gate_lock));gate_released=true;
    assert(!pthread_cond_broadcast(&gate_changed));assert(!pthread_mutex_unlock(&gate_lock));
}
typedef struct Task {int id,result;bool epoll,all;char bytes[8];SceNetEpollEvent event;} Task;
static void *wait_thread(void *opaque)
{
    Task *task=opaque;
    task->result=task->epoll?v2h_net_epoll_wait(task->id,&task->event,1,-1):
        v2h_net_recv(task->id,task->bytes,sizeof(task->bytes),task->all?0x40:0,NULL);
    return NULL;
}
static pthread_t start_wait(Task *task)
{
    pthread_t thread;arm_gate();assert(!pthread_create(&thread,NULL,wait_thread,task));await_gate();return thread;
}
static void join_wait(pthread_t thread)
{
    struct timespec limit;assert(!clock_gettime(CLOCK_REALTIME,&limit));limit.tv_sec+=2;
    release_gate();assert(!pthread_timedjoin_np(thread,NULL,&limit));
}
static void udp_checks(void)
{
    SceNetSockaddrIn a,b,from;int left=udp(&a),right=udp(&b);
    char data[8]={0};
    assert(v2h_net_recv(right,data,8,0x80,NULL)==err(35));
    assert(v2h_net_send(left,"packet",6,0,&b)==6);
    memset(&from,0xa5,sizeof(from));
    assert(v2h_net_recv(right,data,3,2,&from)==3 && !memcmp(data,"pac",3));
    assert(from.sin_port==a.sin_port && !from.sin_vport);
    assert(v2h_net_recv(right,data,8,0,&from)==6 && !memcmp(data,"packet",6));
    assert(v2h_net_recv(right,data,8,0x80,NULL)==err(35));
    assert(v2h_net_send(left,NULL,1,0,&b)==err(14));
    assert(v2h_net_send(left,data,1,0x400,&b)==err(45));
    assert(v2h_net_recv(right,NULL,1,0,NULL)==err(14));
    assert(v2h_net_send(left,NULL,0,0,&b)==0);
    assert(v2h_net_recv(right,NULL,0,0,&from)==0);
    int setting=1;assert(!v2h_net_set_option(right,0xffff,0x1100,&setting,4));
    setting=0;unsigned size=4;assert(!v2h_net_get_option(right,0xffff,0x1100,&setting,&size) && setting==1 && size==4);
    assert(v2h_net_recv(right,data,8,0,NULL)==err(35));
    setting=0;assert(!v2h_net_set_option(right,0xffff,0x1100,&setting,4));
    Task task={.id=right};pthread_t thread=start_wait(&task);
    assert(!v2h_net_abort(right,0));join_wait(thread);assert(task.result==err(87));
    assert(v2h_net_send(left,"live",4,0,&b)==4);
    assert(v2h_net_recv(right,data,8,0,NULL)==4 && !memcmp(data,"live",4));
    task=(Task){.id=right};thread=start_wait(&task);
    assert(!v2h_net_close(right));
    SceNetSockaddrIn replacement;int reused=udp(&replacement);assert(reused==right);
    assert(v2h_net_send(left,"new",3,0,&replacement)==3);
    join_wait(thread);assert(task.result==err(9));
    assert(v2h_net_recv(reused,data,8,0,NULL)==3 && !memcmp(data,"new",3));
    assert(!v2h_net_close(reused));assert(v2h_net_close(reused)==err(9));assert(!v2h_net_close(left));
}
static void epoll_checks(void)
{
    SceNetSockaddrIn a,b;int left=udp(&a),right=udp(&b);
    int ep=v2h_net_epoll_create("ready",0);assert(ep>=0);
    SceNetEpollEvent event={.events=1,.data.u64=UINT64_C(0xfedcba9876543210)};
    assert(v2h_net_epoll_control(ep,1,right,&event)==0);
    assert(v2h_net_epoll_control(ep,1,right,&event)==err(17));
    assert(v2h_net_epoll_control(ep,2,left,&event)==err(2));
    SceNetEpollEvent output;memset(&output,0xa5,sizeof(output));
    assert(v2h_net_epoll_wait(ep,&output,1,0)==0);
    uint64_t before=now_us();assert(!v2h_net_epoll_wait(ep,&output,1,30000));
    assert(now_us()-before>=25000 && now_us()-before<500000);
    Task task={.id=ep,.epoll=true};pthread_t thread=start_wait(&task);
    event.data.u64=UINT64_C(0x12345678aabbccdd);
    assert(!v2h_net_epoll_control(ep,2,right,&event));
    assert(v2h_net_send(left,"ready",5,0,&b)==5);
    join_wait(thread);assert(task.result==1 && task.event.events==1 && task.event.data.u64==event.data.u64);
    assert(!task.event.reserved);
    for(unsigned i=0;i<4;++i)assert(!task.event.system.system[i]);
    /* Readiness is level triggered until the packet is consumed. */
    assert(v2h_net_epoll_wait(ep,&output,1,0)==1);
    char data[8];assert(v2h_net_recv(right,data,8,0,NULL)==5);
    assert(v2h_net_epoll_wait(ep,&output,1,0)==0);
    task=(Task){.id=ep,.epoll=true};thread=start_wait(&task);
    assert(!v2h_net_epoll_abort(ep,0));join_wait(thread);assert(task.result==err(87));
    assert(!v2h_net_close(right));int reused=udp(&b);assert(reused==right);
    assert(v2h_net_send(left,"stale",5,0,&b)==5);
    assert(v2h_net_epoll_wait(ep,&output,1,0)==0);
    assert(v2h_net_epoll_control(ep,3,reused,NULL)==err(2));
    assert(!v2h_net_epoll_control(ep,1,reused,&event));
    assert(!v2h_net_epoll_control(ep,3,reused,NULL));
    task=(Task){.id=ep,.epoll=true};thread=start_wait(&task);
    assert(!v2h_net_epoll_close(ep));join_wait(thread);assert(task.result==err(9));
    assert(!v2h_net_close(left));assert(!v2h_net_close(reused));
}
static void stream_and_lifecycle_checks(void)
{
    int listener=v2h_net_socket("listen",2,1,0);assert(listener>=0);
    SceNetSockaddrIn address=loopback();assert(!v2h_net_bind(listener,&address));
    assert(!v2h_net_name(listener,&address,false));assert(!v2h_net_listen(listener,2));
    int client=v2h_net_socket("client",2,1,0);assert(client>=0);
    assert(!v2h_net_connect(client,&address));
    SceNetSockaddrIn peer;memset(&peer,0xa5,sizeof(peer));
    int server=v2h_net_accept(listener,&peer);assert(server>=0 && peer.sin_port && peer.sin_family==2);
    assert(v2h_net_send(client,"abc",3,0,NULL)==3);
    Task task={.id=server,.all=true};pthread_t thread=start_wait(&task);
    assert(!v2h_net_abort(server,0));join_wait(thread);
    assert(task.result==3 && !memcmp(task.bytes,"abc",3));
    assert(!v2h_net_shutdown(client,1));char data[8];memset(&peer,0xa5,sizeof(peer));
    assert(v2h_net_recv(server,data,8,0,&peer)==0 && peer.sin_port && !peer.sin_vport);
    assert(!v2h_net_close(client));assert(!v2h_net_close(server));assert(!v2h_net_close(listener));
    /* A native host/control descriptor survives guest termination. */
    int native=socket(AF_INET,SOCK_DGRAM,0);assert(native>=0);
    SceNetSockaddrIn bound;int id=udp(&bound);task=(Task){.id=id};thread=start_wait(&task);
    uint64_t old_generation=generation;
    v2h_net_stop();assert(!v2h_net_start());
    int late=socket(AF_INET,SOCK_DGRAM,0);assert(late>=0);
    assert(adopt_socket(late,2,old_generation)==err(200));
    join_wait(thread);assert(task.result==err(9));
    struct sockaddr_in native_address={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    assert(!bind(native,(struct sockaddr *)&native_address,sizeof(native_address)));
    assert(!close(native));
}
static void descriptor_limit_checks(void)
{
    for(int i=0;i<1024;++i)assert(v2h_net_epoll_create("limit",0)==i);
    assert(v2h_net_epoll_create("overflow",0)==err(24));
    assert(v2h_net_close(0)==err(9)); /* Wrong object kind does not remove it. */
    SceNetEpollEvent event;
    assert(!v2h_net_epoll_wait(0,&event,1,0));
    v2h_net_stop();assert(!v2h_net_start());
    assert(v2h_net_epoll_create("restart",0)==0);
    assert(!v2h_net_epoll_close(0));
}
int main(void)
{
    assert(v2h_net_socket("before",2,2,0)==err(200));
    assert(!v2h_net_start());assert(v2h_net_start()==err(16));
    udp_checks();epoll_checks();stream_and_lifecycle_checks();descriptor_limit_checks();v2h_net_stop();
    assert(v2h_net_close(0)==err(200));
    puts("Guest socket loopback, epoll, cancellation, restart and host ownership checks passed.");
    return 0;
}
