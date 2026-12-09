#include "stdafx.h"
#include "FilterEngine.h"
#include "outproc/OutProcControlEndpoint.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <thread>
#include <avrt.h>
#include <mmsystem.h>
#include <tlhelp32.h>

// Playback paused long enough for the stream to close: Windows destroys the
// APO and its FilterEngine, and creates new ones when playback resumes. The
// new engine of the same device and stage must reclaim the plug-in worker the
// old one left idle, so the first resumed blocks are already processed instead
// of dry while a new worker loads the plug-in.
// Usage: <fixture.vst3> <work directory> <report.json> [pause seconds]
static std::set<DWORD> hostProcesses() {
    std::set<DWORD> ids;HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot==INVALID_HANDLE_VALUE)return ids;
    PROCESSENTRY32W entry{sizeof(entry)};
    for(BOOL ok=Process32FirstW(snapshot,&entry);ok;ok=Process32NextW(snapshot,&entry))
        if(_wcsicmp(entry.szExeFile,L"EqApoOutProcHost.exe")==0)ids.insert(entry.th32ProcessID);
    CloseHandle(snapshot);return ids;
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=4 && argc!=5)return 2;
    const unsigned pauseSeconds=argc==5?unsigned(_wtoi(argv[4])):15;
    const std::wstring plugin=argv[1],config=std::wstring(argv[2])+L"\\stream-resume-config.txt";
    const auto sid=EqApoControl::currentUserSid();
    const auto hostId=L"stream-resume-"+std::to_wstring(GetCurrentProcessId());
    // A device GUID of this run only, so no other engine shares the parking key.
    GUID value{};wchar_t device[40]{};CoCreateGuid(&value);StringFromGUID2(value,device,40);
    {std::wofstream f(config);f<<L"VSTPlugin: Library \""<<plugin<<L"\" HostId "<<hostId<<L" GuiUserSID "<<sid<<L" #7 0.25\n";if(!f.good())return 3;}
    timeBeginPeriod(1);DWORD task=0;HANDLE priority=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
    double input[480],left[480],right[480];double* in[]={input,input};double* out[]={left,right};
    for(auto& s:input)s=.1;
    bool finite=true;
    // Plays `blocks` 10 ms blocks; returns the index of the first block whose
    // level is the processed one (0.025), or blocks when none is.
    auto play=[&](FilterEngine& engine,unsigned blocks,unsigned& dryBlocks) {
        unsigned firstWet=blocks;dryBlocks=0;auto deadline=std::chrono::steady_clock::now();
        for(unsigned block=0;block<blocks;++block) {
            engine.process(out,in,480);double sum=0;
            for(unsigned f=0;f<480;++f){finite&=std::isfinite(left[f])&&std::isfinite(right[f]);sum+=left[f];}
            const double level=sum/480;
            if(std::abs(level-.025)<.0025){if(firstWet==blocks)firstWet=block;}
            else if(std::abs(level-.1)<.01)++dryBlocks;
            deadline+=std::chrono::milliseconds(10);std::this_thread::sleep_until(deadline);
        }
        return firstWet;
    };
    unsigned firstDry=0,firstWet=0,resumedDry=0,resumedWet=0;
    std::set<DWORD> before,during,after;
    {
        auto engine=std::make_unique<FilterEngine>();
        engine->setDeviceInfo(false,true,L"Stream resume",L"Smoke",device,L"Smoke Stream resume");
        before=hostProcesses();
        engine->initialize(48000,2,2,2,3,480,config,true);
        firstWet=play(*engine,400,firstDry);
        during=hostProcesses();
    }
    // The stream is closed: no engine exists during the pause.
    Sleep(pauseSeconds*1000);
    {
        auto engine=std::make_unique<FilterEngine>();
        engine->setDeviceInfo(false,true,L"Stream resume",L"Smoke",device,L"Smoke Stream resume");
        engine->initialize(48000,2,2,2,3,480,config,true);
        resumedWet=play(*engine,200,resumedDry);
        after=hostProcesses();
    }
    if(priority)AvRevertMmThreadCharacteristics(priority);timeEndPeriod(1);
    unsigned started=0;for(DWORD id:after)started+=!during.count(id);
    // A handed-off worker needs its warm-up (plug-in latency plus two blocks),
    // a 10 ms fade and some scheduling slack; a new worker loading the plug-in
    // takes about 20 blocks.
    const bool passed=finite && firstWet<400 && resumedWet<=8 && resumedDry<=6 && started==0;
    std::ofstream report(argv[3]);
    report<<"{\"status\":\""<<(passed?"PASS":"FAIL_STREAM_RESUME")<<"\",\"pause_seconds\":"<<pauseSeconds
        <<",\"first_start_wet_block\":"<<firstWet<<",\"first_start_dry_blocks\":"<<firstDry
        <<",\"resumed_wet_block\":"<<resumedWet<<",\"resumed_dry_blocks\":"<<resumedDry<<",\"workers_started_on_resume\":"<<started
        <<",\"limits\":\"FilterEngine destroyed and recreated in one process like audiodg; no installed audiodg\"}\n";
    DeleteFileW(config.c_str());
    std::cout<<(passed?"PASS":"FAIL")<<" stream resume after "<<pauseSeconds<<" s: first start wet at block "<<firstWet<<" ("<<firstDry<<" dry), resumed wet at block "
        <<resumedWet<<" ("<<resumedDry<<" dry), new workers on resume="<<started<<"\n";
    return passed?0:1;
}
