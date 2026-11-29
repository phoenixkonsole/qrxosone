/* QRX OS One 64: the AROS SDK's stdint.h has SIZE_MAX but no PTRDIFF_MAX, SIG_ATOMIC_MIN/MAX, WINT_MIN/MAX
 * (C99 7.18.3); HDF5 and others need PTRDIFF_MAX. The compiler knows the values. */
#include_next <stdint.h>
#ifndef PTRDIFF_MAX
# define PTRDIFF_MAX __PTRDIFF_MAX__
# define PTRDIFF_MIN (-__PTRDIFF_MAX__ - 1)
#endif
#ifndef SIG_ATOMIC_MAX
# define SIG_ATOMIC_MAX __SIG_ATOMIC_MAX__
# define SIG_ATOMIC_MIN (-__SIG_ATOMIC_MAX__ - 1)
#endif
#ifndef WINT_MAX
# define WINT_MAX __WINT_MAX__
# define WINT_MIN __WINT_MIN__
#endif
