#include "outproc/AsyncAudioClient.h"
#include "helpers/GraphAlignment.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
#include <stdexcept>

static std::atomic<bool> watch{false};
static std::atomic<unsigned long long> allocations{0};
void* operator new(std::size_t n) { if(watch) ++allocations; if(auto p=std::malloc(n)) return p; throw std::bad_alloc(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p,std::size_t) noexcept { std::free(p); }
void operator delete[](void* p,std::size_t) noexcept { std::free(p); }
static void check(bool condition,const char* message) { if(!condition) throw std::runtime_error(message); }

static void testTimeline(unsigned channels,unsigned rate,unsigned quantum,unsigned pluginLatency) {
    std::size_t bytes=0; check(OutProcAudioSharedMemorySize(channels,quantum,bytes),"mapping size");
    auto* memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64));
    std::memset(memory,0,bytes);
    auto* shared=new(memory) OutProcAudioHeader();
    shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;
    shared->channelCount=channels;shared->maxFrames=quantum;shared->pluginLatency=pluginLatency;
    shared->ready=1;
    OutProcInitializeSlots(shared);
    for(unsigned i=0;i<4;++i) check(reinterpret_cast<std::uintptr_t>(OutProcSlot(shared,i))%64==0,"slot alignment");
    EqApoAsync::AudioClient client;client.prepare(channels,quantum,rate);
    std::vector<std::vector<double>> in(channels,std::vector<double>(quantum)),out=in;
    std::vector<double*> ip(channels),op(channels);
    for(unsigned c=0;c<channels;++c) {ip[c]=in[c].data();op[c]=out[c].data();}
    std::vector<std::vector<double>> hostHistory(channels,std::vector<double>(pluginLatency+1,0));
    std::uint64_t hostPosition=0,position=0;unsigned callbacks=0;
    unsigned blocks[]={32,64,128,256,480,512,960,17,1};
    const auto initialAllocations=allocations.load();
    watch=true;
    for(unsigned cycle=0;cycle<800;++cycle) {
        const unsigned frames=std::min(quantum,blocks[cycle%9]);
        for(unsigned c=0;c<channels;++c) for(unsigned f=0;f<frames;++f) in[c][f]=0.25*std::sin((position+f)*0.003+c*0.1);
        // Missing/dead host for 60 callbacks, then recovery without callback allocations.
        const bool alive=cycle<500 || cycle>=560;
        client.process(op.data(),ip.data(),frames,shared);
        if(cycle==0)check(!client.readyForTransition(),"empty pipeline must not start graph crossfade");
        if(cycle>100 && cycle<490)check(client.readyForTransition(),"valid steady wet must allow graph crossfade");
        if(cycle==550)check(!client.readyForTransition(),"lost host must not masquerade as warmed wet");
        for(unsigned c=0;c<channels;++c) for(unsigned f=0;f<frames;++f) {
            check(std::isfinite(out[c][f]),"NaN/Inf");
            const auto at=position+f;
            if(cycle>100 && cycle<490) {
                // Irregular fragments (down to 17 and 1 frames) keep the
                // conservative two-quantum timeline.
                check(client.effectiveLatency()==2*quantum+pluginLatency,"irregular callbacks keep two quanta");
                const auto delayed=at-client.effectiveLatency();
                const double expected=0.125*std::sin(delayed*0.003+c*0.1);
                check(std::abs(out[c][f]-expected)<1e-10,"sample timeline / latency alignment");
            }
        }
        position+=frames;
        if(alive) for(unsigned n=0;n<4;++n) {
            OutProcAudioSlot* slot=nullptr;
            for(unsigned i=0;i<4;++i) { auto* q=OutProcSlot(shared,i); if(q->state.load()==SLOT_INPUT && (!slot || q->sequence<slot->sequence)) slot=q; }
            if(!slot) break;
            slot->state.store(SLOT_PROCESSING);
            for(unsigned f=0;f<quantum;++f,++hostPosition) for(unsigned c=0;c<channels;++c) {
                const double value=OutProcSlotInput(slot)[std::size_t(c)*quantum+f];
                auto& history=hostHistory[c]; history[hostPosition%history.size()]=value;
                OutProcSlotOutput(shared,slot)[std::size_t(c)*quantum+f]=hostPosition>=pluginLatency ? 0.5*history[(hostPosition-pluginLatency)%history.size()] : 0;
            }
            slot->status=OUTPROC_AUDIO_STATUS_OK;slot->state.store(SLOT_OUTPUT);
        }
        ++callbacks;
    }
    shared->lastError.store(4);
    for(unsigned n=0;n<rate/100/quantum+2;++n)client.process(op.data(),ip.data(),quantum,shared);
    check(client.readyForTransition(),"quarantined aligned dry must allow bounded graph completion");
    watch=false;
    check(allocations==initialAllocations,"steady-state heap allocation");
    check(shared->overruns>0,"dead host saturation must be counted");
    _aligned_free(memory);
    std::cout<<"PASS timeline channels="<<channels<<" rate="<<rate<<" quantum="<<quantum<<" plugin="<<pluginLatency<<" callbacks="<<callbacks<<" allocations=0\n";
}
static void testGraphAlignment() {
    GraphAlignment first,second;first.prepare(2,48000,480,48000);second.prepare(2,48000,480,48000);
    double a[2][480]{},b[2][480]{};double* ap[]={a[0],a[1]};double* bp[]={b[0],b[1]};
    unsigned latencyA[]={0,0},latencyB[]={257,257};
    unsigned long long position=0;
    const auto before=allocations.load();watch=true;
    for(unsigned block=0;block<80;++block) {
        for(unsigned f=0;f<480;++f)for(unsigned c=0;c<2;++c) {
            a[c][f]=std::sin((position+f)*0.003+c);
            b[c][f]=position+f>=257?std::sin((position+f-257)*0.003+c):0;
        }
        first.capture(ap,480);second.capture(bp,480);
        check(first.setTarget(257,latencyA) && second.setTarget(257,latencyB),"graph latency bound");
        first.render(ap);second.render(bp);
        if(block>2)for(unsigned c=0;c<2;++c)for(unsigned f=0;f<480;++f)
            check(std::abs(a[c][f]-b[c][f])<1e-12,"graphs must align before crossfade");
        position+=480;
    }
    watch=false;check(before==allocations,"graph alignment allocated in callback");
    std::cout<<"PASS graph alignment latency=257 allocations=0\n";
}
// Uniform callbacks: the worker answers within one callback period, so the
// timeline is 2*quantum-callback. A late answer while wet raises it by one
// callback (never above 2*quantum) and the output realigns without glitches
// reaching the wet path.
static void testAdaptivePipeline(unsigned rate,unsigned quantum,unsigned callback) {
    std::size_t bytes=0; check(OutProcAudioSharedMemorySize(2,quantum,bytes),"mapping size");
    auto* memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64));
    std::memset(memory,0,bytes);
    auto* shared=new(memory) OutProcAudioHeader();
    shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;
    shared->channelCount=2;shared->maxFrames=quantum;shared->ready=1;
    OutProcInitializeSlots(shared);
    EqApoAsync::AudioClient client;client.prepare(2,quantum,rate);
    std::vector<std::vector<double>> in(2,std::vector<double>(callback)),out=in;
    double* ip[]={in[0].data(),in[1].data()};double* op[]={out[0].data(),out[1].data()};
    auto serve=[&]() {
        for(unsigned n=0;n<4;++n) {
            OutProcAudioSlot* slot=nullptr;
            for(unsigned i=0;i<4;++i) { auto* q=OutProcSlot(shared,i); if(q->state.load()==SLOT_INPUT && (!slot || q->sequence<slot->sequence)) slot=q; }
            if(!slot) break;
            for(unsigned f=0;f<std::size_t(2)*quantum;++f) OutProcSlotOutput(shared,slot)[f]=0.5*OutProcSlotInput(slot)[f];
            slot->status=OUTPROC_AUDIO_STATUS_OK;slot->state.store(SLOT_OUTPUT);
        }
    };
    const unsigned low=2*quantum-callback;
    std::uint64_t position=0;unsigned lateAt=0;bool late=false;
    const unsigned cycles=(rate/callback)*3;
    for(unsigned cycle=0;cycle<cycles;++cycle) {
        for(unsigned c=0;c<2;++c) for(unsigned f=0;f<callback;++f) in[c][f]=0.25*std::sin((position+f)*0.003+c*0.1);
        client.process(op,ip,callback,shared);
        if(cycle==0)check(client.effectiveLatency()==low,"uniform callbacks select the short timeline");
        const unsigned latency=client.effectiveLatency();
        const bool settled=cycle>rate/callback && (!late || cycle>lateAt+rate/callback);
        if(settled) for(unsigned c=0;c<2;++c) for(unsigned f=0;f<callback;++f) {
            const auto at=position+f;
            check(std::abs(out[c][f]-0.125*std::sin((at-latency)*0.003+c*0.1))<1e-10,"short timeline alignment");
        }
        position+=callback;
        // One stall while steadily wet: answer past the whole slack.
        const bool stall=!late && cycle==rate/callback+5;
        if(stall){late=true;lateAt=cycle;continue;}
        if(late && cycle<lateAt+2*quantum/callback+1)continue;
        serve();
    }
    check(late && client.effectiveLatency()>low && client.effectiveLatency()<=2*quantum,"late block raises the timeline");
    _aligned_free(memory);
    std::cout<<"PASS adaptive pipeline rate="<<rate<<" quantum="<<quantum<<" callback="<<callback<<" low="<<low<<" final="<<client.effectiveLatency()<<"\n";
}
// After a late block raised the timeline, blocks that keep arriving a
// callback early step it back down to where it started: at a quiet moment
// when there is one, otherwise after twice the window. Stalls right after each
// step down make the next one wait longer, so the timeline stops bouncing.
static void testPipelineRecovery(unsigned rate,unsigned quantum,unsigned callback,bool quiet,bool relapse) {
    std::size_t bytes=0; check(OutProcAudioSharedMemorySize(2,quantum,bytes),"mapping size");
    auto* memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64));
    std::memset(memory,0,bytes);
    auto* shared=new(memory) OutProcAudioHeader();
    shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;
    shared->channelCount=2;shared->maxFrames=quantum;shared->ready=1;
    OutProcInitializeSlots(shared);
    EqApoAsync::AudioClient client;client.prepare(2,quantum,rate,4);
    const std::uint64_t window=rate*2;client.setLowerWindow(window);
    std::vector<std::vector<double>> in(2,std::vector<double>(callback)),out=in;
    double* ip[]={in[0].data(),in[1].data()};double* op[]={out[0].data(),out[1].data()};
    auto serve=[&]() {
        for(unsigned n=0;n<4;++n) {
            OutProcAudioSlot* slot=nullptr;
            for(unsigned i=0;i<4;++i) { auto* q=OutProcSlot(shared,i); if(q->state.load()==SLOT_INPUT && (!slot || q->sequence<slot->sequence)) slot=q; }
            if(!slot) break;
            for(unsigned f=0;f<std::size_t(2)*quantum;++f) OutProcSlotOutput(shared,slot)[f]=0.5*OutProcSlotInput(slot)[f];
            slot->status=OUTPROC_AUDIO_STATUS_OK;slot->state.store(SLOT_OUTPUT);
        }
    };
    const unsigned low=2*quantum-callback,perSecond=rate/callback;
    const unsigned cycles=perSecond*(relapse ? 120 : 12);
    std::uint64_t position=0;unsigned stallUntil=0,stalls=0,lowerings=0,raised=0,lastChange=0,loweredAt=0;
    unsigned previous=low;
    for(unsigned cycle=0;cycle<cycles;++cycle) {
        // Quiet stretch 3-4 s after the stall, inside the first window.
        const bool silent=quiet && cycle>=perSecond*4 && cycle<perSecond*5;
        for(unsigned c=0;c<2;++c) for(unsigned f=0;f<callback;++f) in[c][f]=silent ? 0.0 : 0.25*std::sin((position+f)*0.003+c*0.1);
        client.process(op,ip,callback,shared);
        const unsigned latency=client.effectiveLatency();
        if(latency!=previous) {
            if(latency<previous) {++lowerings;loweredAt=cycle;} else ++raised;
            check(latency>=low && latency<=4*quantum,"timeline stays between start and ceiling");
            previous=latency;lastChange=cycle;
        }
        const bool quietTail=quiet && cycle>=perSecond*4 && cycle<perSecond*5+perSecond/2;
        if(cycle>lastChange+perSecond/2 && cycle>stallUntil+perSecond/2 && cycle>perSecond && !quietTail) for(unsigned c=0;c<2;++c) for(unsigned f=0;f<callback;++f)
            check(std::abs(out[c][f]-0.125*std::sin((position+f-latency)*0.003+c*0.1))<1e-10,"recovered timeline alignment");
        position+=callback;
        // One stall at 1 s; with relapse, one more right after each step down.
        const bool stall=cycle==perSecond || (relapse && lowerings && cycle==loweredAt+perSecond/2 && stalls<=lowerings);
        if(stall){++stalls;stallUntil=cycle+2*quantum/callback+1;continue;}
        if(cycle<stallUntil)continue;
        serve();
    }
    check(raised>=1,"stall raises the timeline");
    if(!relapse) {
        check(client.effectiveLatency()==low && lowerings>=1,"early blocks step the timeline back down");
        const unsigned limit=perSecond+(quiet ? 3*perSecond+perSecond/2 : 2*2*perSecond+perSecond);
        check(loweredAt<=limit,"step down waits for the window (quiet moment first)");
        if(quiet) check(loweredAt>=perSecond*4 && loweredAt<perSecond*5,"quiet moment preferred");
    } else {
        // Windows 2 s, 8 s, 32 s, 128 s: few step downs in two minutes.
        check(lowerings<=4,"relapses back off");
    }
    _aligned_free(memory);
    std::cout<<"PASS pipeline recovery rate="<<rate<<" quantum="<<quantum<<" callback="<<callback<<(quiet?" quiet":"")<<(relapse?" relapse":"")
        <<" low="<<low<<" raised="<<raised<<" lowered="<<lowerings<<" final="<<client.effectiveLatency()<<'\n';
}
// Hybrid zero-latency mode: the wait callback is the worker. While it answers
// inside the callback, output is the wet signal with no transport delay. A
// stretch of unanswered waits plays dry and, after syncMissLimit misses,
// switches permanently to the buffered one-quantum timeline.
struct HybridWorker {
    OutProcAudioHeader* shared=nullptr;unsigned quantum=0,pluginLatency=0;
    bool answer=true;unsigned waits=0;
    std::vector<std::vector<double>> history;std::uint64_t hostPosition=0;
    void serve() {
        for(unsigned n=0;n<4;++n) {
            OutProcAudioSlot* slot=nullptr;
            for(unsigned i=0;i<4;++i) { auto* q=OutProcSlot(shared,i); if(q->state.load()==SLOT_INPUT && (!slot || q->sequence<slot->sequence)) slot=q; }
            if(!slot) break;
            for(unsigned f=0;f<quantum;++f,++hostPosition) for(unsigned c=0;c<2;++c) {
                auto& h=history[c];h[hostPosition%h.size()]=OutProcSlotInput(slot)[std::size_t(c)*quantum+f];
                OutProcSlotOutput(shared,slot)[std::size_t(c)*quantum+f]=hostPosition>=pluginLatency ? 0.5*h[(hostPosition-pluginLatency)%h.size()] : 0;
            }
            slot->status=OUTPROC_AUDIO_STATUS_OK;slot->state.store(SLOT_OUTPUT);
        }
    }
    static void wait(void* context,OutProcAudioSlot*) noexcept {
        auto* self=static_cast<HybridWorker*>(context);++self->waits;
        if(self->answer)self->serve();
    }
};
static void testHybrid(unsigned rate,unsigned quantum,unsigned pluginLatency,bool irregular) {
    std::size_t bytes=0; check(OutProcAudioSharedMemorySize(2,quantum,bytes),"mapping size");
    auto* memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64));
    std::memset(memory,0,bytes);
    auto* shared=new(memory) OutProcAudioHeader();
    shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;
    shared->channelCount=2;shared->maxFrames=quantum;shared->ready=1;shared->pluginLatency=pluginLatency;
    shared->asyncTransport|=OUTPROC_TRANSPORT_SLOT_SIGNAL;
    OutProcInitializeSlots(shared);
    HybridWorker worker;worker.shared=shared;worker.quantum=quantum;worker.pluginLatency=pluginLatency;
    worker.history.assign(2,std::vector<double>(pluginLatency+1,0));
    EqApoAsync::AudioClient client;client.prepare(2,quantum,rate);
    client.enableSync({&worker,&HybridWorker::wait});
    std::vector<std::vector<double>> in(2,std::vector<double>(quantum)),out=in;
    double* ip[]={in[0].data(),in[1].data()};double* op[]={out[0].data(),out[1].data()};
    const unsigned second=rate/quantum,stallAt=2*second;
    std::uint64_t position=0;unsigned stalls=0;
    const auto allocationsBefore=allocations.load();watch=true;
    for(unsigned cycle=0;cycle<5*second;++cycle) {
        const unsigned frames=irregular && cycle==second ? quantum/2 : quantum;
        for(unsigned c=0;c<2;++c) for(unsigned f=0;f<frames;++f) in[c][f]=0.25*std::sin((position+f)*0.003+c*0.1);
        // One unanswered stretch long enough to exceed the miss limit.
        worker.answer=!(cycle>=stallAt && cycle<stallAt+EqApoAsync::AudioClient::syncMissLimit+2);
        client.process(op,ip,frames,shared);
        if(!client.syncActive())worker.serve(); // buffered: worker answers between callbacks
        if(cycle==0)check(irregular || client.effectiveLatency()==pluginLatency,"hybrid starts with zero transport latency");
        const bool settledZero=!irregular && cycle>second/2 && cycle<stallAt;
        const bool settledBuffered=cycle>stallAt+second;
        if(settledZero) check(client.syncActive() && client.transportLatency()==0,"hybrid stays active while answered");
        if(settledBuffered) check(!client.syncActive() && client.syncFellBack(),"repeated misses leave hybrid mode");
        if(settledZero || settledBuffered) for(unsigned c=0;c<2;++c) for(unsigned f=0;f<frames;++f) {
            const auto at=position+f-client.effectiveLatency();
            check(std::abs(out[c][f]-0.125*std::sin(at*0.003+c*0.1))<1e-10,"hybrid wet alignment");
        }
        if(cycle==stallAt+EqApoAsync::AudioClient::syncMissLimit+2)stalls=client.syncMissCount();
        position+=frames;
    }
    watch=false;
    check(allocations==allocationsBefore,"hybrid steady-state heap allocation");
    // The buffered ceiling keeps ~10 ms of slack after a block, even for
    // hybrid blocks far shorter than that (Voicemeeter over ASIO).
    const unsigned tenMs=(rate+99)/100;
    const unsigned ceiling=(std::max)(2*quantum,quantum+(tenMs+quantum-1)/quantum*quantum);
    if(irregular) check(client.transportLatency()==ceiling,"irregular callbacks leave hybrid for the buffered ceiling");
    else check(stalls>=EqApoAsync::AudioClient::syncMissLimit
        && client.transportLatency()==(quantum>=tenMs ? quantum : ceiling),"fallback keeps ~10 ms of slack");
    _aligned_free(memory);
    std::cout<<"PASS hybrid rate="<<rate<<" quantum="<<quantum<<" plugin="<<pluginLatency<<(irregular?" irregular":"")<<" misses="<<client.syncMissCount()
        <<" waits="<<worker.waits<<" final="<<client.effectiveLatency()<<"\n";
}
// A ready worker that never advertises slot signaling (an older broker) must
// not leave hybrid clients waiting or dry: they switch to buffered at once.
static void testHybridOldWorker() {
    const unsigned quantum=480;std::size_t bytes=0; check(OutProcAudioSharedMemorySize(2,quantum,bytes),"mapping size");
    auto* memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64));std::memset(memory,0,bytes);
    auto* shared=new(memory) OutProcAudioHeader();
    shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;shared->channelCount=2;shared->maxFrames=quantum;shared->ready=1;
    OutProcInitializeSlots(shared);
    HybridWorker worker;worker.shared=shared;worker.quantum=quantum;worker.history.assign(2,std::vector<double>(1,0));
    EqApoAsync::AudioClient client;client.prepare(2,quantum,48000);client.enableSync({&worker,&HybridWorker::wait});
    std::vector<double> a(quantum,0.1),b(quantum,0.1),x(quantum),y(quantum);double* ip[]={a.data(),b.data()};double* op[]={x.data(),y.data()};
    for(unsigned cycle=0;cycle<300;++cycle){client.process(op,ip,quantum,shared);worker.serve();}
    check(!client.syncActive() && client.syncFellBack() && worker.waits==0 && client.transportLatency()==quantum,"old worker uses buffered transport without waiting");
    check(client.readyForTransition(),"old worker still serves wet audio");
    _aligned_free(memory);std::cout<<"PASS hybrid falls back for a worker without slot signaling\n";
}
// Chained transport: the head plays its input on unchanged and its worker
// forwards each finished block into the tail's mapping; the tail publishes
// nothing and plays both plug-ins on one transport delay. When the head's
// worker stops forwarding, the tail publishes its own input again and the
// chain degrades to the tail's plug-in alone, without non-finite output.
static void testChain(unsigned rate,unsigned quantum,unsigned headLatency,unsigned tailLatency) {
    auto makeShared=[&](unsigned char*& memory) {
        std::size_t bytes=0; check(OutProcAudioSharedMemorySize(2,quantum,bytes),"mapping size");
        memory=static_cast<unsigned char*>(_aligned_malloc(bytes,64)); std::memset(memory,0,bytes);
        auto* shared=new(memory) OutProcAudioHeader();
        shared->magic=OUTPROC_AUDIO_MAGIC;shared->version=OUTPROC_AUDIO_VERSION;shared->channelCount=2;shared->maxFrames=quantum;shared->ready=1;
        OutProcInitializeSlots(shared);return shared;
    };
    unsigned char *headMemory=nullptr,*tailMemory=nullptr;
    auto* head=makeShared(headMemory);auto* tail=makeShared(tailMemory);
    EqApoAsync::AudioClient headClient,tailClient;
    headClient.prepare(2,quantum,rate);headClient.setChainHead(true);
    tailClient.prepare(2,quantum,rate,4);tailClient.setChainTail(true);
    std::vector<std::vector<double>> headHistory(2,std::vector<double>(headLatency+1,0)),tailHistory(2,std::vector<double>(tailLatency+1,0));
    std::uint64_t headPosition=0,tailPosition=0;
    auto oldest=[](OutProcAudioHeader* shared) {
        OutProcAudioSlot* slot=nullptr;
        for(unsigned i=0;i<4;++i) { auto* q=OutProcSlot(shared,i); if(q->state.load()==SLOT_INPUT && (!slot || q->sequence<slot->sequence)) slot=q; }
        return slot;
    };
    // Head worker: process, then hand the block to the tail as its input.
    auto serveHead=[&]() {
        while(auto* slot=oldest(head)) {
            OutProcAudioSlot* next=nullptr;
            for(unsigned i=0;i<4 && !next;++i) { auto* q=OutProcSlot(tail,i); if(q->state.load()==SLOT_FREE) next=q; }
            check(next!=nullptr,"tail queue full");
            for(unsigned f=0;f<quantum;++f,++headPosition) for(unsigned c=0;c<2;++c) {
                auto& h=headHistory[c];h[headPosition%h.size()]=OutProcSlotInput(slot)[std::size_t(c)*quantum+f];
                OutProcSlotInput(next)[std::size_t(c)*quantum+f]=headPosition>=headLatency ? 0.5*h[(headPosition-headLatency)%h.size()] : 0;
            }
            next->frames=slot->frames;next->sequence=slot->sequence;next->streamSample=slot->streamSample;next->epoch=tail->sessionEpoch.load();
            next->status=OUTPROC_AUDIO_STATUS_OK;next->upstreamLatency=slot->upstreamLatency+headLatency;
            next->state.store(SLOT_INPUT);slot->state.store(SLOT_FREE);
        }
    };
    auto serveTail=[&]() {
        while(auto* slot=oldest(tail)) {
            for(unsigned f=0;f<quantum;++f,++tailPosition) for(unsigned c=0;c<2;++c) {
                auto& h=tailHistory[c];h[tailPosition%h.size()]=OutProcSlotInput(slot)[std::size_t(c)*quantum+f];
                OutProcSlotOutput(tail,slot)[std::size_t(c)*quantum+f]=tailPosition>=tailLatency ? 0.5*h[(tailPosition-tailLatency)%h.size()] : 0;
            }
            tail->pluginLatency.store(tailLatency+slot->upstreamLatency);
            slot->status=OUTPROC_AUDIO_STATUS_OK;slot->state.store(SLOT_OUTPUT);
        }
    };
    std::vector<std::vector<double>> in(2,std::vector<double>(quantum)),mid=in,out=in;
    double* ip[]={in[0].data(),in[1].data()};double* mp[]={mid[0].data(),mid[1].data()};double* op[]={out[0].data(),out[1].data()};
    const unsigned second=rate/quantum,cutAt=3*second;
    std::uint64_t position=0;
    const auto allocationsBefore=allocations.load();watch=true;
    for(unsigned cycle=0;cycle<6*second;++cycle) {
        for(unsigned c=0;c<2;++c) for(unsigned f=0;f<quantum;++f) in[c][f]=0.25*std::sin((position+f)*0.003+c*0.1);
        const bool cut=cycle>=cutAt;
        tailClient.setFeedSelf(cut);
        headClient.process(mp,ip,quantum,head);
        tailClient.process(op,mp,quantum,tail);
        for(unsigned c=0;c<2;++c) for(unsigned f=0;f<quantum;++f) {
            check(mid[c][f]==in[c][f],"chain head plays its input unchanged");
            check(std::isfinite(out[c][f]),"chain NaN/Inf");
        }
        check(headClient.effectiveLatency()==0 && headClient.readyForTransition(),"chain head adds no latency");
        const bool chained=cycle>second && cycle<cutAt,alone=cycle>cutAt+second;
        if(chained) check(tailClient.effectiveLatency()==quantum+headLatency+tailLatency,"chain pays one transport delay");
        if(alone) check(tailClient.effectiveLatency()==quantum+tailLatency,"cut chain keeps the tail's own latency");
        if(chained || alone) for(unsigned c=0;c<2;++c) for(unsigned f=0;f<quantum;++f) {
            const auto at=position+f-tailClient.effectiveLatency();
            const double expected=(chained ? 0.0625 : 0.125)*std::sin(at*0.003+c*0.1);
            check(std::abs(out[c][f]-expected)<1e-10,chained ? "chained wet alignment" : "self-fed tail alignment");
        }
        position+=quantum;
        if(!cut) serveHead(); else for(unsigned i=0;i<4;++i) OutProcSlot(head,i)->state.store(SLOT_FREE);
        serveTail();
    }
    watch=false;
    check(allocations==allocationsBefore,"chain steady-state heap allocation");
    _aligned_free(headMemory);_aligned_free(tailMemory);
    std::cout<<"PASS chain rate="<<rate<<" quantum="<<quantum<<" head="<<headLatency<<" tail="<<tailLatency<<"\n";
}
int main() {
    try {
        testGraphAlignment();
        for(unsigned rate:{44100u,48000u}) for(unsigned latency:{0u,257u}) testChain(rate,(rate+99)/100,latency,latency);
        testChain(48000,128,257,0);
        testHybridOldWorker();
        for(unsigned rate:{44100u,48000u,96000u}) for(unsigned latency:{0u,257u}) testHybrid(rate,(rate+99)/100,latency,false);
        testHybrid(48000,480,0,true);
        for(unsigned latency:{0u,257u}) {testHybrid(48000,128,latency,false);testHybrid(44100,64,latency,false);}
        testHybrid(48000,128,0,true);
        for(unsigned rate:{44100u,48000u,96000u}) {
            const unsigned q=(rate+99)/100;
            testAdaptivePipeline(rate,q,q);
        }
        testAdaptivePipeline(48000,480,240);testAdaptivePipeline(48000,480,120);
        testAdaptivePipeline(48000,512,128);testAdaptivePipeline(44100,448,64);
        for(bool quiet:{false,true}) {testPipelineRecovery(48000,480,480,quiet,false);testPipelineRecovery(48000,480,240,quiet,false);}
        testPipelineRecovery(44100,441,441,false,true);testPipelineRecovery(48000,512,128,false,true);
        for(unsigned rate:{44100u,48000u,96000u}) for(unsigned channels:{1u,2u,6u,8u})
            for(unsigned quantum:{32u,64u,128u,256u,480u,512u,960u}) for(unsigned latency:{0u,257u}) testTimeline(channels,rate,quantum,latency);
        std::cout<<"PASS all realtime timeline contracts\n"; return 0;
    } catch(const std::exception& e) {watch=false;std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
