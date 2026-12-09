#include "stdafx.h"
#include "FilterEngine.h"
#include "outproc/OutProcControlEndpoint.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <thread>
#include <avrt.h>
#include <mmsystem.h>
#include <tlhelp32.h>

// Repeated configuration saves while audio runs, as when a user keeps editing
// the chain in the Configuration Editor. Each save changes the VST module's
// preset (#7 gain 0.25 <-> 0.5). Every save must be heard with its own gain,
// and the saves must not pile up plug-in workers: a VST row alternates between
// two workers instead of starting a new one per save.
// Usage: <fixture.vst3> <work directory> <report.json>
static unsigned hostProcesses() {
    unsigned count=0;HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot==INVALID_HANDLE_VALUE)return 0;
    PROCESSENTRY32W entry{sizeof(entry)};
    for(BOOL ok=Process32FirstW(snapshot,&entry);ok;ok=Process32NextW(snapshot,&entry))
        if(_wcsicmp(entry.szExeFile,L"EqApoOutProcHost.exe")==0)++count;
    CloseHandle(snapshot);return count;
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=4)return 2;
    const std::wstring plugin=argv[1],config=std::wstring(argv[2])+L"\\reload-churn-config.txt";
    const auto sid=EqApoControl::currentUserSid();
    const auto hostId=L"reload-churn-"+std::to_wstring(GetCurrentProcessId());
    auto write=[&](double gain){std::wofstream f(config);f<<L"VSTPlugin: Library \""<<plugin<<L"\" HostId "<<hostId<<L" GuiUserSID "<<sid<<L" #7 "<<gain<<L"\n";return f.good();};
    const unsigned baseline=hostProcesses();
    if(!write(.25))return 3;
    FilterEngine engine;engine.initialize(48000,2,2,2,3,480,config,true);
    timeBeginPeriod(1);DWORD task=0;HANDLE priority=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
    double input[480],left[480],right[480];double* in[]={input,input};double* out[]={left,right};
    for(auto& s:input)s=.1;
    constexpr unsigned saves=16;
    bool finite=true;unsigned wrongPhases=0,peak=0;std::ofstream report(argv[3]);
    report<<"{\"phases\":[";
    // Phase 0 loads the first graph (4 s for the first worker); each later
    // phase is one save followed by 1.5 s of audio.
    for(unsigned phase=0;phase<=saves;++phase) {
        const double gain=phase%2?.5:.25;
        if(phase){if(!write(gain))return 3;engine.loadConfig(config);}
        const unsigned blocks=phase?150:400;double sum=0;unsigned count=0;
        auto deadline=std::chrono::steady_clock::now();
        for(unsigned block=0;block<blocks;++block) {
            engine.process(out,in,480);
            for(unsigned f=0;f<480;++f){finite&=std::isfinite(left[f])&&std::isfinite(right[f]);if(block>=blocks-20){sum+=left[f];++count;}}
            if(block%10==0)peak=(std::max)(peak,hostProcesses());
            deadline+=std::chrono::milliseconds(10);std::this_thread::sleep_until(deadline);
        }
        const double level=sum/count;const bool ok=std::abs(level/(.1*gain)-1)<.02;wrongPhases+=!ok;
        report<<(phase?",":"")<<"{\"gain\":"<<gain<<",\"level\":"<<level<<",\"ok\":"<<(ok?"true":"false")<<"}";
        std::cout<<"phase "<<phase<<" gain "<<gain<<" level "<<level<<(ok?"":" WRONG")<<"\n";
    }
    if(priority)AvRevertMmThreadCharacteristics(priority);timeEndPeriod(1);
    // Broker + the row's two alternating workers, plus one starting up.
    const unsigned extra=peak>baseline?peak-baseline:0;
    const bool passed=finite && !wrongPhases && extra<=4;
    report<<"],\"status\":\""<<(passed?"PASS":"FAIL_RELOAD_CHURN")<<"\",\"baseline_hosts\":"<<baseline<<",\"peak_hosts\":"<<peak
        <<",\"limits\":\"One private FilterEngine with the owned fixture; no installed audiodg; host count includes any other Equalizer APO streams on this PC\"}\n";
    DeleteFileW(config.c_str());
    std::cout<<(passed?"PASS":"FAIL")<<" reload churn saves="<<saves<<" wrong_phases="<<wrongPhases<<" hosts baseline="<<baseline<<" peak="<<peak<<" (at most 4 more)\n";
    return passed?0:1;
}
