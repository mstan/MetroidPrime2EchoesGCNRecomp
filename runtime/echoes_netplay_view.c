/* SPDX-License-Identifier: MIT */
#include "netplay.h"

GcnNetplayView gcn_netplay_title_view(const GcnNetplay* net,GcnNetplayReadWord read,
                                     void* context,uint32_t game,uint32_t fullscreen) {
    /* G2ME01 rev 0, CMFGame::DrawGui. DrawWorld and DrawGui use the same
     * player viewport layout. Pause, cinematics and results own the full frame. */
    const GcnNetplayView full={0,0,1,1};
    if((fullscreen&255u) || read(context,game+0x24u)!=1u)return full;
    const uint32_t manager=read(context,game+0x14u);
    if(!manager || read(context,manager+0x14F8u)!=net->count)return full;
    const unsigned port=net->ports[net->local_slot];
    if(net->count==2) {
        const unsigned other=net->ports[1-net->local_slot];
        return (GcnNetplayView){0,port>other,1,2};
    }
    return (GcnNetplayView){port&1u,port>>1,2,2};
}
