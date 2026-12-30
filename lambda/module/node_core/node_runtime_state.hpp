#pragma once

#include "../../js/js_runtime_state.hpp"
#include <limits.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

// CommonJS metadata is semantic Node module state. A nested require observes
// its own parent stack, but unrelated JS realms must never share the stack.
struct JsCjsState {
    RootVector module_stack = {};
};

struct JsCommonJsCompileCacheState {
    char* directory = NULL;
    bool enabled = false;
    bool disabled = false;
    bool reported = false;
};

enum JsPermissionGrantFlags : uint8_t {
    JS_PERMISSION_GRANT_READ = 1 << 0,
    JS_PERMISSION_GRANT_WRITE = 1 << 1,
    JS_PERMISSION_GRANT_WILDCARD_ALL = 1 << 2,
    JS_PERMISSION_GRANT_WILDCARD_PREFIX = 1 << 3,
    JS_PERMISSION_GRANT_DIRECTORY = 1 << 4,
};

typedef struct JsPermissionGrant {
    char* path;
    uint8_t flags;
} JsPermissionGrant;

// Permission flags and grants are Node launch-policy state. One dynamic row
// may grant read and write access, so policy does not duplicate each path.
struct JsPermissionPolicy {
    bool initialized = false;
    bool enabled = false;
    bool child_process = false;
    bool net = false;
    bool inspector = false;
    bool addon = false;
    bool wasi = false;
    ArrayList* grants = NULL;
};
