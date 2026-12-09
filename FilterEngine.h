/*
    This file is part of EqualizerAPO, a system-wide equalizer.
    Copyright (C) 2014  Jonas Thedering

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include <string>
#include <atomic>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "IFilterFactory.h"
#include "FilterConfiguration.h"
#include "helpers/PrecisionTimer.h"
#include "helpers/MemoryHelper.h"
#include "outproc/BrokerStreamScope.h"

namespace mup {
class ParserX;
}

#pragma AVRT_VTABLES_BEGIN
class FilterEngine
{
public:
	FilterEngine();
	~FilterEngine();

	void setPreMix(bool preMix);
	void setDeviceInfo(bool capture, bool postMixInstalled, const std::wstring& deviceName, const std::wstring& connectionName, const std::wstring& deviceGuid, const std::wstring& deviceString);
	void initialize(float sampleRate, unsigned inputChannelCount, unsigned realChannelCount, unsigned outputChannelCount, unsigned channelMask, unsigned maxFrameCount, const std::wstring& customPath = L"", bool isolatedLiveAudit = false);
	void loadConfig(const std::wstring& customPath = L"");
	void loadConfigFile(const std::wstring& path);
	void watchRegistryKey(const std::wstring& key);
	void process(float* output, float* input, unsigned frameCount);
	void process(float** output, float** input, unsigned frameCount);
	void process(double* output, double* input, unsigned frameCount);
	void process(double** output, double** input, unsigned frameCount);

	bool isPreMix() const {return preMix;}
	bool isCapture() const {return capture;}
	bool isPostMixInstalled() const {return postMixInstalled;}
	bool isAnalysisMode() const {return analysisMode;}
    // Analysis only: VST state that is live in the Editor (an open panel) but
    // not yet saved to the configuration file, keyed by HostId.
    struct AnalysisVSTState {std::wstring chunkData;std::unordered_map<std::wstring,float> paramMap;};
    void setAnalysisVSTStates(std::unordered_map<std::wstring,AnalysisVSTState> states) {analysisVSTStates=std::move(states);}
    const AnalysisVSTState* getAnalysisVSTState(const std::wstring& hostId) const {
        if(!analysisMode || hostId.empty())return nullptr;
        const auto found=analysisVSTStates.find(hostId);return found==analysisVSTStates.end()?nullptr:&found->second;
    }
    bool hasPendingConfiguration() const noexcept {return nextConfig.load(std::memory_order_acquire)!=nullptr;}
    // Configuration loader only; the stream scope outlives current/next graphs.
    // Identifies this audio stream (one APO instance or Voicemeeter bus) to the
    // VST control endpoints: process id in the high 32 bits, random low bits.
    std::uint64_t getControlStream() const noexcept {return controlStream;}
    std::wstring getBrokerInstanceId(const std::wstring& module,const std::wstring& parameters) {
        // `parameters` is the plug-in identity (library, class, user), not its
        // preset: a row that switches to another plug-in must get a new worker.
        auto signature=parameters+L"\n"+std::to_wstring(sampleRate)+L":"+std::to_wstring(maxFrameCount);
        for(const auto& channel:currentChannelNames)signature+=L":"+std::to_wstring(channel.size())+L":"+channel;
        return brokerStreamScope.instanceFor(module,signature);
    }
    // Analysis owner only; configuration lifetimes are exclusive in this mode.
    unsigned getAnalysisStatus() const noexcept {
        const auto* configuration=currentConfig.load(std::memory_order_acquire);
        return configuration ? configuration->getAnalysisStatus() : 0u;
    }
	std::wstring getDeviceName() const {return deviceName;}
    bool hasAnalysisClones() const noexcept {
        const auto* configuration=currentConfig.load(std::memory_order_acquire);
        return configuration && configuration->hasAnalysisClones();
    }
    double getAnalysisCpuMilliseconds() const noexcept {
        const auto* configuration=currentConfig.load(std::memory_order_acquire);
        return configuration ? configuration->getAnalysisCpuMilliseconds() : 0;
    }
	std::wstring getConnectionName() const {return connectionName;}
	std::wstring getDeviceGuid() const {return deviceGuid;}
	std::wstring getDeviceString() const {return deviceString;}
	unsigned getInputChannelCount() const {return inputChannelCount;}
	unsigned getRealChannelCount() const {return realChannelCount;}
	unsigned getOutputChannelCount() const {return outputChannelCount;}
	unsigned getChannelMask() const {return channelMask;}
	float getSampleRate() const {return sampleRate;}
	unsigned getMaxFrameCount() const {return maxFrameCount;}
	mup::ParserX* getParser() {return parser;}

private:
    std::unordered_map<std::wstring,AnalysisVSTState> analysisVSTStates;
    EqApoBroker::StreamScope brokerStreamScope;
    std::uint64_t controlStream=makeControlStream();
    static std::uint64_t makeControlStream() noexcept {
        GUID value{};std::uint32_t low=0;
        if(SUCCEEDED(CoCreateGuid(&value)))low=value.Data1;
        if(!low)low=static_cast<std::uint32_t>(GetTickCount64())|1u;
        return (std::uint64_t(GetCurrentProcessId())<<32)|low;
    }
    bool independentBrokerGenerations=true;
    bool brokerScopeAdopted=false;
    // Device, stage and direction: a new engine for the same place reclaims
    // the plug-in workers of the engine its closed stream left behind.
    std::wstring brokerParkingKey() const {
        if(deviceGuid.empty())return {};
        return deviceGuid+(preMix?L"|pre":L"|post")+(capture?L"|in":L"|out");
    }
	void addFilters(std::vector<IFilter*> filters);
	void cleanupConfigurations();
	// Frees a graph, or defers it while the audio callback still reads it.
	void releaseConfiguration(FilterConfiguration* config);
	void releaseFilterInfos();
	static unsigned long __stdcall notificationThread(void* parameter);
	void resizeBuffers(unsigned frameCount);

	std::vector<IFilterFactory*> factories;

	std::vector<std::unique_ptr<double[]>> inputBuf2D, outputBuf2D;
	std::vector<double*> inputBuf2DPtrs, outputBuf2DPtrs;
	std::vector<double> inputBuf1D, outputBuf1D;
	unsigned allocatedFrameCount;

	bool preMix;
	bool analysisMode;
	bool capture;
	bool postMixInstalled;
	std::wstring deviceName;
	std::wstring connectionName;
	std::wstring deviceGuid;
	std::wstring deviceString;
	std::wstring configPath;
	float sampleRate;
	// number of input channels that originally existed before child APO processing
	unsigned inputChannelCount;
	// number of input channels in process (including channels coming from child APO output)
	unsigned realChannelCount;
	unsigned outputChannelCount;
	unsigned channelMask;
	unsigned maxFrameCount;

	// only used during loading
	std::vector<FilterInfo*> filterInfos;
	std::vector<std::wstring> currentChannelNames;
	std::vector<std::wstring> lastChannelNames;
	std::vector<std::wstring> lastNewChannelNames;
	std::vector<std::wstring> allChannelNames;
	bool lastInPlace;
	mup::ParserX* parser;

	std::atomic<FilterConfiguration*> currentConfig;
	std::atomic<FilterConfiguration*> nextConfig;
	std::atomic<FilterConfiguration*> previousConfig;
	// Number of process() calls currently inside a graph. Format renegotiation
	// (LockForProcess) must never free a graph a callback is still reading.
	std::atomic<unsigned> graphReaders;
	// Graphs whose last reader has not left yet; reclaimed by a later cleanup.
	std::vector<FilterConfiguration*> retiredConfigs;

	unsigned transitionCounter;
	unsigned transitionLength;
	HANDLE loadSemaphore;
	CRITICAL_SECTION loadSection;
	PrecisionTimer timer;
	void* threadHandle;
	void* shutdownEvent;
	std::unordered_set<std::wstring> watchRegistryKeys;
	bool lastInputWasSilent;
};
#pragma AVRT_VTABLES_END
