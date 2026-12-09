#include "stdafx.h"
#include "FilterEngine.h"
#include "outproc/OutProcControlEndpoint.h"
#include "outproc/OutProcVSTConfig.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>
#include <avrt.h>
#include <mmsystem.h>

// Several capture streams of one microphone (a call app next to a recorder)
// run the same VST line. The first owns the module's controls and its native
// panel; the panel publishes complete checkpoints but commits them to the
// configuration only when it closes or hides. A stream without the controls
// must play what the panel set, not the older saved state: both a stream that
// is already running (it receives the changed parameters) and one that starts
// afterwards (it loads the checkpoint).
// Here the checkpoint is published into the owner's real control mapping, as
// the panel's worker does. The fixture's #7 is its gain.
// Usage: <fixture.vst3> <work directory> <report.json>
namespace {
struct Stream {
    std::unique_ptr<FilterEngine> engine;double sum=0;unsigned count=0;
    double level(){const double value=count?sum/count:0;sum=0;count=0;return value;}
};
bool publishCheckpoint(const std::wstring& hostId,const std::wstring& sid,const std::wstring& path,std::uint64_t sequence) {
    using namespace EqApoControl;
    const auto user=canonicalSid(sid);
    for(const auto* space:{L"Global\\",L"Local\\"}) {
        const auto prefix=std::wstring(space)+L"EqApoControl_"+hostId+L"_"+user;
        HANDLE current=OpenFileMappingW(FILE_MAP_READ,FALSE,(prefix+L"_Current").c_str());if(!current)continue;
        const auto* index=static_cast<const ControlIndex*>(MapViewOfFile(current,FILE_MAP_READ,0,0,sizeof(ControlIndex)));
        const auto generation=index?index->generation.load():0;
        if(index)UnmapViewOfFile(index);CloseHandle(current);if(!generation)return false;
        HANDLE handle=OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,(prefix+L"_"+std::to_wstring(generation)+L"_View").c_str());if(!handle)return false;
        auto* view=static_cast<NativeViewChannel*>(MapViewOfFile(handle,FILE_MAP_ALL_ACCESS,0,0,sizeof(NativeViewChannel)));
        if(view){wcscpy_s(view->snapshotPath,path.c_str());view->snapshotError.store(0);view->snapshotSequence.store(sequence,std::memory_order_release);UnmapViewOfFile(view);}
        CloseHandle(handle);return view!=nullptr;
    }
    return false;
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=4)return 2;
    const std::wstring plugin=argv[1],config=std::wstring(argv[2])+L"\\panel-follow-config.txt",checkpoint=std::wstring(argv[2])+L"\\panel-follow-state.opvs";
    const auto sid=EqApoControl::currentUserSid();
    const auto hostId=L"panel-follow-"+std::to_wstring(GetCurrentProcessId());
    {std::wofstream f(config);f<<L"VSTPlugin: Library \""<<plugin<<L"\" HostId "<<hostId<<L" GuiUserSID "<<sid<<L" #7 0.25\n";if(!f.good())return 3;}
    auto writeCheckpoint=[&](double gain){OutProcVSTConfig state;state.libraryPath=plugin;state.paramMap[L"#7"]=float(gain);return OutProcWriteVSTConfig(checkpoint,state);};
    auto open=[&](){
        auto engine=std::make_unique<FilterEngine>();
        GUID device{};wchar_t text[40]{};CoCreateGuid(&device);StringFromGUID2(device,text,40);
        engine->setDeviceInfo(true,false,L"Panel follow",L"Smoke",text,L"Smoke Panel follow");
        engine->initialize(48000,2,2,2,3,480,config,true);return engine;
    };
    timeBeginPeriod(1);DWORD task=0;HANDLE priority=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
    double input[480],left[480],right[480];double* in[]={input,input};double* out[]={left,right};
    for(auto& s:input)s=.1;
    std::vector<Stream> streams;bool finite=true;
    auto run=[&](unsigned blocks){
        auto deadline=std::chrono::steady_clock::now();
        for(unsigned block=0;block<blocks;++block) {
            for(auto& stream:streams) {
                stream.engine->process(out,in,480);
                for(unsigned f=0;f<480;++f){finite&=std::isfinite(left[f]);if(block>=blocks-20){stream.sum+=left[f];++stream.count;}}
            }
            deadline+=std::chrono::milliseconds(10);std::this_thread::sleep_until(deadline);
        }
    };
    auto matches=[](double level,double gain){return std::abs(level/(.1*gain)-1)<.02;};
    std::ofstream report(argv[3]);bool passed=true;
    auto expect=[&](const char* what,double level,double gain){
        const bool ok=matches(level,gain);passed&=ok;
        std::cout<<what<<" level "<<level<<" expected "<<.1*gain<<(ok?"":" WRONG")<<"\n";
        report<<"{\"check\":\""<<what<<"\",\"level\":"<<level<<",\"expected\":"<<.1*gain<<",\"ok\":"<<(ok?"true":"false")<<"},";
    };
    report<<"{\"checks\":[";
    // The owner (recorder) and a second stream (call app) on the saved 0.25.
    streams.push_back({open()});streams.push_back({open()});
    run(400);
    expect("owner saved state",streams[0].level(),.25);
    expect("second stream saved state",streams[1].level(),.25);
    // The panel sets 0.5 and publishes its checkpoint; nothing is saved yet.
    if(!writeCheckpoint(.5) || !publishCheckpoint(hostId,sid,checkpoint,1)){std::cout<<"FAIL publish checkpoint\n";return 1;}
    run(150);streams[0].level();
    expect("running second stream follows panel",streams[1].level(),.5);
    // A stream that opens now starts from the panel's state.
    streams.push_back({open()});run(400);
    for(auto& stream:streams)stream.level();
    run(50);streams[0].level();streams[1].level();
    expect("new stream starts from panel state",streams[2].level(),.5);
    // Back to 0.25 in the panel.
    if(!writeCheckpoint(.25) || !publishCheckpoint(hostId,sid,checkpoint,2)){std::cout<<"FAIL publish checkpoint\n";return 1;}
    run(150);streams[0].level();
    expect("second stream follows next edit",streams[1].level(),.25);
    expect("new stream follows next edit",streams[2].level(),.25);
    if(priority)AvRevertMmThreadCharacteristics(priority);timeEndPeriod(1);
    streams.clear();passed&=finite;
    report<<"{}],\"status\":\""<<(passed?"PASS":"FAIL_PANEL_FOLLOW")<<"\",\"limits\":\"Private FilterEngines with the owned fixture; the checkpoint is written into the real control mapping instead of by an open native panel; no installed audiodg\"}\n";
    DeleteFileW(config.c_str());DeleteFileW(checkpoint.c_str());
    std::cout<<(passed?"PASS":"FAIL")<<" streams without the controls follow the open panel's published state (running and newly opened)\n";
    return passed?0:1;
}
