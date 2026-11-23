/* SPDX-License-Identifier: MIT */
#include "netplay.h"

GcnNetplayView gcn_netplay_title_view(const GcnNetplay* net,GcnNetplayReadWord read,
                                     void* context,uint32_t game,uint32_t fullscreen) {
    /* G2ME01 rev 0, CMFGame::DrawWorld. The arena flyover uses the full
     * frame with 44 dark lines above and below its 640x360 picture. */
    GcnNetplayView full={0,0,1,1,0};
    const uint32_t manager=read(context,game+0x14u);
    if(!manager || read(context,manager+0x14F8u)!=net->count)return full;
    if((fullscreen&255u) || read(context,game+0x24u)!=1u) {
        const uint32_t state=read(context,0x80418eb8u);
        const uint32_t mode=state ? read(context,state+0x19cu) : 0;
        const uint32_t type=mode ? read(context,mode) : 0;
        if((type==0x803b5c40u || type==0x803b5dccu) &&
           read(context,mode+8u)==0x3c888889u)
            full.trim_lines=44;
        return full;
    }
    const unsigned port=net->ports[net->local_slot];
    if(net->count==2) {
        const unsigned other=net->ports[1-net->local_slot];
        return (GcnNetplayView){0,port>other,1,2,0};
    }
    return (GcnNetplayView){port&1u,port>>1,2,2,0};
}
