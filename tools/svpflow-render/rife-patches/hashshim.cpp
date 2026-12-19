// libc++ from newer NDKs exports std::__hash_memory; NDK 28's libc++ only has the inline hasher.
#include <functional>
#include <cstddef>
namespace std { inline namespace __ndk1 {
[[gnu::visibility("default")]] size_t __hash_memory(const void* p, size_t n) noexcept { return __murmur2_or_cityhash<size_t>()(p, n); }
} }
