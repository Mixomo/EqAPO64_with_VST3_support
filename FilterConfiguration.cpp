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

#include "stdafx.h"
#include <algorithm>

#include "FilterEngine.h"
#include "helpers/MemoryHelper.h"
#include "filters/OutProcVSTPluginFilter.h"
#include "FilterConfiguration.h"

using namespace std;

FilterConfiguration::FilterConfiguration(FilterEngine* engine, const vector<FilterInfo*>& filterInfos, unsigned allChannelCount)
{
	this->allChannelCount = allChannelCount;
    channelLatencies.assign(allChannelCount,0);
    warmupMargin=2*engine->getMaxFrameCount()+unsigned(engine->getSampleRate()/100);
    // Longer than the plug-in host's own startup allowance, so a slow but
    // healthy plug-in is never cut in dry; this is only a last-resort net.
    stallFrameBudget=(std::max)(1u,unsigned(engine->getSampleRate())*20);
    alignment.prepare(engine->getOutputChannelCount(),unsigned(engine->getSampleRate()*10),engine->getMaxFrameCount(),unsigned(engine->getSampleRate()));
	realChannelCount = engine->getRealChannelCount();
	outputChannelCount = engine->getOutputChannelCount();
	unsigned maxFrameCount = engine->getMaxFrameCount();

	allSamples = (double**)MemoryHelper::alloc(allChannelCount * sizeof(double*));
	for (size_t i = 0; i < allChannelCount; i++)
		allSamples[i] = (double*)MemoryHelper::alloc(maxFrameCount * sizeof(double));
	allSamples2 = (double**)MemoryHelper::alloc(allChannelCount * sizeof(double*));
	for (size_t i = 0; i < allChannelCount; i++)
		allSamples2[i] = (double*)MemoryHelper::alloc(maxFrameCount * sizeof(double));
	currentSamples = (double**)MemoryHelper::alloc(allChannelCount * sizeof(double*));
	currentSamples2 = (double**)MemoryHelper::alloc(allChannelCount * sizeof(double*));

	filterCount = (unsigned)filterInfos.size();
	this->filterInfos = (FilterInfo**)MemoryHelper::alloc(filterCount * sizeof(FilterInfo*));
	for (size_t i = 0; i < filterCount; i++)
		this->filterInfos[i] = filterInfos[i];
    resolveChannels();
    linkVSTChains();
}

// FilterEngine leaves a filter's channel list empty when it equals the one
// before (process() then reuses the previous list). Resolve those lists once,
// so latency tracking and VST chaining see the channels each filter really
// reads and writes.
void FilterConfiguration::resolveChannels()
{
    resolvedChannels.resize(filterCount);
    ChannelList in,out;
    for(unsigned i=0;i<filterCount;++i) {
        const FilterInfo* info=filterInfos[i];
        if(info->inChannels)in={info->inChannels,info->inChannelCount};
        if(info->outChannels)out={info->outChannels,info->outChannelCount};
        resolvedChannels[i]={in,out};
        // process() swaps the sample lists after a filter that is not in place.
        if(!info->inPlace)std::swap(in,out);
    }
}

// Consecutive VST modules that process the same channels, with nothing in
// between, pass their blocks worker to worker (see AsyncAudioClient.h): the
// chain then adds one transport delay instead of one per module. A filter in
// between (an EQ, Preamp, Copy, Channel selection) ends the chain, since it
// runs here. EQAPO_VST_CHAIN=0 keeps every module on its own transport.
void FilterConfiguration::linkVSTChains()
{
    wchar_t option[4]{};
    if(GetEnvironmentVariableW(L"EQAPO_VST_CHAIN",option,4)==1 && option[0]==L'0')return;
    auto same=[](const ChannelList& a,const ChannelList& b) {
        return a.count==b.count && (!a.count || std::equal(a.channels,a.channels+a.count,b.channels));
    };
    std::vector<OutProcVSTPluginFilter*> run;
    const Resolved* last=nullptr;
    for(unsigned i=0;i<filterCount;++i) {
        const FilterInfo* info=filterInfos[i];
        const Resolved& channels=resolvedChannels[i];
        auto* module=dynamic_cast<OutProcVSTPluginFilter*>(info->filter);
        const bool candidate=module && info->inPlace && channels.in.count && same(channels.in,channels.out);
        const bool joins=candidate && last && same(last->out,channels.in) && run.back()->canChainWith(*module);
        if(!joins) {
            OutProcVSTPluginFilter::linkChain(run);
            run.clear();last=nullptr;
        }
        if(candidate) {run.push_back(module);last=&channels;}
    }
    OutProcVSTPluginFilter::linkChain(run);
}

