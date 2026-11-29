#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include "net_errno.h"

/* Independent numeric BSD/Vita oracle: do not copy SDK enum identifiers into
 * expected values, since Linux/newlib errno numbers differ from these. */
static const struct {int native,expected;} cases[]={
    {0,0},{EPERM,1},{ENOENT,2},{EINTR,4},{EIO,5},{EBADF,9},
    {EDEADLK,11},{ENOMEM,12},{EACCES,13},{EFAULT,14},{EEXIST,17},
    {EINVAL,22},{EMFILE,24},{EPIPE,32},{EDOM,33},{ERANGE,34},
    {EAGAIN,35},{EINPROGRESS,36},{EALREADY,37},{ENOTSOCK,38},
    {EDESTADDRREQ,39},{EMSGSIZE,40},{EPROTOTYPE,41},{ENOPROTOOPT,42},
    {EPROTONOSUPPORT,43},{EOPNOTSUPP,45},{EAFNOSUPPORT,47},
    {EADDRINUSE,48},{EADDRNOTAVAIL,49},{ENETDOWN,50},{ENETUNREACH,51},
    {ENETRESET,52},{ECONNABORTED,53},{ECONNRESET,54},{ENOBUFS,55},
    {EISCONN,56},{ENOTCONN,57},{ETIMEDOUT,60},{ECONNREFUSED,61},
    {ELOOP,62},{ENAMETOOLONG,63},{EHOSTUNREACH,65},{ENOTEMPTY,66},
    {ENOLCK,77},{ENOSYS,78},{EIDRM,82},{ENOMSG,83},{EOVERFLOW,84},
    {EILSEQ,85},{ECANCELED,87},{EBADMSG,88},{-1,204},{INT_MAX,204},
#ifdef EWOULDBLOCK
    {EWOULDBLOCK,35},
#endif
#ifdef ENOTSUP
    {ENOTSUP,ENOTSUP==EOPNOTSUPP?45:86},
#endif
#ifdef ESHUTDOWN
    {ESHUTDOWN,58},
#endif
#ifdef EHOSTDOWN
    {EHOSTDOWN,64},
#endif
};

int main(void)
{
    int original=errno;
    for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);++i) {
        errno=EDOM;
        assert(v2h_net_errno_from_native(cases[i].native)==cases[i].expected);
        assert(errno==EDOM);
    }
    errno=original;
    puts("Native errno to positive Vita network errno checks passed.");
    return 0;
}
