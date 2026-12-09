#pragma once
#include <windows.h>
#include <objbase.h>
#include <mutex>
#include <string>
#include <unordered_map>

namespace EqApoBroker {
// Owned by one FilterEngine. Consulted only while loading configuration,
// never from process(). Concurrent audible generations remain isolated. Only
// a module bypassed in the immediately preceding configuration can reclaim
// its retired worker, with identical plugin/user and channel layout.
// The retired worker applies the newly serialized preset before restarting.
class StreamScope {
    // `previous*` remembers the worker of the generation before `generation`.
    // Consecutive reloads alternate between the two: generation N reuses the
    // worker of N-2, whose graph the engine has freed before loading N, while
    // the worker of N-1 still feeds the crossfade. Without this every save
    // started fresh workers for every VST row.
    struct Entry {std::wstring id,signature;std::uint64_t generation=0,present=0;bool bypassed=false;
        std::wstring previousId,previousSignature;std::uint64_t previousGeneration=0;};
    std::unordered_map<std::wstring,Entry> instances;
    std::uint64_t generation=0;
    using Parked=std::unordered_map<std::wstring,std::pair<unsigned long long,std::unordered_map<std::wstring,Entry>>>;
    static Parked& parkedScopes() {static Parked parked;return parked;}
    static std::mutex& parkMutex() {static std::mutex mutex;return mutex;}
public:
    StreamScope()=default;
    StreamScope(const StreamScope&)=delete;
    StreamScope& operator=(const StreamScope&)=delete;
    // Configuration-owner operation: coexistence during crossfade needs distinct workers.
    void beginGeneration() {
        ++generation;
    }
    // Every graph of this scope is gone (the engine was re-initialized): its
    // workers are idle and the next generation may reclaim them.
    void reclaimAll() {
        for(auto& entry:instances) {entry.second.bypassed=true;entry.second.previousId.clear();}
    }
    // A stream that closes (playback paused or stopped) destroys its engine.
    // Parking keeps the worker ids for the next engine of the same device and
    // stage, so resuming hands audio to the already loaded plug-in instead of
    // playing dry while a new worker starts. Only one engine adopts them.
    static constexpr unsigned long long parkMs=60000;
    void park(const std::wstring& key) {
        if(key.empty() || instances.empty())return;
        std::lock_guard<std::mutex> lock(parkMutex());
        auto& parked=parkedScopes();
        const auto now=GetTickCount64();
        for(auto it=parked.begin();it!=parked.end();)if(now-it->second.first>parkMs)it=parked.erase(it);else ++it;
        try{parked[key]={now,instances};}catch(...){}
    }
    void adopt(const std::wstring& key) {
        if(key.empty())return;
        std::lock_guard<std::mutex> lock(parkMutex());
        auto& parked=parkedScopes();
        const auto found=parked.find(key);
        if(found==parked.end())return;
        if(GetTickCount64()-found->second.first<=parkMs && instances.empty()) {
            instances=std::move(found->second.second);
            for(auto& entry:instances) {
                entry.second.generation=entry.second.present=entry.second.previousGeneration=0;
                entry.second.bypassed=true;entry.second.previousId.clear();
            }
        }
        parked.erase(found);
    }
    void markBypassed(const std::wstring& module) {
        const auto found=instances.find(module);
        if(found!=instances.end()){
            found->second.present=generation;
            if(found->second.generation!=generation)found->second.bypassed=true;
        }
    }
    void endGeneration() {
        for(auto it=instances.begin();it!=instances.end();) {
            if(it->second.present!=generation)it=instances.erase(it);else ++it;
        }
    }
    std::wstring instanceFor(const std::wstring& module,const std::wstring& signature=L"") {
        if(module.empty())return {};
        const auto found=instances.find(module);
        if(found!=instances.end() && found->second.signature==signature
            && (found->second.generation==generation || found->second.bypassed
                || generation-found->second.generation==2)) {
            found->second.generation=generation;found->second.present=generation;
            found->second.bypassed=false;return found->second.id;
        }
        if(found!=instances.end() && found->second.generation+1==generation) {
            auto& entry=found->second;
            if(!entry.previousId.empty() && entry.previousSignature==signature && entry.previousGeneration+2==generation) {
                std::swap(entry.id,entry.previousId);std::swap(entry.signature,entry.previousSignature);
                entry.previousGeneration=entry.generation;entry.generation=generation;entry.present=generation;
                entry.bypassed=false;return entry.id;
            }
        }
        GUID value{};wchar_t text[40]{};
        if(FAILED(CoCreateGuid(&value)) || !StringFromGUID2(value,text,40))return {};
        std::wstring id(text+1,36);
        Entry next{id,signature,generation,generation,false};
        if(found!=instances.end() && found->second.generation+1==generation) {
            next.previousId=found->second.id;next.previousSignature=found->second.signature;next.previousGeneration=found->second.generation;
        }
        instances[module]=next;return id;
    }
};
}
