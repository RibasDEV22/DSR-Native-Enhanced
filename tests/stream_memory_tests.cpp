#include "hle/nvn/stream_memory_policy.h"
#include "hle/nvn/tex_disk_cache.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <array>
#include <algorithm>

using namespace dsr::hle::nvn;
int main() {
    std::array<uint8_t, 80> src{}, dst{};
    for (size_t i=0;i<src.size();++i) src[i]=uint8_t(i+1);
    for (size_t n=0;n<=64;++n) {
        dst.fill(0xAA);
        const size_t p=(n+15)&~size_t(15);
        stream_memory::CopyPadded(dst.data(),src.data(),n,p);
        assert(std::equal(src.begin(),src.begin()+n,dst.begin()));
        for(size_t i=n;i<p;++i) assert(dst[i]==0);
        for(size_t i=p;i<dst.size();++i) assert(dst[i]==0xAA);
    }
    stream_memory::TextureLevelCache cache(16);
    cache.Store(1,src.data(),8); cache.Store(2,src.data()+8,8);
    assert(cache.Lookup(1,dst.data(),8));
    cache.Store(3,src.data()+16,8);
    assert(!cache.Lookup(2,dst.data(),8));
    assert(cache.Lookup(1,dst.data(),8));
    assert(cache.Lookup(3,dst.data(),8));
    cache.Store(1,src.data(),16);
    assert(cache.Bytes()==16 && !cache.Lookup(3,dst.data(),8));
    cache.Store(4,src.data(),17); assert(cache.Bytes()==16);
    cache.Clear(); assert(cache.Bytes()==0);
    char dir[]="/tmp/dsr-stream-test-XXXXXX";
    assert(mkdtemp(dir));
    {
        TexDiskCache disk;
        disk.Open(dir,1024*1024);
        uint64_t tag=TexDiskCache::Tag(src.data(),16);
        disk.Store(5,tag,src.data(),16);
        disk.Flush();
        assert(!disk.Lookup(5,tag+1,dst.data(),16,&cache));
        assert(cache.Bytes()==0);
        assert(disk.Lookup(5,tag,dst.data(),16,&cache));
        assert(cache.Bytes()==16);
        dst.fill(0);
        assert(cache.Lookup(5,dst.data(),16));
        assert(std::equal(src.begin(),src.begin()+16,dst.begin()));
    }
    std::filesystem::remove_all(dir);
    std::puts("Streaming memory and disk promotion: PASS");
}
