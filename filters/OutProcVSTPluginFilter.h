/*
    This file is part of Equalizer APO, a system-wide equalizer.
    Copyright (C) 2017  Jonas Thedering

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.
*/

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "IFilter.h"
#include "outproc/OutProcAudioProtocol.h"
#include "outproc/OutProcVSTConfig.h"
#include "outproc/AsyncAudioClient.h"
#include <thread>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include "outproc/OutProcControlEndpoint.h"
#include "outproc/BrokerCatalog.h"

#pragma AVRT_VTABLES_BEGIN
class OutProcVSTPluginFilter : public IFilter
{
public:
	OutProcVSTPluginFilter(std::wstring libPath, std::wstring chunkData, std::unordered_map<std::wstring, float> paramMap, std::wstring hostId = L"", bool analysisMode = false, int vst3ClassIndex = 0, std::wstring classUID = L"", std::wstring guiUserSid = L"", std::wstring brokerInstanceId = L"");
	~OutProcVSTPluginFilter() override;

	bool getInPlace() override { return true; }
    unsigned getLatencySamples() const noexcept override {return analysisMode ? 0 : audioClient.effectiveLatency();}
    bool isReadyForTransition() const noexcept override {return analysisMode || audioClient.readyForTransition() || (transitionLaunchFailed.load(std::memory_order_acquire) && audioClient.drySettled());}
    unsigned getAnalysisStatus() const noexcept override {return analysisFailed.load(std::memory_order_acquire) ? 1u : 0u;}
    bool isAnalysisClone() const noexcept override {return analysisMode;}
    double getAnalysisCpuMilliseconds() const noexcept override {
        return analysisMode && sharedHeader ? sharedHeader->analysisCpu100ns.load(std::memory_order_acquire)/10000.0 : 0;
    }

	std::vector<std::wstring> initialize(float sampleRate, unsigned maxFrameCount, std::vector<std::wstring> channelNames) override;
	void process(double** output, double** input, unsigned frameCount) override;
    struct Diagnostics {
        bool available=false,hostAlive=false,launchFailed=false;
        unsigned ready=0,error=0;
        unsigned hostPid=0;
        unsigned processingQuantum=0;
        std::uint64_t heartbeat=0,consumed=0,produced=0,missing=0,dropped=0,epoch=0;
        std::uint64_t parameterGeneration=0,parameterSequence=0,parameterDrops=0;
    };
    // Non-RT snapshot: does not race supervisor mapping replacement.
    Diagnostics getDiagnostics() noexcept;
    bool publishParameter(std::uint64_t generation,std::uint32_t id,double value,int offset=0) noexcept;
    // Hybrid zero-latency mode; set by the factory before initialize().
    void setHybridLatency(bool enabled) noexcept {hybridLatency=enabled;}
    // The audio stream running this filter. Only one stream owns a module's
    // panel and live controls; others process with the saved state.
    void setControlStream(std::uint64_t stream) noexcept {controlStream=stream;}
    bool ownsControls() const noexcept {return controlEndpoint!=nullptr;}
    bool getHybridLatency() const noexcept {return hybridLatency;}
    bool isHybridActive() const noexcept {return audioClient.syncActive();}
    bool hasHybridFallenBack() const noexcept {return audioClient.syncFellBack();}
    // Non-RT: the current worker advertises in-callback slot signaling.
    bool workerSupportsHybrid() const noexcept {return sharedHeader && (sharedHeader->asyncTransport & OUTPROC_TRANSPORT_SLOT_SIGNAL)!=0;}
    // Chained transport (see AsyncAudioClient.h). True when this module can
    // pass blocks worker to worker with `next`: both buffered, live, with a
    // broker session of the same format.
    bool canChainWith(const OutProcVSTPluginFilter& next) const noexcept;
    // Links consecutive modules of one graph, before the graph plays. Each
    // module's worker then forwards its blocks to the next one, and only the
    // last module returns audio, so the chain adds one transport delay.
    static void linkChain(const std::vector<OutProcVSTPluginFilter*>& modules);
    bool isChained() const noexcept {return chainPrev.load()!=nullptr || chainNext.load()!=nullptr;}
private:
    // Writes the next module's broker session into this module's shared
    // header, or clears it.
    void publishChainLink() noexcept;
    // Control thread: takes this module out of its chain after its worker
    // failed, linking the modules before and after it directly.
    void leaveChain() noexcept;
    // Guards chainPrev/chainNext across modules (link, leave, destroy).
    static std::mutex& chainTopology() noexcept;
    // Plug-ins whose worker failed inside a chain, for this audio process
    // (guarded by chainTopology()); they are not chained again.
    static std::set<std::wstring>& failedChainPlugins() noexcept;
    std::wstring chainIdentity() const;
    // Guards sharedHeader/brokerSession replacement against a neighbour
    // writing its chain link. Lock order: the earlier module first.
    std::mutex linkMutex;
    std::atomic<OutProcVSTPluginFilter*> chainPrev{nullptr},chainNext{nullptr};
    // This module can no longer feed the next one (its worker failed to
    // start or was quarantined); the next module then publishes itself.
    std::atomic<bool> chainFailed{false};
    static void syncWait(void* context,OutProcAudioSlot* slot) noexcept;
    bool hybridLatency=false,hybridActiveLogged=false,hybridFallbackLogged=false;
    std::uint64_t controlStream=0;
    HANDLE syncTimer=nullptr;
    LONGLONG syncBudget100ns=0;
    DWORD syncBudgetMs=1;
	void closeHost();
    void processAnalysis(double** output,double** input,unsigned frames);
	bool startHost();
	bool startNamedHostSession();
	bool startInheritedHost();
    bool startBrokerHost();
	bool writeConfigFile();
	bool validateProtocol(unsigned frameCount) const;
	std::wstring makeObjectName(const wchar_t* suffix) const;
	SECURITY_ATTRIBUTES* createOpenSecurityAttributes(PSECURITY_DESCRIPTOR& securityDescriptor) const;
	void bypass(double** output, double** input, unsigned frameCount) const;
	void logLaunchFailure(const std::wstring& detail);
	void logTimeout();
	void logHostExited();
	void logProtocolMismatch();
	void disableAfterFailure(const std::wstring& reason);
	void logRecovered();
	std::wstring getHostPath() const;

