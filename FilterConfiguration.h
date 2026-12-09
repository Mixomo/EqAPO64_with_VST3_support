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
#include <vector>

#include "IFilter.h"
#include "helpers/GraphAlignment.h"

class FilterEngine;

struct FilterInfo
{
	IFilter* filter;
	bool inPlace;
	size_t* inChannels;
	size_t inChannelCount;
	size_t* outChannels;
	size_t outChannelCount;
};

#pragma AVRT_VTABLES_BEGIN
class FilterConfiguration
{
public:
	FilterConfiguration(FilterEngine* engine, const std::vector<FilterInfo*>& filterInfos, unsigned allChannelCount);
	~FilterConfiguration();

	void read(double* input, unsigned frameCount);
	void read(double** input, unsigned frameCount);
	void process(unsigned frameCount);
	unsigned doTransition(FilterConfiguration* nextConfig, unsigned frameCount, unsigned transitionCounter, unsigned transitionLength);
	void write(double* output, unsigned frameCount);
	void write(double** output, unsigned frameCount);
	double** getOutputSamples() {return allSamples;}
	bool isEmpty();
    // Called once this graph has replaced the previous one. The transition
    // aligned it to the larger of both latencies; release that extra delay.
    void releaseTransitionLatency() noexcept;
    unsigned getAnalysisStatus() const noexcept;
    double getAnalysisCpuMilliseconds() const noexcept;
    bool hasAnalysisClones() const noexcept;

private:
	unsigned realChannelCount;
	unsigned outputChannelCount;
	unsigned allChannelCount;
	double** allSamples;
	double** allSamples2;
	double** currentSamples;
	double** currentSamples2;
	FilterInfo** filterInfos;
	unsigned filterCount;
    GraphAlignment alignment;
    std::vector<unsigned> channelLatencies;
    unsigned targetLatency=0,nativeLatency=0,warmupMargin=0;
    // Frames a crossfade has been blocked by an unready filter. Beyond this
    // budget the transition completes anyway, so a broken plug-in cannot keep
    // two graphs running or wedge the configuration loader.
    unsigned stallFrameBudget=0,transitionStallFrames=0;
    bool releasePending=false;
    // Set while this graph takes part in a transition, which keeps it at the
    // common latency; cleared when it becomes the only graph.
    bool transitionHeld=false;
    void alignOutput(unsigned target,unsigned frames);
    struct ChannelList {const size_t* channels=nullptr;size_t count=0;};
    struct Resolved {ChannelList in,out;};
    // Per filter: the channels it reads and writes (see resolveChannels()).
    std::vector<Resolved> resolvedChannels;
    void resolveChannels();
    void linkVSTChains();
};
#pragma AVRT_VTABLES_END
