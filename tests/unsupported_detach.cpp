#include <cerrno>

extern "C" int __wrap_pthread_detach(unsigned long) {
    return ENOSYS;
}
