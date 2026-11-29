// Linked into PawCAD's programs before everything else (qrx/staticpy/relink.sh). AROS has no
// debugger or core dumps: an exception nobody catches is printed with its message and the place
// FreeCAD's exceptions record, also one thrown by a static initializer before main().
// FreeCAD's modules are linked in, so their static objects are built at program start, not when
// Python imports the module as with shared libraries.
#include <Base/Exception.h>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <typeinfo>

namespace
{
void qrxTerminate()
{
    try {
        if (std::current_exception()) {
            throw;
        }
    }
    catch (const Base::Exception& e) {
        fprintf(stderr, "PawCAD: uncaught %s: %s (%s:%d %s)\n", typeid(e).name(), e.what(),
                e.getFile().c_str(), e.getLine(), e.getFunction().c_str());
    }
    catch (const std::exception& e) {
        fprintf(stderr, "PawCAD: uncaught %s: %s\n", typeid(e).name(), e.what());
    }
    catch (...) {
        fprintf(stderr, "PawCAD: uncaught exception\n");
    }
    abort();
}
struct Early
{
    Early() { std::set_terminate(qrxTerminate); }
};
Early early __attribute__((init_priority(101)));
}  // namespace