unsigned FilterConfiguration::getAnalysisStatus() const noexcept
{
    for(unsigned i=0;i<filterCount;++i) {
        const auto status=filterInfos[i]->filter->getAnalysisStatus();
        if(status)return status;
    }
    return 0;
}

bool FilterConfiguration::hasAnalysisClones() const noexcept
{
    for(unsigned i=0;i<filterCount;++i)if(filterInfos[i]->filter->isAnalysisClone())return true;
    return false;
}

double FilterConfiguration::getAnalysisCpuMilliseconds() const noexcept
{
    double milliseconds=0;
    for(unsigned i=0;i<filterCount;++i)milliseconds+=filterInfos[i]->filter->getAnalysisCpuMilliseconds();
    return milliseconds;
}

FilterConfiguration::~FilterConfiguration()
{
	MemoryHelper::free(currentSamples2);
	MemoryHelper::free(currentSamples);

	for (size_t i = 0; i < allChannelCount; i++)
		MemoryHelper::free(allSamples2[i]);
	MemoryHelper::free(allSamples2);

	for (size_t i = 0; i < allChannelCount; i++)
		MemoryHelper::free(allSamples[i]);
	MemoryHelper::free(allSamples);

	for (size_t i = 0; i < filterCount; i++)
	{
		filterInfos[i]->filter->~IFilter();
		MemoryHelper::free(filterInfos[i]->filter);
		if (filterInfos[i]->inChannels != NULL)
			MemoryHelper::free(filterInfos[i]->inChannels);
		if (filterInfos[i]->outChannels != NULL)
			MemoryHelper::free(filterInfos[i]->outChannels);
		MemoryHelper::free(filterInfos[i]);
	}
	MemoryHelper::free(filterInfos);
}

#pragma AVRT_CODE_BEGIN
void FilterConfiguration::read(double* input, unsigned frameCount)
{
#define DEINTERLEAVE_MACRO(ccount)\
	{\
		for (size_t c = 0; c < ccount; c++)\
		{\
			double* sampleChannel = allSamples[c];\
			double* i2 = input + c;\
			for (size_t i = 0; i < frameCount; i++)\
			{\
				sampleChannel[i] = i2[i * ccount];\
			}\
		}\
	}

	switch (realChannelCount)
	{
	case 1:
		DEINTERLEAVE_MACRO(1)
		break;
	case 2:
		DEINTERLEAVE_MACRO(2)
		break;
	case 6:
		DEINTERLEAVE_MACRO(6)
		break;
	case 8:
		DEINTERLEAVE_MACRO(8)
		break;
	default:
		DEINTERLEAVE_MACRO(realChannelCount)
	}
}

void FilterConfiguration::read(double** input, unsigned frameCount)
{
	for (unsigned c = 0; c < realChannelCount; c++)
		memcpy(allSamples[c], input[c], frameCount * sizeof(double));
}

void FilterConfiguration::process(unsigned frameCount)
{
    std::fill(channelLatencies.begin(),channelLatencies.end(),0);
	for (unsigned c = realChannelCount; c < allChannelCount; c++)
		memset(allSamples[c], 0, frameCount * sizeof(double));

	// for real mono input and >= stereo output, upmix to stereo as the Windows audio system would do automatically if no APO was present
	if (realChannelCount == 1 && outputChannelCount >= 2)
		memcpy(allSamples[1], allSamples[0], frameCount * sizeof(double));

	for (size_t i = 0; i < filterCount; i++)
	{
		FilterInfo* filterInfo = filterInfos[i];
		for (size_t j = 0; j < filterInfo->inChannelCount; j++)
			currentSamples[j] = allSamples[filterInfo->inChannels[j]];
		if (filterInfo->inPlace)
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				currentSamples2[j] = allSamples[filterInfo->outChannels[j]];
		}
		else
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				currentSamples2[j] = allSamples2[filterInfo->outChannels[j]];
		}

		filterInfo->filter->process(currentSamples2, currentSamples, frameCount);
        const Resolved& channels=resolvedChannels[i];
        unsigned inputLatency=0;
        for(size_t j=0;j<channels.in.count;++j)
            inputLatency=(std::max)(inputLatency,channelLatencies[channels.in.channels[j]]);
        const auto latency=inputLatency+filterInfo->filter->getLatencySamples();
        for(size_t j=0;j<channels.out.count;++j)channelLatencies[channels.out.channels[j]]=latency;

		if (!filterInfo->inPlace)
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				swap(allSamples[filterInfo->outChannels[j]], allSamples2[filterInfo->outChannels[j]]);
			swap(currentSamples, currentSamples2);
		}
	}
    nativeLatency=0;
    for(unsigned c=0;c<outputChannelCount;++c)nativeLatency=(std::max)(nativeLatency,channelLatencies[c]);
    alignment.capture(allSamples,frameCount);
    unsigned target=(std::max)(targetLatency,nativeLatency);
    // After a transition, return to this graph's own latency with the same
    // 10 ms crossfade. Without this, the extra delay of an earlier graph
    // (for example a buffered plug-in) stays until the engine restarts.
    if(releasePending && alignment.settled()) {target=nativeLatency;releasePending=false;}
    // Outside a transition, follow a filter whose latency went down (a
    // buffered plug-in stepping its transport back down, or a plug-in that
    // reports less latency), one crossfade at a time.
    else if(!transitionHeld && nativeLatency<targetLatency && alignment.settled()) target=nativeLatency;
    alignOutput(target,frameCount);
}

