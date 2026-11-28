// SPDX-License-Identifier: MIT
#pragma once
#if defined(_WIN32) && ECHOES_NETPLAY && ECHOES_PACKET_PIPE
#include "recomp_net/host_ice.h"
#include "recomp_net/packet_pipe.h"
#include "recomp_net/config.h"
#include <memory>
#include <cstdlib>
#include <utility>

namespace echoes::netplay {
struct Handle {
    HANDLE value{};
    ~Handle(){reset();}
    Handle()=default;
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    void reset(HANDLE next=nullptr){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);value=next;}
};
struct Agent {
    RNetIceAgent* value{};
    RNetHostIceAgentInfo initial{};
    ~Agent(){if(value)rnet_host_ice_destroy_agent(value);}
};
class PacketBridge {
    RecompLauncherCNetplayLaunch match_{};
    std::array<Agent,4> agents_{};
    std::unique_ptr<RNetPacketPipe,decltype(&rnet_packet_pipe_close)> pipe_{nullptr,rnet_packet_pipe_close};
    Handle child_read_,child_write_,process_;
    rnet_u32 magic_{};
    unsigned path_{1};

    static std::wstring wide(const char* text) {
        const int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,nullptr,0);
        if(size<=0)throw std::runtime_error("A game launch argument is not valid UTF-8.");
        std::wstring value(static_cast<size_t>(size),L'\0');
        if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,value.data(),size))
            throw std::runtime_error("A game launch argument could not be converted.");
        value.pop_back();return value;
    }
    static std::wstring quoted(const std::wstring& value) {
        std::wstring out=L"\"";size_t slashes=0;
        for(wchar_t ch:value) {
            if(ch==L'\\'){++slashes;continue;}
            out.append(ch==L'"'?slashes*2+1:slashes,L'\\');slashes=0;out.push_back(ch);
        }
        out.append(slashes*2,L'\\');out.push_back(L'"');return out;
    }
    int source(const rnet_u8* bytes,size_t size) const {
        for(int slot=0;slot<match_.player_count;++slot)
            if(rnet_packet_source_valid(bytes,size,magic_,match_.session_id,slot,match_.player_count))return slot;
        return -1;
    }
    void send(Agent& agent,const rnet_u8* bytes,size_t size) {
        if(rnet_host_ice_agent_send(agent.value,bytes,size)!=static_cast<int>(size))
            throw std::runtime_error("The established game connection could not send a packet.");
    }
