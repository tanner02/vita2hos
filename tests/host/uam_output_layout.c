#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "uam_output_layout.h"
int main(void)
{
    V2hUamOutputLayout plan,guard;
    assert(v2h_uam_output_layout(256,128,1,0,&plan));
    assert(plan.control_size==256 && plan.code_size==256 && plan.data_offset==512 && plan.total_size==512);
    assert(v2h_uam_output_layout(256,128,128,0,&plan) && plan.total_size==512);
    assert(v2h_uam_output_layout(256,128,129,1,&plan));
    assert(plan.code_size==768 && plan.data_offset==768 && plan.total_size==1024);
    assert(v2h_uam_output_layout(256,0,256,257,&plan));
    assert(plan.code_size==768 && plan.data_offset==512 && plan.total_size==1024);
    assert(v2h_uam_output_layout(0xfffffe00U,128,1,0,&plan) && plan.total_size==0xffffff00U);
    memset(&plan,0xa5,sizeof(plan));guard=plan;
    const uint32_t bad[][4]={{0,0,1,0},{257,128,1,0},{256,127,1,0},{256,0,0,0},
        {256,128,UINT32_MAX,0},{256,0,1,UINT32_MAX},{0xffffff00U,0,1,0}};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);++i) {
        assert(!v2h_uam_output_layout(bad[i][0],bad[i][1],bad[i][2],bad[i][3],&plan));
        assert(!memcmp(&plan,&guard,sizeof(plan)));
    }
    assert(!v2h_uam_output_layout(256,0,1,0,NULL));
    puts("Bounded DKSH layout: alignment, graphics/compute spans and 32-bit overflow PASS");
    return 0;
}
