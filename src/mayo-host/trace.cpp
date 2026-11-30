// Temporary call-trace hooks for diagnosing ABI failures under the real app.
// Built only with -finstrument-functions; omitted from normal builds.

#include <dlfcn.h>
#include <cstdint>
#include <cstdio>
#include <pthread.h>

namespace {

__attribute__((no_instrument_function)) unsigned long offsetOf(void* function) {
    Dl_info info{};
    if (dladdr(function, &info) && info.dli_fbase)
        return static_cast<unsigned long>(reinterpret_cast<uintptr_t>(function) -
                                          reinterpret_cast<uintptr_t>(info.dli_fbase));
    return reinterpret_cast<uintptr_t>(function);
}

}  // namespace

extern "C" __attribute__((no_instrument_function)) void
__cyg_profile_func_enter(void* function, void* caller) {
    std::fprintf(stderr, "MAYO_TRACE enter 0x%lx from 0x%lx thread %lu\n", offsetOf(function),
                 offsetOf(caller), static_cast<unsigned long>(pthread_self()));
}

extern "C" __attribute__((no_instrument_function)) void
__cyg_profile_func_exit(void* function, void* caller) {
    std::fprintf(stderr, "MAYO_TRACE exit  0x%lx from 0x%lx thread %lu\n", offsetOf(function),
                 offsetOf(caller), static_cast<unsigned long>(pthread_self()));
}
