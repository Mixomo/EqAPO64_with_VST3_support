#include "stdafx.h"
#include "FilterEngine.h"
#include "outproc/OutProcControlEndpoint.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <avrt.h>
#include <mmsystem.h>

// Consecutive buffered VST modules share one transport: the first module's
// worker hands its block to the next module's worker, and only the last one
// returns audio. Two fixture modules (257 samples of own latency and gain 0.5
// each) must then add one transport delay instead of two. The same two modules
// with a Preamp between them, or with EQAPO_VST_CHAIN=0, keep one transport
// each and serve as the reference.
// Usage: <fixture.vst3> <work directory> <report.json>
struct Result {long long delay=-1;double level=0;bool finite=true;};

static Result measure(const std::wstring& plugin,const std::wstring& config,const std::wstring& lines) {
    {std::wofstream f(config);f<<lines;if(!f.good())return {};}
    GUID value{};wchar_t device[40]{};CoCreateGuid(&value);StringFromGUID2(value,device,40);
    auto engine=std::make_unique<FilterEngine>();
    engine->setDeviceInfo(false,true,L"Chain latency",L"Smoke",device,L"Smoke Chain latency");
    engine->initialize(48000,2,2,2,3,480,config,true);
    constexpr unsigned frames=480,stepBlock=400,blocks=520;
    double input[frames],left[frames],right[frames];double* in[]={input,input};double* out[]={left,right};
    Result result;double tail=0;unsigned tailFrames=0;
    auto deadline=std::chrono::steady_clock::now();
    for(unsigned block=0;block<blocks;++block) {
        // Silence while the workers start, then a step to 0.1.
        for(auto& s:input)s=block>=stepBlock ? .1 : 0;
        engine->process(out,in,frames);
        for(unsigned f=0;f<frames;++f) {
            result.finite&=std::isfinite(left[f])&&std::isfinite(right[f]);
            if(result.delay<0 && block>=stepBlock && std::abs(left[f])>.0125)
                result.delay=(long long)(block-stepBlock)*frames+f;
            if(block>=blocks-20){tail+=left[f];++tailFrames;}
        }
        deadline+=std::chrono::milliseconds(10);std::this_thread::sleep_until(deadline);
    }
    result.level=tailFrames ? tail/tailFrames : 0;
    engine.reset();
    DeleteFileW(config.c_str());
    return result;
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=4 && argc!=5)return 2;
    const std::wstring plugin=argv[1],config=std::wstring(argv[2])+L"\\chain-latency-config.txt";
    const auto sid=EqApoControl::currentUserSid();
    auto module=[&](const wchar_t* name) {
        return L"VSTPlugin: Library \""+plugin+L"\" HostId chain-"+name+L"-"+std::to_wstring(GetCurrentProcessId())+L" GuiUserSID "+sid+L" #7 0.5\n";
    };
    timeBeginPeriod(1);DWORD task=0;HANDLE priority=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);
    const auto chained=measure(plugin,config,module(L"a")+module(L"b"));
    const auto split=measure(plugin,config,module(L"c")+L"Preamp: 0 dB\n"+module(L"d"));
    SetEnvironmentVariableW(L"EQAPO_VST_CHAIN",L"0");
    const auto disabled=measure(plugin,config,module(L"e")+module(L"f"));
    SetEnvironmentVariableW(L"EQAPO_VST_CHAIN",nullptr);
    // Optional: a plug-in that fails every block, between the two fixtures.
    // It must leave the chain processing (as it plays dry unchained).
    Result broken;broken.level=.025;broken.delay=0;
    if(argc==5) {
        const std::wstring bad=L"VSTPlugin: Library \""+std::wstring(argv[4])+L"\" HostId chain-x-"+std::to_wstring(GetCurrentProcessId())+L" GuiUserSID "+sid+L"\n";
        broken=measure(plugin,config,module(L"g")+bad+module(L"h"));
    }
    if(priority)AvRevertMmThreadCharacteristics(priority);timeEndPeriod(1);

    // Both modules processed: 0.1 * 0.5 * 0.5.
    auto wet=[](const Result& r){return r.finite && r.delay>=0 && std::abs(r.level-.025)<.001;};
    // Own latency of both modules (514) plus at most two blocks of transport.
    const bool oneTransport=chained.delay>=514 && chained.delay<=514+960;
    // Unchained modules add a transport each, so the chain saves at least
    // most of one block.
    const bool saves=chained.delay+400<=split.delay && chained.delay+400<=disabled.delay;
    const bool passed=wet(chained) && wet(split) && wet(disabled) && oneTransport && saves && wet(broken);
    std::ofstream report(argv[3]);
    report<<"{\"status\":\""<<(passed?"PASS":"FAIL_CHAIN_LATENCY")<<"\""
        <<",\"chained_delay_frames\":"<<chained.delay<<",\"chained_level\":"<<chained.level
        <<",\"preamp_between_delay_frames\":"<<split.delay<<",\"preamp_between_level\":"<<split.level
        <<",\"chain_disabled_delay_frames\":"<<disabled.delay<<",\"chain_disabled_level\":"<<disabled.level
        <<",\"limits\":\"FilterEngine in this process with the user broker; 48 kHz, 480-frame callbacks; no installed audiodg\"}\n";
    std::cout<<(passed?"PASS":"FAIL")<<" chain latency: chained "<<chained.delay<<" frames (level "<<chained.level<<"), Preamp between "
        <<split.delay<<" ("<<split.level<<"), EQAPO_VST_CHAIN=0 "<<disabled.delay<<" ("<<disabled.level<<")";
    if(argc==5)std::cout<<", around a failing plug-in "<<broken.delay<<" ("<<broken.level<<")";
    std::cout<<"\n";
    return passed?0:1;
}
