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
#include <unwind.h>

namespace
{
// the return addresses of the stack, and where this function is, so that they can be looked up in
// the program's symbols (address - printed base + llvm-nm value of qrxTerminate)
_Unwind_Reason_Code backtraceStep(struct _Unwind_Context* ctx, void* n)
{
    if (++*static_cast<int*>(n) > 40) {
        return _URC_END_OF_STACK;
    }
    fprintf(stderr, "PawCAD:   at %p\n", reinterpret_cast<void*>(_Unwind_GetIP(ctx)));
    return _URC_NO_REASON;
}

void qrxTerminate();
void printBacktrace()
{
    int n = 0;
    fprintf(stderr, "PawCAD: backtrace (qrxTerminate at %p)\n", reinterpret_cast<void*>(&qrxTerminate));
    _Unwind_Backtrace(backtraceStep, &n);
}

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
    printBacktrace();
    abort();
}
struct Early
{
    Early()
    {
        std::set_terminate(qrxTerminate);
        // QRX_FC_ANCHOR: where the program's .text lies, before any other static object is built
        // (for a crash in a static initializer: tools/armithlon/aros-qrx/qrxbt.py-style naming)
        if (getenv("QRX_FC_ANCHOR")) {
            fprintf(stderr, "QRXBT anchor %p (qrxTerminate)\n", reinterpret_cast<void*>(&qrxTerminate));
            fflush(stderr);
        }
    }
};
Early early __attribute__((init_priority(101)));
}  // namespace
