#include "runtime/ground_items/ground_item_policy.h"
#include <cassert>
#include <limits>
using namespace dsr::ground_items;
int main(){
    Drop d{};d.position={1,2,3,1};d.radius=1;d.count=1;d.items[0]={0x400001f4,0xffffffff,10,0};
    auto p=Encode(d);Drop x{};assert(Decode(p.data(),x));assert(SameContent(d,x));
    assert(Balanced(x,{4,0,0,0,0,0},{6,0,0,0,0,0}));
    assert(!Balanced(x,{4,0,0,0,0,0},{7,0,0,0,0,0}));
    p[9]=0;assert(!Decode(p.data(),x));p=Encode(d);p[7]=0x30000000;assert(!Decode(p.data(),x));
    p=Encode(d);p[0]=std::bit_cast<int32_t>(std::numeric_limits<float>::quiet_NaN());assert(!Decode(p.data(),x));
}
