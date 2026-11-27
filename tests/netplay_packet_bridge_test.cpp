// SPDX-License-Identifier: MIT
// Real loopback ICE, production launcher process/pipe owner, normal Python
// consumer and two actual HLE runtimes. No lobby or relay server is created.
#include "build_config.h"
#include "recomp_netplay_host.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include "netplay_packet_bridge.hpp"

namespace {
struct Node {
    RNetHostIce* ice=rnet_host_ice_create();
    const char* id;
    int slot;
    ~Node(){rnet_host_ice_destroy(&ice);}
};
struct Message {int from,to,type,flag;std::string text;};
std::mutex signal_lock;
std::vector<Message> signals;
int signal_to(const char* to,int type,int flag,const char* text,void* context) {
    auto* node=static_cast<Node*>(context);
    const int target=!std::strcmp(to,"fixture-host")?0:!std::strcmp(to,"fixture-guest")?1:-1;
    if(target<0)return -1;
    std::lock_guard lock(signal_lock);
    if(signals.size()>=128)return -1;
    signals.push_back({node->slot,target,type,flag,text?text:""});return 0;
}
int report(const char*,void*) {return 0;}
void connect(Node& host,Node& guest) {
    Node* nodes[2]={&host,&guest};
    for(;;) {
        for(int i=0;i<2;++i) {
            RNetHostIcePeer peer{nodes[1-i]->id,1-i};
            RNetHostIceView view{};view.active=1;view.is_host=i==0;view.local_slot=i;
            view.peers=&peer;view.peer_count=1;view.stun_host="";view.bind_address="127.0.0.1";
            view.send_signal=signal_to;view.send_json=report;view.ctx=nodes[i];
            rnet_host_ice_update(nodes[i]->ice,&view);
        }
        std::vector<Message> pending;
        {std::lock_guard lock(signal_lock);pending.swap(signals);}
        for(const auto& message:pending)
            rnet_host_ice_push_signal(nodes[message.to]->ice,nodes[message.from]->id,message.from,
                                      message.type,message.flag,message.text.c_str());
        bool ready=true;
        for(auto* node:nodes) {
            RNetHostIceStatus status{};rnet_host_ice_status(node->ice,&status);
            ready=ready && status.completed==1;
            for(int i=0;i<status.peer_count;++i)if(status.peer[i].state==RNET_ICE_STATE_FAILED)
                throw std::runtime_error("Real local ICE negotiation failed.");
        }
        if(ready)return;
        Sleep(1);
    }
}
void status(const std::filesystem::path& root,const char* phase,int a=-1,int b=-1) {
    auto pending=root/"status.json.tmp";
    std::ofstream(pending)<<"{\"phase\":\""<<phase<<"\",\"exit_codes\":["<<a<<','<<b<<"]}\n";
    MoveFileExW(pending.c_str(),(root/"status.json").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
}
int main(int argc,char** argv) {
    if(argc!=7)return 2; // disc, BIOS folder, private test root, ports, normal|failure|mismatch
    const std::filesystem::path root=std::filesystem::u8path(argv[3]);
    try {
        std::filesystem::create_directories(root);
        Node host{rnet_host_ice_create(),"fixture-host",0},guest{rnet_host_ice_create(),"fixture-guest",1};
        if(!host.ice || !guest.ice)throw std::runtime_error("Real ICE is unavailable.");
        connect(host,guest);
        std::unique_ptr<RNetIceAgent,decltype(&rnet_host_ice_destroy_agent)> host_agent(
            rnet_host_ice_take_completed(host.ice,guest.id),rnet_host_ice_destroy_agent);
        std::unique_ptr<RNetIceAgent,decltype(&rnet_host_ice_destroy_agent)> guest_agent(
            rnet_host_ice_take_completed(guest.ice,host.id),rnet_host_ice_destroy_agent);
        if(!host_agent || !guest_agent)throw std::runtime_error("Completed real agents were not retained.");
        std::array<RNetIceAgent*,4> connected[2]{};
        std::unique_ptr<echoes::netplay::PacketBridge> bridges[2];
        std::vector<std::string> values[2];
        for(int i=0;i<2;++i) {
            RecompLauncherCNetplayLaunch match{};match.enabled=1;match.local_slot=i;match.player_count=2;
            match.slot_port_valid=1;match.slot_port[0]=0;match.slot_port[1]=1;match.session_id=0x45434833;
            match.rollback=1;match.input_delay=2;match.transport_host=match.transport_ice_hub=1;
            if(i==0)connected[0][1]=host_agent.release();else connected[1][0]=guest_agent.release();
            bridges[i]=std::make_unique<echoes::netplay::PacketBridge>(match,connected[i]);
            const auto pipe=bridges[i]->create_pipe();
            values[i]={python_path,runner_script,"play","--work-root",work_root,"--profile",
                (root/(i==0?"peer0":"peer1")).u8string(),"--disc",argv[1],"--bios",argv[2],
                "--port",argv[4+i],"--background","--interpolation-fps","30","--netplay",
                std::to_string(match.session_id),std::to_string(i),"2","01","0.0.0.0:0","",
                "--netplay-mode","local","--netplay-pipe",pipe[0],pipe[1],pipe[2]};
            if(i==1 && !std::strcmp(argv[6],"mismatch"))values[i].push_back("--netplay-blank-card-a");
            std::vector<const char*> arguments;
            for(const auto& value:values[i])arguments.push_back(value.c_str());
            bridges[i]->start(arguments);
        }
        status(root,"children-started");
        bool active[2]={true,true};int codes[2]={-1,-1};
        while(active[0] || active[1]) {
            if(std::filesystem::exists(root/"disconnect")) {
                for(int i=0;i<2;++i)codes[i]=bridges[i]->disconnect();
                active[0]=active[1]=false;break;
            }
            for(int i=0;i<2;++i)if(active[i] && !bridges[i]->step()) {
                active[i]=false;codes[i]=bridges[i]->exit_code();
            }
            Sleep(2);
        }
        status(root,"finished",codes[0],codes[1]);
        const bool failure=!std::strcmp(argv[6],"failure") || !std::strcmp(argv[6],"mismatch");
        return failure?(codes[0]!=0 && codes[1]!=0?0:1):(codes[0]==0 && codes[1]==0?0:1);
    } catch(const std::exception& error) {
        std::fprintf(stderr,"Process handoff check: %s\n",error.what());status(root,"failed");return 1;
    }
}
