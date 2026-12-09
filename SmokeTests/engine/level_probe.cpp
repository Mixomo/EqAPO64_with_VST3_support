#include "stdafx.h"
#include "helpers/VSTPluginLibrary.h"
#include "helpers/VSTPluginInstance.h"
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>
#include "CrashDiagnostics.h"

// Measures whether a plug-in passes audio with its default settings, the way
// the VST module loads it: a fresh instance, then a second instance with the
// state read back from the first (as the editor saves it). The output buffers
// are pre-filled with 0.123 each block, so a plug-in that returns from
// process() without writing them reads as level 1.739 instead of a plausible
// silence.
// Usage: EqApoVstLevelProbe <plugin> [--float] [--offline] [--rate R] [--block N]
//            [--channels N] [--amplitude A] [--params] [--state] [--trace] [--expect GAIN]
//   --state   print the saved state as the ChunkData value of a VSTPlugin line
//   --params  list parameters and test the state and each parameter on its own
//   --trace   name the module and C++ type of exceptions a plug-in throws
//   --expect  exit 3 unless both levels are within 2% of GAIN
// Prints: LEVEL <fresh out/in> <restored out/in> precision=<32|64>
static int processLevel=2;
static float probeRate=48000.0f;
static int probeBlock=480;
static unsigned probeChannels=2;
static double probeAmplitude=0.1;

static double run(VSTPluginInstance& instance,bool preferDouble,unsigned channels) {
    instance.setUsedChannelCount(channels);
    instance.prepareForProcessing(probeRate,probeBlock,preferDouble);
    instance.startProcessing();
    const int inputs=instance.numInputs(),outputs=instance.numOutputs();
    if(inputs<0 || outputs<=0 || inputs>64 || outputs>64)throw std::runtime_error("BUS_NEGOTIATION");
    const unsigned frames=unsigned(probeBlock);
    std::vector<std::vector<double>> in(inputs,std::vector<double>(frames)),out(outputs,std::vector<double>(frames));
    std::vector<std::vector<float>> fin(inputs,std::vector<float>(frames)),fout(outputs,std::vector<float>(frames));
    std::vector<double*> ip(inputs),op(outputs);std::vector<float*> fip(inputs),fop(outputs);
    for(int c=0;c<inputs;++c){ip[c]=in[c].data();fip[c]=fin[c].data();}
    for(int c=0;c<outputs;++c){op[c]=out[c].data();fop[c]=fout[c].data();}
    const bool dbl=instance.canDoubleReplacing();
    double inSum=0,outSum=0;unsigned long long position=0;
    // 3 s of warm-up and look-ahead; the last second is measured.
    const unsigned long long total=3ull*unsigned(probeRate),measured=total-unsigned(probeRate);
    while(position<total) {
        for(int c=0;c<inputs;++c)for(unsigned f=0;f<frames;++f){const double s=probeAmplitude*std::sin((position+f)*6.283185307179586*997/probeRate);in[c][f]=s;fin[c][f]=float(s);}
        for(int c=0;c<outputs;++c){std::fill(out[c].begin(),out[c].end(),0.123);std::fill(fout[c].begin(),fout[c].end(),0.123f);}
        instance.serviceRestartRequests();
        if(dbl)instance.processDoubleReplacing(ip.data(),op.data(),int(frames));else instance.processReplacing(fip.data(),fop.data(),int(frames));
        if(position>=measured && inputs>0)for(unsigned f=0;f<frames;++f){
            inSum+=in[0][f]*in[0][f];
            const double o=dbl?out[0][f]:double(fout[0][f]);outSum+=o*o;
        }
        position+=frames;
    }
    const double level=inSum>0?std::sqrt(outSum/inSum):0;
    std::cout<<"RUN io="<<inputs<<"->"<<outputs<<" valid="<<instance.isProcessingValid()<<" level="<<level<<"\n";
    instance.stopProcessing();
    return level;
}

