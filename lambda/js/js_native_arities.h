#pragma once

// shared by native declarations and definitions. Constructor installation
// only needs 0–2 arguments, while native factories support all fixed widths.
#define JS_NATIVE_CONSTRUCTOR_INSTALL_ARITIES(M) M(0) M(1) M(2)
#define JS_NATIVE_FIXED_ARITIES(M) \
    M(0) JS_NATIVE_REST_ARITIES(M)
#define JS_NATIVE_REST_ARITIES(M) \
    M(1) M(2) M(3) M(4) M(5) M(6) M(7) M(8)