public:
    // Optional already-completed agents use the same owner/routing path as
    // the lobby handoff. Ownership transfers even if validation rejects them.
    explicit PacketBridge(const RecompLauncherCNetplayLaunch& match,
                          std::array<RNetIceAgent*,4> completed={}):match_(match) {
        for(size_t slot=0;slot<completed.size();++slot)agents_[slot].value=completed[slot];
        if(!match.transport_ice_hub || !match.transport_host || match.is_spectator || match.host_spectates ||
           match.player_count<2 || match.player_count>4 || match.local_slot<0 ||
           match.local_slot>=match.player_count || !match.slot_port_valid || !rnet_packet_pipe_available())
            throw std::runtime_error("This build cannot launch the selected ICE seat configuration.");
        unsigned ports=0;
        for(int slot=0;slot<match.player_count;++slot) {
            const int port=match.slot_port[slot];
            if(port<0 || port>=4 || (ports&(1u<<port)))throw std::runtime_error("The game controller seats are invalid.");
            ports|=1u<<port;
        }
        if(std::any_of(completed.begin(),completed.end(),[](auto* agent){return agent!=nullptr;})) {
            for(int slot=0;slot<4;++slot) {
                const bool required=slot<match.player_count && (match.local_slot==0?slot!=0:slot==0);
                if(bool(agents_[slot].value)!=required)
                    throw std::runtime_error("The completed connection set does not match the game seats.");
            }
        } else if(match.local_slot==0) {
            RNetLobbyIceSeat seats[4]{};std::array<Agent,4> taken{};
            const int count=rnet_lobby_ice_take_hub(seats,4);
            for(int i=0;i<count && i<4;++i)taken[i].value=seats[i].agent;
            if(count!=match.player_count-1)
                throw std::runtime_error("The connected player list does not match the game seats.");
            for(int i=0;i<count;++i) {
                int target=-1;
                for(int slot=1;slot<match.player_count;++slot)
                    if(match.slot_port[slot]==seats[i].lobby_slot)target=slot;
                if(target<1 || agents_[target].value)
                    throw std::runtime_error("A connected player has an invalid game seat.");
                agents_[target].value=std::exchange(taken[i].value,nullptr);
            }
        } else {
            agents_[0].value=rnet_lobby_ice_take_guest_agent();
            if(!agents_[0].value)throw std::runtime_error("The established host connection is unavailable.");
        }
        path_=match.player_count>2?2u:1u;
        for(auto& agent:agents_)if(agent.value) {
            if(!rnet_host_ice_agent_info(agent.value,&agent.initial) || agent.initial.state!=RNET_ICE_STATE_COMPLETED)
                throw std::runtime_error("The established game connection is no longer ready.");
            if(!std::strcmp(agent.initial.path,"relay"))path_=3;
            else if(std::strcmp(agent.initial.path,"host") && std::strcmp(agent.initial.path,"srflx") &&
                    std::strcmp(agent.initial.path,"prflx"))
                throw std::runtime_error("The selected game connection path is unavailable.");
        }
        RNetConfig config;rnet_config_init_defaults(&config);magic_=config.protocol_magic;
    }
    ~PacketBridge() {
        pipe_.reset();
        if(process_.value)WaitForSingleObject(process_.value,INFINITE);
    }
    bool matches(const RecompLauncherCNetplayLaunch& match) const {
        return match.session_id==match_.session_id && match.local_slot==match_.local_slot &&
            match.player_count==match_.player_count && match.rollback==match_.rollback &&
            std::equal(match.slot_port,match.slot_port+match.player_count,match_.slot_port);
    }
    std::array<std::string,3> create_pipe() {
        Handle parent_read,parent_write;
        SECURITY_ATTRIBUTES security{sizeof(security),nullptr,TRUE};
        if(!CreatePipe(&parent_read.value,&child_write_.value,&security,64*1024) ||
           !CreatePipe(&child_read_.value,&parent_write.value,&security,64*1024) ||
           !SetHandleInformation(parent_read.value,HANDLE_FLAG_INHERIT,0) ||
           !SetHandleInformation(parent_write.value,HANDLE_FLAG_INHERIT,0))
            throw std::runtime_error("The private game packet pipe could not be created.");
        auto* pipe=rnet_packet_pipe_open(reinterpret_cast<uintptr_t>(parent_read.value),
                                         reinterpret_cast<uintptr_t>(parent_write.value),static_cast<rnet_u8>(path_));
        if(!pipe)throw std::runtime_error("The private game packet transport could not start.");
        parent_read.value=parent_write.value=nullptr;pipe_.reset(pipe);
        return {std::to_string(reinterpret_cast<uintptr_t>(child_read_.value)),
                std::to_string(reinterpret_cast<uintptr_t>(child_write_.value)),std::to_string(path_)};
    }
    void pump() {
        rnet_u8 bytes[RNET_PACKET_PIPE_MAX];
        for(unsigned k=0;k<RNET_PACKET_PIPE_CAPACITY;++k) {
            const int size=rnet_packet_pipe_recv(pipe_.get(),bytes,sizeof(bytes));
            if(size<0)throw std::runtime_error("The private game packet transport disconnected or exceeded its queue.");
            if(!size)break;
            if(source(bytes,size)!=match_.local_slot)
                throw std::runtime_error("The game emitted a packet for a different player seat.");
            for(auto& agent:agents_)if(agent.value)send(agent,bytes,size);
        }
        for(int slot=0;slot<match_.player_count;++slot)if(agents_[slot].value) {
            auto& agent=agents_[slot];RNetHostIceAgentInfo info{};
            if(rnet_host_ice_agent_pump(agent.value)<0 || !rnet_host_ice_agent_info(agent.value,&info) ||
               info.state!=RNET_ICE_STATE_COMPLETED || info.received_drops!=agent.initial.received_drops)
                throw std::runtime_error("The established game connection failed or lost queued packets.");
            for(unsigned k=0;k<RNET_PACKET_PIPE_CAPACITY;++k) {
                const int size=rnet_host_ice_agent_recv(agent.value,bytes,sizeof(bytes));
                if(size<0)throw std::runtime_error("The established game connection could not receive a packet.");
                if(!size)break;
                const int sender=source(bytes,size);
                // Old waiting-room probes and unrelated/stale datagrams are
                // not gameplay. Decode/session/checksum validation comes first.
                if(sender<0)continue;
                if((match_.local_slot==0 && sender!=slot) || sender==match_.local_slot)
                    throw std::runtime_error("A game packet does not match its connected player seat.");
                if(match_.local_slot==0)
                    for(int other=1;other<match_.player_count;++other)
                        if(other!=slot)send(agents_[other],bytes,size);
                if(rnet_packet_pipe_send(pipe_.get(),bytes,size)!=size)
                    throw std::runtime_error("The private game packet queue could not accept a packet.");
            }
        }
    }
    void start(const std::vector<const char*>& arguments) {
        if(process_.value || !pipe_)throw std::runtime_error("The game packet process is not ready to start.");
        std::wstring command;
        for(const char* arg:arguments)if(arg) {if(!command.empty())command+=L' ';command+=quoted(wide(arg));}
        const auto executable=wide(arguments.front());
        SIZE_T size=0;InitializeProcThreadAttributeList(nullptr,1,0,&size);
        auto* attributes=static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(std::malloc(size));
        if(!attributes)throw std::runtime_error("The private game process could not allocate launch data.");
        if(!InitializeProcThreadAttributeList(attributes,1,0,&size)) {
            std::free(attributes);throw std::runtime_error("The private game process could not initialize launch data.");
        }
        HANDLE inherited[2]={child_read_.value,child_write_.value};
        STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);startup.lpAttributeList=attributes;
        PROCESS_INFORMATION process{};
        const bool ready=UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                    inherited,sizeof(inherited),nullptr,nullptr)!=0;
        const bool started=ready && CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,
            CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&startup.StartupInfo,&process);
        DeleteProcThreadAttributeList(attributes);std::free(attributes);
        child_read_.reset();child_write_.reset();
        if(!started)throw std::runtime_error("The private game process could not start.");
        process_.reset(process.hProcess);CloseHandle(process.hThread);
    }
    int exit_code() const {
        DWORD code=STILL_ACTIVE;
        if(!process_.value || !GetExitCodeProcess(process_.value,&code) || code==STILL_ACTIVE)
            throw std::runtime_error("The game exit status is unavailable.");
        return static_cast<int>(code);
    }
    int disconnect() {
        pipe_.reset();
        if(!process_.value)return 0;
        WaitForSingleObject(process_.value,INFINITE);return exit_code();
    }
    bool step() {
        const DWORD state=WaitForSingleObject(process_.value,0);
        if(state==WAIT_OBJECT_0)return false;
        if(state!=WAIT_TIMEOUT)throw std::runtime_error("The private game process handle is unavailable.");
        try {
            pump();
        } catch(...) {
            const bool eof=rnet_packet_pipe_error(pipe_.get())==RNET_PIPE_IO;
            pipe_.reset(); // explicit transport failure asks the runtime to stop
            WaitForSingleObject(process_.value,INFINITE);
            DWORD code=1;
            if(eof && GetExitCodeProcess(process_.value,&code) && code==0)return false;
            throw;
        }
        return true;
    }
    int run(const std::vector<const char*>& arguments) {
        start(arguments);
        while(step()) {rnet_lobby_pump();SDL_Delay(2);}
        return exit_code();
    }
};
inline std::unique_ptr<PacketBridge> prepared_bridge;
inline RecompLauncherCNetplayCallbacks original_callbacks{};
inline int prepare_launch(void* context,RecompLauncherCNetplayLaunch* out) {
    if(!original_callbacks.fill_launch(context,out))return 0;
    try {
        if(out->enabled && out->transport_ice_hub) {
            // fill_launch runs before recomp-ui clears launch_pending. Take
            // completed agents here, while preserving the shared UI ABI.
            if(!prepared_bridge || !prepared_bridge->matches(*out))prepared_bridge=std::make_unique<PacketBridge>(*out);
        } else prepared_bridge.reset();
        return 1;
    } catch(const std::exception& error) {
        prepared_bridge.reset();recomp_netplay_host_set_runtime_error(error.what());
        if(original_callbacks.clear_launch_pending)original_callbacks.clear_launch_pending(context);
        return 0;
    }
}
} // namespace echoes::netplay
#endif
