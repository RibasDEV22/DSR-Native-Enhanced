#include "runtime/world_registry.h"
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
}
