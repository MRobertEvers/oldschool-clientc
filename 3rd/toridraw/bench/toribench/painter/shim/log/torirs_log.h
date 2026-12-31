#ifndef TORIBENCH_SHIM_TORIRS_LOG_H
#define TORIBENCH_SHIM_TORIRS_LOG_H

/* What the benchmark's copy of the world painter needs of src/log/torirs_log.h.
 * Errors print; developer narration is parsed and never evaluated. */

#include <stdio.h>

#define TORIRS_LOG_ENABLED 0
#define TORIRS_ERR(...) fprintf(stderr, __VA_ARGS__)
#define TORIRS_REPORT(...) fprintf(stderr, __VA_ARGS__)
#define TORIRS_LOG(...)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( 0 )                                                                                    \
            fprintf(stderr, __VA_ARGS__);                                                          \
    } while( 0 )

#endif
