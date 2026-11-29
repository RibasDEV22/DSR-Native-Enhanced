#include "hle/save_slot_observer.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace dsr::hle::fs;
int main(){
    constexpr uint64_t a=0x200,b=a+kSlotBytes,sys=b+kSlotBytes;
    std::vector<unsigned char> disk(sys+0x1000,0);
    auto put=[&](size_t o,uint32_t n){for(int i=0;i<4;i++)disk[o+i]=(n>>(8*i))&255;};
    std::memcpy(disk.data(),"BND4",4);put(0x0c,2);put(0x50,a);put(0x70,b);
    auto layout=DecodeSlotLayout(disk.data(),disk.size(),disk.size());
    assert(layout.count==2);
    auto read=[&](uint64_t off,void* p,size_t n){if(off+n>disk.size())return false;std::memcpy(p,disk.data()+off,n);return true;};
    auto next=disk;next[b+5]=42;
    assert(ChangedSlot(layout,0,next.data(),next.size(),read)==2);
    assert(ChangedSlot(layout,b+5,next.data()+b+5,1,read)==2);
    assert(ChangedSlot(layout,0,disk.data(),disk.size(),read)==0);
    next[a+3]=9;
    assert(ChangedSlot(layout,0,next.data(),next.size(),read)==-1);
    assert(ChangedSlot(layout,sys,next.data()+sys,16,read)==0);
    assert(FullReadSlot(layout,b,kSlotBytes)==2);
    assert(FullReadSlot(layout,0,disk.size())==0);
    assert(FullReadSlot(layout,a,16)==0);
    put(0x70,a+1);
    assert(DecodeSlotLayout(disk.data(),disk.size(),disk.size()).count==0);
    std::cout<<"save slot observer tests passed\n";
}