	EqApoAsync::AudioClient audioClient;
    std::atomic<bool> transitionLaunchFailed{true};
    std::thread supervisor;
    std::atomic<bool> stopping{false};
    std::atomic<unsigned> realtimeGate{0};
    // Control readers pin mapping lifetime without excluding the audio
    // owner. Only session replacement closes this bounded reader admission.
    std::atomic<bool> mappingChanging{false};
    std::atomic<unsigned> sessionReaders{0};
    std::atomic_flag parameterWriter=ATOMIC_FLAG_INIT;
    std::atomic<bool> analysisFailed{false};
    unsigned restartAttempts=0;
    std::uint64_t nativeRecoverySequence=0;
    // A stream that does not own the module's controls follows the state the
    // controlling stream's open panel publishes (see followPublishedState).
    bool followsPanel=false;
    std::uint64_t followedGeneration=0,followedSequence=0;
    ULONGLONG nextFollowCheck=0;
    bool followPublishedState(bool live);
    std::uint64_t sessionEpoch=0;
    void supervise();
    std::wstring guiUserSid;
    std::unique_ptr<EqApoControl::ControlEndpointOwner> controlEndpoint;
    std::unique_ptr<EqApoBroker::Owner> brokerSession;
    std::unique_ptr<EqApoBroker::Catalog> brokerCatalog;
    bool brokerMode=false;
    EqApoControl::ParameterEvent pendingControl;
    bool hasPendingControl=false;
    OutProcVSTConfig vstConfig;
	std::wstring configFilePath;
	std::wstring hostId;
    std::wstring brokerInstanceId;
	float sampleRate;
	unsigned channelCount;
	unsigned maxFrameCount;
	unsigned timeoutMs;
	std::uint64_t requestSeq;
	std::size_t sharedByteCount;

	HANDLE mappingHandle;
	HANDLE requestEvent;
	HANDLE responseEvent;
	HANDLE shutdownEvent;
	HANDLE processHandle;
	OutProcAudioHeader* sharedHeader;

	bool namedHostMode;
	bool analysisMode;
	bool launchFailureLogged;
	bool timeoutLogged;
	bool exitedLogged;
	bool protocolLogged;
	bool wasBypassed;
	bool disabled;
	unsigned consecutiveTimeouts;
};
#pragma AVRT_VTABLES_END
