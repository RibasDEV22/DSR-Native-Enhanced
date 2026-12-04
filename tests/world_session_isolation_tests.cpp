#include "runtime/world_session_isolation.h"
#include "runtime/world_registry.h"
#include <cassert>
int main(){
    using namespace dsr::world_isolation;
    Banks b{0x1000,0x3000,0x1000,0x1000};
    assert(b.Valid());assert(b.Classify(0x1100,0x80)==Region::Personal);
    assert(b.Classify(0x3100,0x80)==Region::Temporary);
    assert(b.Classify(0x1ff0,0x80)==Region::Invalid);
    assert(b.Classify(0x4000,1)==Region::Invalid);
    assert(b.Classify(UINTPTR_MAX,2)==Region::Invalid);
    Banks overlap{0x1000,0x1800,0x1000,0x1000};assert(!overlap.Valid());
    assert(!NativeWorldWritesAuthorized());
    using namespace dsr::world_registry;
    auto empty=Encode(0x0a010000,{});uint32_t map=0;std::vector<Row> rows;
    assert(empty.size()==2&&Decode(empty.data(),empty.size(),map,rows)&&rows.empty());
    SessionOverlay overlay;
    auto now=SessionOverlay::Clock::now();
    Row row{1011318,-1,kObjectOnly,-1,0,4,-1,-1};
    assert(overlay.Install(map,{row},now));
    assert(overlay.Fresh(map,now)&&!overlay.Fresh(map+1,now));
    assert(!overlay.Fresh(map,now+std::chrono::seconds(5)));
    assert(MatchingSample(empty,now,map,now+std::chrono::milliseconds(499)));
    assert(!MatchingSample(empty,now,map,now+std::chrono::milliseconds(500)));
    assert(!MatchingSample(empty,now,map+1,now));
    assert(!MatchingSample({},now,map,now));
    assert(overlay.RefreshIfSame(map,{row},now+std::chrono::seconds(1)));
    assert(overlay.Fresh(map,now+std::chrono::seconds(5)));
    auto changed=row;changed.animation=3;
    assert(!overlay.RefreshIfSame(map,{changed},now+std::chrono::seconds(2)));
    assert(!overlay.RefreshIfSame(map+1,{row},now+std::chrono::seconds(2)));
    assert(!overlay.Install(map,{row,row},now));
    assert(overlay.rows.size()==1);
    overlay.Clear();assert(!overlay.Fresh(map,now)&&overlay.rows.empty());
}
