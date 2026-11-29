#ifndef V2H_NETCHECK_DIALOG_H
#define V2H_NETCHECK_DIALOG_H
#include <stdint.h>
#include <stddef.h>
/* Guest ABI: pointer fields stay 32-bit even in host tests. */
typedef struct {
    uint32_t infobar,bg_color,dimmer_color;
    uint8_t reserved[60];
    uint32_t magic;
} V2hCommonDialogParam;
typedef struct {
    uint32_t sdk_version;
    V2hCommonDialogParam common;
    int32_t mode;
    uint8_t communication_id[12];
    uint32_t ps3_param,group_name,timeout_us;
    int8_t default_age;
    uint8_t padding[3];
    int32_t age_count;
    uint32_t ages;
    uint8_t reserved[104];
} V2hNetCheckDialogParam;
typedef struct {
    int32_t result,psn_mode_succeeded;
    uint8_t reserved[124];
} V2hNetCheckDialogResult;
_Static_assert(sizeof(V2hCommonDialogParam)==76,"common dialog ABI");
_Static_assert(sizeof(V2hNetCheckDialogParam)==224,"netcheck parameter ABI");
_Static_assert(offsetof(V2hNetCheckDialogParam,mode)==80,"netcheck mode ABI");
_Static_assert(offsetof(V2hNetCheckDialogParam,age_count)==112,"netcheck age ABI");
_Static_assert(sizeof(V2hNetCheckDialogResult)==132,"netcheck result ABI");
int v2h_netcheck_init(const V2hNetCheckDialogParam *param);
int v2h_netcheck_status(void);
int v2h_netcheck_result(V2hNetCheckDialogResult *result);
int v2h_netcheck_abort(void);
int v2h_netcheck_term(void);
void v2h_netcheck_update(void);
/* Call after guest threads stop. */
void v2h_netcheck_finish(void);
#endif