void FilterConfiguration::releaseTransitionLatency() noexcept {
    transitionHeld=false;
    if(filterCount==0) {
        // Empty graphs are bypassed, so their output is never delayed.
        targetLatency=0;alignment.snap(0,channelLatencies.data());
    } else if(targetLatency>nativeLatency) releasePending=true;
}

void FilterConfiguration::alignOutput(unsigned target,unsigned frames) {
    targetLatency=target;
    if(alignment.setTarget(target,channelLatencies.data()))alignment.render(allSamples);
    else for(unsigned c=0;c<outputChannelCount;++c)memset(allSamples[c],0,frames*sizeof(double));
}

unsigned FilterConfiguration::doTransition(FilterConfiguration* nextConfig, unsigned frameCount, unsigned transitionCounter, unsigned transitionLength)
{
    // New asynchronous filters must have delivered valid wet samples (or
    // reached their explicit failed/dry state), not just elapsed input frames.
    //
    // A graph whose plug-in never becomes ready must not hold the transition
    // open forever: both graphs would keep running (only the current one is
    // heard) and the configuration loader would wait indefinitely. After a
    // bounded number of blocked frames the switch completes from whatever the
    // new graph outputs.
    bool gatesBlocked=false;
    for(unsigned i=0;i<nextConfig->filterCount;++i)
        if(!nextConfig->filterInfos[i]->filter->isReadyForTransition()){gatesBlocked=true;break;}
    transitionHeld=nextConfig->transitionHeld=true;
    const unsigned commonLatency=(std::max)((std::max)(targetLatency,nextConfig->targetLatency),(std::max)(nativeLatency,nextConfig->nativeLatency));
    if(targetLatency!=commonLatency)alignOutput(commonLatency,frameCount);
    if(nextConfig->targetLatency!=commonLatency)nextConfig->alignOutput(commonLatency,frameCount);
    // Continue warming the new graph while the current graph supplies audio.
    if(!gatesBlocked)
    {
        if(!alignment.settled() || !nextConfig->alignment.settled() ||
           nextConfig->alignment.processedFrames()<std::uint64_t(commonLatency)+warmupMargin)gatesBlocked=true;
    }
    if(gatesBlocked)
    {
        transitionStallFrames+=frameCount;
        if(transitionStallFrames<stallFrameBudget)return transitionCounter;
        transitionStallFrames=0;
        transitionCounter=transitionLength; // force completion on this block
    }
    else transitionStallFrames=0;
	double** currentSamples = allSamples;
	double** nextSamples = nextConfig->allSamples;

	for (unsigned f = 0; f < frameCount; f++)
	{
		double factor = 0.5f * (1.0f - cos(transitionCounter * (double)M_PI / transitionLength));
		if (transitionCounter >= transitionLength)
			factor = 1.0f;

		for (unsigned c = 0; c < outputChannelCount; c++)
			currentSamples[c][f] = currentSamples[c][f] * (1 - factor) + nextSamples[c][f] * factor;

		transitionCounter++;
	}

	return transitionCounter;
}

void FilterConfiguration::write(double* output, unsigned frameCount)
{
#define INTERLEAVE_MACRO(ccount)\
	for (size_t c = 0; c < ccount; c++)\
	{\
		double* sampleChannel = allSamples[c];\
		double* o2 = output + c;\
		for (unsigned i = 0; i < frameCount; i++)\
		{\
			o2[i * ccount] = sampleChannel[i];\
		}\
	}

	switch (outputChannelCount)
	{
	case 1:
		INTERLEAVE_MACRO(1)
		break;
	case 2:
		INTERLEAVE_MACRO(2)
		break;
	case 6:
		INTERLEAVE_MACRO(6)
		break;
	case 8:
		INTERLEAVE_MACRO(8)
		break;
	default:
		INTERLEAVE_MACRO(outputChannelCount)
	}
}

void FilterConfiguration::write(double** output, unsigned frameCount)
{
	for (unsigned i = 0; i < outputChannelCount; i++)
		memcpy(output[i], allSamples[i], frameCount * sizeof(double));
}
#pragma AVRT_CODE_END

bool FilterConfiguration::isEmpty()
{
	return filterCount == 0;
}
