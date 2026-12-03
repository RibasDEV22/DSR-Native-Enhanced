#include "runtime/world_registry.h"
#include "runtime/world_reconcile.h"
#include <cassert>
#include <vector>
int main(){
    using namespace dsr::world_registry;
    const Row object{1011318,-1,kObjectOnly,-1,0,4,1000,1000};
    assert(Valid(object));
    auto bad=object;bad.flag=1;assert(!Valid(bad));
    bad=object;bad.state=3;assert(!Valid(bad));
    bad=object;bad.event=12;assert(!Valid(bad));
    bad=object;bad.elapsed=1001;assert(!Valid(bad));
    std::vector<Row> rows;
    for(int i=0;i<int(kMaxRows);++i){auto r=object;r.entity+=i;rows.push_back(r);}
    auto words=Encode(0x0a010000,rows);
    assert(words.size()==2+kMaxRows*kWords);
    uint32_t map=0;std::vector<Row> decoded;
    assert(Decode(words.data(),words.size(),map,decoded));
    assert(map==0x0a010000&&decoded.size()==kMaxRows);
    assert(!Decode(words.data(),words.size()-1,map,decoded));
    rows[1]=rows[0];words=Encode(0x0a010000,rows);
    assert(!Decode(words.data(),words.size(),map,decoded));
    rows.push_back(object);assert(Encode(0x0a010000,rows).empty());
    assert(Unique({object,object}).empty());
    // Reproduce the observed 1011312 group. Equal semantic fields but
    // distinct native activation indices and states must survive encoding.
    std::vector<Row> door;
    for(int i=23;i<=26;++i)door.push_back({1011312,0,1,61010512,i<25?0:4,1,-1,-1,i,1});
    auto unique=Unique(door);assert(unique.size()==4);
    auto snapshot=Encode(0x0a010000,unique);
    assert(Decode(snapshot.data(),snapshot.size(),map,decoded)&&decoded.size()==4);
    auto other=decoded;other[0].flagState=0;other[1].state=4;
    auto result=dsr::world_reconcile::Compare(other,decoded);
    assert(result.matched==4&&result.flag==1&&result.logical==1&&result.unknownVisual==4);
    other.erase(other.begin()+2);
    assert(dsr::world_reconcile::Compare(other,decoded).missing==1);
    auto invalid=door[0];invalid.activation=-1;assert(!Valid(invalid));
    invalid=door[0];invalid.flagState=2;assert(!Valid(invalid));
}