static LONG CALLBACK traceException(EXCEPTION_POINTERS* e) {
    static int reported=0;if(reported++>=6)return EXCEPTION_CONTINUE_SEARCH;
    HMODULE module=nullptr;wchar_t name[MAX_PATH]{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)e->ExceptionRecord->ExceptionAddress,&module);
    if(module)GetModuleFileNameW(module,name,MAX_PATH);
    std::wcout<<L"EXCEPTION "<<std::hex<<e->ExceptionRecord->ExceptionCode<<L" at "<<name<<L" +"<<((char*)e->ExceptionRecord->ExceptionAddress-(char*)module)<<std::dec<<L"\n";
    if(e->ExceptionRecord->ExceptionCode==0xE06D7363 && e->ExceptionRecord->NumberParameters>=4) {
        // MSVC C++ throw: [2] ThrowInfo (image-relative fields), [3] thrower image base.
        const auto base=(char*)e->ExceptionRecord->ExceptionInformation[3];
        wchar_t thrower[MAX_PATH]{};GetModuleFileNameW((HMODULE)base,thrower,MAX_PATH);
        const auto info=(const int*)e->ExceptionRecord->ExceptionInformation[2];
        const auto types=(const int*)(base+info[3]);
        const auto first=(const int*)(base+types[1]);
        std::wcout<<L"THROWN by "<<thrower<<L" type "<<(base+first[1]+16)<<L"\n";
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int wmain(int argc,wchar_t** argv) {
    std::cout.setf(std::ios::unitbuf);
    SetUnhandledExceptionFilter(smokeCrashDiagnostic);
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    if(argc<2)return 2;
    bool params=false,printState=false,preferDouble=true;double expect=-1;
    for(int i=2;i<argc;++i) {
        const std::wstring a=argv[i];
        if(a==L"--params")params=true;
        else if(a==L"--state")printState=true;
        else if(a==L"--amplitude" && i+1<argc)probeAmplitude=_wtof(argv[++i]);
        else if(a==L"--float")preferDouble=false;
        else if(a==L"--offline")processLevel=4;
        else if(a==L"--trace")AddVectoredExceptionHandler(1,traceException);
        else if(a==L"--rate" && i+1<argc)probeRate=float(_wtof(argv[++i]));
        else if(a==L"--block" && i+1<argc)probeBlock=_wtoi(argv[++i]);
        else if(a==L"--expect" && i+1<argc)expect=_wtof(argv[++i]);
        else if(a==L"--channels" && i+1<argc)probeChannels=unsigned(_wtoi(argv[++i]));
    }
    if(probeRate<8000 || probeBlock<16 || probeBlock>8192)return 2;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try {
        auto library=VSTPluginLibrary::getInstance(argv[1]);
        if(!library || library->initialize()<0)throw std::runtime_error("MODULE_LOAD");
        auto first=std::make_unique<VSTPluginInstance>(library,processLevel);
        if(!first->initialize())throw std::runtime_error("INITIALIZE");
        std::wstring state;std::unordered_map<std::wstring,float> parameters;
        first->readFromEffect(state,parameters);
        if(printState)std::wcout<<L"STATE_DATA "<<state<<L"\n";
        if(params) {
            for(const auto& p:first->getParameterMetadata())
                std::wcout<<L"PARAM "<<p.id<<L" \""<<p.title<<L"\" norm="<<p.normalizedValue<<L" steps="<<p.stepCount<<L" flags="<<p.flags
                    <<L" text=\""<<first->getCurrentParameterText(p.id)<<L"\"\n";
            std::wcout<<L"STATE chars="<<state.size()<<L" params="<<parameters.size()<<L"\n";
        }
        const double fresh=run(*first,preferDouble,probeChannels);
        const bool dbl=first->canDoubleReplacing();
        first.reset();
        auto second=std::make_unique<VSTPluginInstance>(library,processLevel);
        if(!second->initialize())throw std::runtime_error("RELOAD_INITIALIZE");
        second->writeToEffect(state,parameters);
        const double restored=run(*second,preferDouble,probeChannels);
        std::cout<<"LEVEL "<<fresh<<" "<<restored<<" precision="<<(dbl?64:32)<<" restoredValid="<<second->wasStateRestored()<<"\n";
        second.reset();
        if(params) {
            // Which part of a restore changes the output: the component state
            // alone, or one re-sent parameter value.
            {auto x=std::make_unique<VSTPluginInstance>(library,processLevel);x->initialize();x->writeToEffect(state,{});std::cout<<"STATE_ONLY ";run(*x,preferDouble,2);}
            for(const auto& p:parameters) {
                auto x=std::make_unique<VSTPluginInstance>(library,processLevel);x->initialize();
                x->writeToEffect(L"",{{p.first,p.second}});
                std::wcout<<L"ONLY "<<p.first<<L"="<<p.second<<L" ";std::wcout.flush();run(*x,preferDouble,2);
            }
        }
        CoUninitialize();
        if(expect>=0 && (std::abs(fresh-expect)>.02*expect || std::abs(restored-expect)>.02*expect)) {
            std::cout<<"FAIL level outside 2% of "<<expect<<"\n";return 3;
        }
        return 0;
    } catch(const std::exception& e) {
        std::cout<<"FAIL "<<e.what()<<"\n";CoUninitialize();return 1;
    }
}
