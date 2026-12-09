#pragma once
#include <cstdint>
#include <vector>

// Routes the outputs of an up-mixing VST3 plug-in (more outputs than inputs,
// such as a stereo to 4.1/5.1/7.1 decoder) to the device speakers by
// position instead of by channel index. A plug-in's channels follow its
// speaker arrangement (VST3 bit order), a device's follow the Windows
// channel mask, and the two differ as soon as the plug-in leaves out a
// speaker: a 4.1 output (L R LFE Ls Rs) placed by index on a 5.1 device puts
// LFE in the center, the left surround in the LFE, the right surround in the
// rear left, and leaves the rear right silent.
//
// The device layout is the standard one for its channel count (Windows'
// default masks; both 5.1 variants keep their surround pair at 4 and 5).
// Stereo devices keep the index mapping: a plug-in's first two outputs are
// always L and R, so it is already right there.
// Other channel counts, or arrangements with speakers outside the common
// set, return no routes and keep the index-based mapping.
namespace EqApoSpeakers {
struct Route {unsigned source,target;double gain;};

// VST3 speaker bits (pluginterfaces/vst/vstspeaker.h).
constexpr std::uint64_t L=1ull<<0,R=1ull<<1,C=1ull<<2,Lfe=1ull<<3,Ls=1ull<<4,Rs=1ull<<5,
    Lc=1ull<<6,Rc=1ull<<7,Cs=1ull<<8,Sl=1ull<<9,Sr=1ull<<10;
constexpr std::uint64_t known=L|R|C|Lfe|Ls|Rs|Lc|Rc|Cs|Sl|Sr;

enum Role {FL,FR,FC,LFE,BL,BR,SL,SR,RoleCount};

inline bool deviceRoles(unsigned channels,int (&index)[RoleCount]) {
    for(auto& i:index)i=-1;
    switch(channels) {
    case 4: index[FL]=0;index[FR]=1;index[BL]=2;index[BR]=3;return true;
    case 6: index[FL]=0;index[FR]=1;index[FC]=2;index[LFE]=3;index[BL]=4;index[BR]=5;return true;
    case 8: index[FL]=0;index[FR]=1;index[FC]=2;index[LFE]=3;index[BL]=4;index[BR]=5;index[SL]=6;index[SR]=7;return true;
    default: return false;
    }
}

inline bool upmixRoutes(std::uint64_t arrangement,unsigned outputs,unsigned deviceChannels,std::vector<Route>& routes) {
    routes.clear();
    int at[RoleCount];
    if(!arrangement || (arrangement&~known) || !deviceRoles(deviceChannels,at))return false;
    unsigned count=0;for(auto bits=arrangement;bits;bits&=bits-1)++count;
    if(count!=outputs)return false;
    constexpr double half=0.70710678118654752;
    unsigned source=0;
    auto to=[&](Role role,double gain){if(at[role]>=0)routes.push_back({source,unsigned(at[role]),gain});return at[role]>=0;};
    // A pair goes to the first of the given device pairs that exists, and
    // otherwise folds into the front pair.
    auto pair=[&](bool left,Role a,Role b){
        if(to(left?a:Role(a+1),1.0))return;
        if(to(left?b:Role(b+1),1.0))return;
        to(left?FL:FR,half);
    };
    for(unsigned bit=0;bit<64;++bit) {
        const auto speaker=1ull<<bit;
        if(!(arrangement&speaker))continue;
        if(speaker==L)to(FL,1.0);
        else if(speaker==R)to(FR,1.0);
        else if(speaker==C){if(!to(FC,1.0)){to(FL,half);to(FR,half);}}
        else if(speaker==Lfe)to(LFE,1.0); // dropped without an LFE speaker
        else if(speaker==Lc){if(at[FC]>=0){to(FL,half);to(FC,half);}else to(FL,1.0);}
        else if(speaker==Rc){if(at[FC]>=0){to(FR,half);to(FC,half);}else to(FR,1.0);}
        else if(speaker==Ls)pair(true,BL,SL);
        else if(speaker==Rs)pair(false,BL,SL);
        else if(speaker==Sl)pair(true,SL,BL);
        else if(speaker==Sr)pair(false,SL,BL);
        else if(speaker==Cs){
            if(at[BL]>=0){to(BL,half);to(BR,half);}
            else if(at[SL]>=0){to(SL,half);to(SR,half);}
            else {to(FL,half);to(FR,half);}
        }
        ++source;
    }
    return true;
}
}
