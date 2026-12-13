// Standalone measurement of the actual fingerprint implementation; not a
// replacement hash and not a CI timing gate. See the paired-SHA review receipt.
#include "djmeta/normalizer.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <string_view>
#include <vector>
namespace {
bool count_allocations=false;
std::size_t allocation_calls=0;
}
#if defined(_MSC_VER)
#define DJMETA_BENCH_NOINLINE __declspec(noinline)
#else
#define DJMETA_BENCH_NOINLINE __attribute__((noinline))
#endif
DJMETA_BENCH_NOINLINE void* operator new(std::size_t size) {
    if(count_allocations) ++allocation_calls;
    if(void* result=std::malloc(size?size:1)) return result;
    throw std::bad_alloc{};
}
DJMETA_BENCH_NOINLINE void operator delete(void* value) noexcept {std::free(value);}
DJMETA_BENCH_NOINLINE void operator delete(void* value,std::size_t) noexcept {std::free(value);}
int main(int argc,char** argv) {
    std::vector<djmeta::MetadataDocument> documents;
    for(int i=0;i<4096;++i) {
        documents.push_back({{{"TITLE",{"Track "+std::to_string(i)+" (Extended Mix)"}},
            {"ARTIST",{"Artist "+std::to_string(i%37),"Guest "+std::to_string(i%11)}},
            {"ALBUM",{"Collection "+std::to_string(i%91)}},{"GENRE",{"House","Deep House"}},
            {"COMMENT",{std::string(128,'x')+std::to_string(i)}},{"DATE",{"2026"}},
            {"BPM",{"124"}},{"REPLAYGAIN_TRACK_GAIN",{"-6.00 dB"}}}});
    }
    if(argc==2 && std::string_view(argv[1])=="--dump") {
        for(const auto& doc:documents) std::cout<<djmeta::fingerprint(doc)<<'\n';
        return 0;
    }
    std::uint64_t checksum=0;
    for(int pass=0;pass<2;++pass)
        for(const auto& doc:documents) checksum+=djmeta::fingerprint(doc).front();
    allocation_calls=0;
    const auto start=std::chrono::steady_clock::now();
    count_allocations=true;
    for(int pass=0;pass<4;++pass)
        for(const auto& doc:documents) {
            const auto hash=djmeta::fingerprint(doc);
            for(unsigned char c:hash) checksum=checksum*131u+c;
        }
    count_allocations=false;
    const auto nanoseconds=std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-start).count();
    std::cout<<"{\"hashes\":16384,\"allocations\":"<<allocation_calls
             <<",\"nanoseconds\":"<<nanoseconds<<",\"checksum\":"<<checksum<<"}\n";
}
