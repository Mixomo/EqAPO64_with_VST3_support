#include "outproc/BrokerStreamScope.h"
#include <iostream>
#include <stdexcept>

static void check(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
int main(){
    try {
        EqApoBroker::StreamScope scope;
        scope.beginGeneration();const auto first=scope.instanceFor(L"module",L"format");scope.endGeneration();
        check(!first.empty(),"initial identity");
        scope.beginGeneration();const auto active=scope.instanceFor(L"module",L"format");scope.endGeneration();
        check(active!=first,"adjacent active generations must remain independent");
        for(unsigned edit=0;edit<12;++edit){scope.beginGeneration();scope.markBypassed(L"module");scope.endGeneration();}
        scope.beginGeneration();const auto retained=scope.instanceFor(L"module",L"format");scope.endGeneration();
        check(retained==active,"configuration churn during bypass must preserve worker identity");
        scope.beginGeneration();const auto next=scope.instanceFor(L"module",L"format");
        scope.markBypassed(L"module");scope.endGeneration();
        check(next!=retained,"commented duplicate must not make an active generation reusable");
        scope.beginGeneration();const auto independent=scope.instanceFor(L"module",L"format");scope.endGeneration();
        check(independent!=next,"active identity survives duplicate-row marking");
        scope.beginGeneration();scope.markBypassed(L"module");scope.endGeneration();
        scope.beginGeneration();const auto changed=scope.instanceFor(L"module",L"different-format");scope.endGeneration();
        check(changed!=independent,"incompatible format must not reuse retired worker");
        scope.beginGeneration();scope.endGeneration();
        scope.beginGeneration();const auto recreated=scope.instanceFor(L"module",L"different-format");scope.endGeneration();
        check(recreated!=changed,"removed modules must release retained identity");
        // Consecutive saves with the row active: generation N reuses the worker
        // of N-2 (its graph is freed before N loads), never the one of N-1, so
        // a burst of saves keeps two workers per row instead of one per save.
        EqApoBroker::StreamScope churn;std::wstring ids[8];
        for(auto& id:ids){churn.beginGeneration();id=churn.instanceFor(L"row",L"format");churn.endGeneration();}
        for(unsigned i=1;i<8;++i)check(ids[i]!=ids[i-1],"adjacent generations must use different workers");
        for(unsigned i=2;i<8;++i)check(ids[i]==ids[i-2],"a save must reuse the worker from two saves back");
        churn.beginGeneration();const auto other=churn.instanceFor(L"row",L"other-plugin");churn.endGeneration();
        check(other!=ids[6] && other!=ids[7],"a different plug-in must not reuse either worker");
        churn.beginGeneration();const auto back=churn.instanceFor(L"row",L"format");churn.endGeneration();
        check(back==ids[7] && back!=other,"switching back reuses the matching worker from two saves back");
        // A closed stream parks its worker ids; the next engine of the same
        // device and stage adopts them once, only for a matching plug-in.
        std::wstring parkedId;
        {EqApoBroker::StreamScope closing;closing.beginGeneration();parkedId=closing.instanceFor(L"row",L"format");closing.endGeneration();closing.park(L"device|post|out");}
        EqApoBroker::StreamScope resumed;resumed.adopt(L"device|post|out");
        resumed.beginGeneration();const auto reclaimed=resumed.instanceFor(L"row",L"format");resumed.endGeneration();
        check(reclaimed==parkedId,"a resumed stream reclaims the worker its closed stream left");
        EqApoBroker::StreamScope second;second.adopt(L"device|post|out");
        second.beginGeneration();check(second.instanceFor(L"row",L"format")!=parkedId,"parked workers are adopted by one engine only");second.endGeneration();
        {EqApoBroker::StreamScope closing;closing.beginGeneration();parkedId=closing.instanceFor(L"row",L"format");closing.endGeneration();closing.park(L"device|pre|out");}
        EqApoBroker::StreamScope otherStage;otherStage.adopt(L"device|post|out");
        otherStage.beginGeneration();check(otherStage.instanceFor(L"row",L"format")!=parkedId,"another stage must not adopt the workers");otherStage.endGeneration();
        EqApoBroker::StreamScope otherPlugin;otherPlugin.adopt(L"device|pre|out");
        otherPlugin.beginGeneration();check(otherPlugin.instanceFor(L"row",L"other-plugin")!=parkedId,"a different plug-in must not adopt the worker");otherPlugin.endGeneration();
        // Re-initializing an engine frees its graphs: the next one reclaims.
        EqApoBroker::StreamScope reinit;reinit.beginGeneration();const auto before=reinit.instanceFor(L"row",L"format");reinit.endGeneration();
        reinit.reclaimAll();reinit.beginGeneration();check(reinit.instanceFor(L"row",L"format")==before,"re-initialize reclaims the idle worker");reinit.endGeneration();
        std::cout<<"PASS bypass churn / adjacent active isolation / incompatible format / removal / save churn alternation / stream resume parking\n";return 0;
    }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
}
