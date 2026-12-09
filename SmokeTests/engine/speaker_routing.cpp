#include "outproc/SpeakerRouting.h"
#include <iostream>
#include <stdexcept>

using namespace EqApoSpeakers;
static void check(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
static double gain(const std::vector<Route>& routes,unsigned source,unsigned target){
    double sum=0;for(const auto& r:routes)if(r.source==source && r.target==target)sum+=r.gain;return sum;
}
static bool reaches(const std::vector<Route>& routes,unsigned target){
    for(const auto& r:routes)if(r.target==target)return true;return false;
}
int main(){
    try {
        std::vector<Route> routes;
        // RetroSurround 4.1 (L R LFE Ls Rs) on a 5.1 device: by index the
        // right surround landed in the rear left and the rear right was silent.
        const auto quadLfe=L|R|Lfe|Ls|Rs;
        check(upmixRoutes(quadLfe,5,6,routes),"4.1 on 5.1 is routed");
        check(gain(routes,0,0)==1 && gain(routes,1,1)==1,"front pair");
        check(gain(routes,2,3)==1,"LFE to the LFE speaker");
        check(gain(routes,3,4)==1 && gain(routes,4,5)==1,"surround pair to rear left and rear right");
        check(!reaches(routes,2),"no centre in 4.1");
        check(upmixRoutes(quadLfe,5,8,routes) && gain(routes,3,4)==1 && gain(routes,4,5)==1 && !reaches(routes,6) && !reaches(routes,7),"4.1 on 7.1 uses the rear pair");
        check(upmixRoutes(quadLfe,5,4,routes) && gain(routes,3,2)==1 && gain(routes,4,3)==1 && routes.size()==4,"4.1 on quad drops only the LFE");
        // 5.1 and 7.1 in the plug-in's own order equal the device order.
        const auto five=L|R|C|Lfe|Ls|Rs,seven=five|Sl|Sr;
        check(upmixRoutes(five,6,6,routes) && routes.size()==6,"5.1 identity");
        for(unsigned c=0;c<6;++c)check(gain(routes,c,c)==1,"5.1 identity routes");
        check(upmixRoutes(seven,8,8,routes) && routes.size()==8,"7.1 identity");
        for(unsigned c=0;c<8;++c)check(gain(routes,c,c)==1,"7.1 identity routes");
        // 7.1 on a 5.1 device: the side pair folds into the rear pair.
        check(upmixRoutes(seven,8,6,routes) && gain(routes,6,4)==1 && gain(routes,7,5)==1,"side pair folds into rear pair");
        // 6.1 (L R C LFE Cs Sl Sr): centre surround split over the rear pair.
        const auto six=L|R|C|Lfe|Cs|Sl|Sr;
        check(upmixRoutes(six,7,8,routes),"6.1 on 7.1 is routed");
        check(gain(routes,4,4)>.7 && gain(routes,4,5)>.7 && gain(routes,5,6)==1 && gain(routes,6,7)==1,"6.1 centre surround and side pair");
        // 7.1 panorama (L Lc C Rc R Sl Sr LFE) on 7.1: wide fronts between front and centre.
        const auto panorama=L|R|C|Lfe|Lc|Rc|Sl|Sr;
        check(upmixRoutes(panorama,8,8,routes) && gain(routes,4,0)>.7 && gain(routes,4,2)>.7 && gain(routes,6,6)==1 && gain(routes,7,7)==1 && !reaches(routes,4) && !reaches(routes,5),"panorama on 7.1");
        // Unsupported: stereo devices, odd counts, unknown speakers, inconsistent counts.
        check(!upmixRoutes(five,6,2,routes) && routes.empty(),"stereo device keeps index mapping");
        check(!upmixRoutes(five,6,5,routes),"5-channel device keeps index mapping");
        check(!upmixRoutes(five|(1ull<<12),7,8,routes),"unknown speaker keeps index mapping");
        check(!upmixRoutes(five,5,6,routes),"arrangement must match the output count");
        std::cout<<"PASS speaker routing 4.1 / 5.1 / 6.1 / 7.1 / panorama / fallbacks\n";return 0;
    }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
}
