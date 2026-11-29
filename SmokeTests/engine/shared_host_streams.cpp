#include "stdafx.h"
#include "FilterEngine.h"
#include "outproc/OutProcControlEndpoint.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <thread>
#include <avrt.h>
#include <mmsystem.h>

// Two audio streams on one device (for example Windows Sound Recorder, which
// captures a preview stream and a recording stream at the same time) get two
// APO instances, so two FilterEngines load the same VST line with the same
// HostId. Both must process the plug-in, not only the stream that owns the
// panel/control endpoint. Usage: <fixture.vst3> <work directory> <report.json>
int wmain(int argc,wchar_t** argv) {
    if(argc!=4)return 2;
    const std::wstring plugin=argv[1],config=std::wstring(argv[2])+L"\\shared-host-config.txt";
    const auto sid=EqApoControl::currentUserSid();
    const auto hostId=L"shared-host-audit-"+std::to_wstring(GetCurrentProcessId());
    {std::wofstream f(config);f<<L"VSTPlugin: Library \""<<plugin<<L"\" HostId "<<hostId<<L" GuiUserSID "<<sid<<L" #7 0.25\n";if(!f.good())return 3;}
    FilterEngine engines[2];std::atomic<bool> go{false};
    std::thread create[2];
    for(unsigned e=0;e<2;++e)create[e]=std::thread([&,e]{while(!go.load())std::this_thread::yield();engines[e].initialize(48000,2,2,2,3,480,config,true);});
    go.store(true);create[0].join();create[1].join();
    timeBeginPeriod(1);
    double level[2]{};bool finite[2]{true,true};
    auto render=[&](unsigned e) {
        DWORD task=0;HANDLE priority=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
        double a[480],b[480],x[480],y[480];double* in[]={a,b};double* out[]={x,y};
        for(unsigned f=0;f<480;++f)a[f]=b[f]=.1;
        auto deadline=std::chrono::steady_clock::now();double sum=0;unsigned count=0;
        // 8 s: plug-in load and warm-up, then the last second is measured.
        for(unsigned n=0;n<800;++n) {
            engines[e].process(out,in,480);
            for(unsigned f=0;f<480;++f) {
                finite[e]&=std::isfinite(x[f]) && std::isfinite(y[f]);
                if(n>=700){sum+=x[f];++count;}
            }
            deadline+=std::chrono::milliseconds(10);std::this_thread::sleep_until(deadline);
        }
        level[e]=sum/count;
        if(priority)AvRevertMmThreadCharacteristics(priority);
    };
    std::thread audio0([&]{render(0);}),audio1([&]{render(1);});
    audio0.join();audio1.join();timeEndPeriod(1);
    // Nothing asked for a plug-in panel, so no worker may show one. The
    // stream that does not own the controls once opened its own after 700 ms.
    unsigned panels=0;
    EnumWindows([](HWND window,LPARAM count)->BOOL {
        wchar_t name[64]{};GetClassNameW(window,name,64);
        if(IsWindowVisible(window) && std::wstring(name)==L"EqApoNativeDspViewAudit")++*reinterpret_cast<unsigned*>(count);
        return TRUE;
    },reinterpret_cast<LPARAM>(&panels));
    // The fixture's #7 parameter is a linear gain: wet = 0.25 * 0.1, dry = 0.1.
    const bool wet0=std::abs(level[0]/.025-1)<.01,wet1=std::abs(level[1]/.025-1)<.01;
    const bool passed=finite[0] && finite[1] && wet0 && wet1 && !panels;
    std::ofstream report(argv[3]);
    report<<"{\"status\":\""<<(passed?"PASS":"FAIL_SHARED_HOST")<<"\",\"first_level\":"<<level[0]<<",\"second_level\":"<<level[1]
        <<",\"unrequested_panels\":"<<panels<<",\"expected_wet\":0.025,\"dry\":0.1,\"limits\":\"Two FilterEngines in one process sharing a HostId, as two APO streams in audiodg; fixture gain oracle only; no installed audiodg or Sound Recorder\"}\n";
    DeleteFileW(config.c_str());
    std::cout<<(passed?"PASS":"FAIL")<<" shared HostId streams first="<<level[0]<<" second="<<level[1]<<" panels="<<panels<<" (wet 0.025, dry 0.1, panels 0)\n";
    return passed?0:1;
}
