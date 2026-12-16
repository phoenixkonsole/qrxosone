// QRX OS One 64: std::random_device for libc++ on AROS 64, which is built without one
// (_LIBCPP_HAS_RANDOM_DEVICE 0: no /dev/urandom). Numbers come from the host's entropy through the
// board (arc4random_buf of libqrxaroscompat). PawSlic3 includes this header before every C++ file
// (-include in pkgs/slic3r-prusa.sh); PrusaSlicer seeds its RNGs and makes object IDs with it.
#ifndef QRX_RANDOM_DEVICE_HPP
#define QRX_RANDOM_DEVICE_HPP
#ifdef __cplusplus
#include <random>
// tools/freecad/qrx/include-c++/random (PawCAD, on the include path before libc++) defines the same class
// and QRX_RANDOM_DEVICE: then this header adds nothing
#if defined(_LIBCPP_VERSION) && !_LIBCPP_HAS_RANDOM_DEVICE && !defined(QRX_RANDOM_DEVICE)
#define QRX_RANDOM_DEVICE 1
#include <stdlib.h>
#include <string>
extern "C" void arc4random_buf(void *buf, size_t n);
_LIBCPP_BEGIN_NAMESPACE_STD
class random_device {
public:
    using result_type = unsigned int;
    static constexpr result_type min() { return 0u; }
    static constexpr result_type max() { return ~0u; }
    random_device() {}
    explicit random_device(const string&) {}
    random_device(const random_device&) = delete;
    random_device& operator=(const random_device&) = delete;
    result_type operator()() { result_type v; ::arc4random_buf(&v, sizeof v); return v; }
    double entropy() const noexcept { return 32.0; }
};
_LIBCPP_END_NAMESPACE_STD
#endif
#endif
#endif
