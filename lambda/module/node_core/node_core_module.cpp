#include "../../jube/jube_registry.h"
#include "node_path.hpp"
#include "node_buffer.hpp"
#include "node_util.hpp"
#include "node_constants.hpp"
#include "node_os.hpp"
#include "node_perf_hooks.hpp"
#include "node_process.hpp"
#include "node_querystring.hpp"
#include "node_readline.hpp"
#include "node_punycode.hpp"
#include "node_string_decoder.hpp"
#include "node_timers.hpp"
#include "node_tty.hpp"
#include "node_v8.hpp"
#include "node_workers.hpp"

#include <cstring>

static const JubeHostAPI* node_core_host = NULL;
struct NodeCoreSessionState { void* session; };
static NodeCoreSessionState* node_core_state(void) {
    return (NodeCoreSessionState*)jube_node_current_module_state(JUBE_NODE_MODULE_STATE_CORE);
}
// Namespace resolution can run while a new JS context is being bootstrapped,
// before node-core's attach hook has published its context-owned state.
#define node_core_session (node_core_state() ? node_core_state()->session : NULL)

static void node_core_session_set(void* session) {
    NodeCoreSessionState* state = node_core_state();
    if (state) state->session = session;
}

static Item node_core_path_namespace(void) {
    return node_path_namespace();
}

static Item node_core_path_win32_namespace(void) {
    return node_path_win32_namespace();
}

static Item node_core_string_decoder_namespace(void) {
    return node_string_decoder_namespace();
}

static Item node_core_querystring_namespace(void) {
    return node_querystring_namespace();
}

static Item node_core_os_namespace(void) {
    return node_os_namespace();
}

static Item node_core_punycode_namespace(void) {
    return node_punycode_namespace();
}

static Item node_core_timers_promises_namespace(void) {
    return node_timers_promises_namespace();
}

static Item node_core_timers_namespace(void) {
    return node_timers_namespace();
}

static Item node_core_constants_namespace(void) {
    return node_constants_namespace();
}

static Item node_core_v8_namespace(void) { return node_v8_namespace(); }
static Item node_core_perf_hooks_namespace(void) { return node_perf_hooks_namespace(); }
static Item node_core_workers_namespace(void) { return node_workers_namespace(); }
static Item node_core_tty_namespace(void) { return node_tty_namespace(); }

static Item node_core_host_namespace(const char* specifier) {
    if (!node_core_host || !node_core_session || !node_core_host->node ||
            !node_core_host->node->runtime ||
            !node_core_host->node->runtime->resolve_host_namespace || !specifier) {
        return ItemNull;
    }
    Item module_namespace = ItemNull;
    if (node_core_host->node->runtime->resolve_host_namespace(node_core_session, specifier,
            &module_namespace) != 0) {
        return ItemNull;
    }
    return module_namespace;
}

static Item node_core_url_namespace(void) {
    // URL constructors also back the global URL surface, so the host owns one
    // identity-stable primitive while this descriptor controls Node exposure.
    return node_core_host_namespace("url");
}

static Item node_core_events_namespace(void) {
    // Readline emits through the host EventEmitter primitive; resolving this
    // namespace through the same service prevents a second event-class copy.
    return node_core_host_namespace("events");
}

static Item node_core_module_namespace(void) {
    // require() and compile-cache state are runtime-owned, so module stays a
    // host service while node-core owns its public Node specifier.
    return node_core_host_namespace("module");
}

static Item node_core_buffer_namespace(void) {
    return node_buffer_namespace();
}

static Item node_core_namespace_property(Item namespace_item, const char* property) {
    if (!node_core_host || !node_core_host->value || !node_core_host->value->property_get ||
            !property || namespace_item.item == 0 || !node_core_host->node ||
            !node_core_host->node->roots || !node_core_host->node->roots->root_frame_begin ||
            !node_core_host->node->roots->root_frame_take_slot ||
            !node_core_host->node->roots->root_frame_end) {
        return ItemNull;
    }
    JubeRootFrame frame = {};
    if (!node_core_host->node->roots->root_frame_begin(&frame, 2)) return ItemNull;
    uint64_t* namespace_root = node_core_host->node->roots->root_frame_take_slot(&frame);
    uint64_t* key_root = node_core_host->node->roots->root_frame_take_slot(&frame);
    if (!namespace_root || !key_root) {
        node_core_host->node->roots->root_frame_end(&frame);
        return ItemNull;
    }
    *namespace_root = namespace_item.item;
    Item key = node_core_host->value->string_from_utf8_n(property, strlen(property));
    *key_root = key.item;
    // Property-key creation may compact both operands before the lookup.
    Item result = node_core_host->value->property_get(
        (Item){.item = *namespace_root}, (Item){.item = *key_root});
    node_core_host->node->roots->root_frame_end(&frame);
    return result;
}

static Item node_core_util_namespace(void) { return node_util_namespace(); }
static Item node_core_util_types_namespace(void) {
    return node_core_namespace_property(node_util_namespace(), "types");
}
static Item node_core_inherits_namespace(void) {
    return node_core_namespace_property(node_util_namespace(), "inherits");
}

static Item node_core_readline_namespace(void) {
    return node_readline_namespace();
}

static Item node_core_readline_promises_namespace(void) {
    return node_readline_promises_namespace();
}

static Item node_core_global_namespace(const char* name) {
    if (!node_core_host || !node_core_session || !node_core_host->node ||
            !node_core_host->node->runtime || !node_core_host->node->roots ||
            !node_core_host->node->runtime->session_is_live ||
            !node_core_host->node->runtime->session_is_live(node_core_session) ||
            !node_core_host->value || !node_core_host->value->string_from_utf8_n ||
            !node_core_host->script || !node_core_host->script->global_property) {
        return ItemNull;
    }
    JubeRootFrame frame = {};
    if (!node_core_host->node->roots->root_frame_begin(&frame, 1)) return ItemNull;
    uint64_t* key_root = node_core_host->node->roots->root_frame_take_slot(&frame);
    if (!key_root) {
        node_core_host->node->roots->root_frame_end(&frame);
        return ItemNull;
    }
    Item key = node_core_host->value->string_from_utf8_n(name, strlen(name));
    *key_root = key.item;
    // Key creation can compact the heap; read through the opaque root slot
    // before the property lookup observes the global object.
    key = (Item){.item = *key_root};
    Item result = node_core_host->script->global_property(key);
    node_core_host->node->roots->root_frame_end(&frame);
    return result;
}

static Item node_core_console_namespace(void) {
    return node_core_global_namespace("console");
}

static Item node_core_process_namespace(void) {
    if (!node_core_host || !node_core_session || !node_core_host->node ||
            !node_core_host->node->runtime || !node_core_host->node->runtime->session_process) {
        return ItemNull;
    }
    return node_core_host->node->runtime->session_process(node_core_session);
}

static Item node_core_os_global(void* session) {
    (void)session;
    return node_core_os_namespace();
}

static Item node_core_buffer_global(void* session) {
    (void)session;
    // The Buffer global exists only while the node-core profile is active.
    Item buffer_namespace = node_buffer_namespace();
    if (!node_core_host || !node_core_host->value || !node_core_host->value->property_get ||
            buffer_namespace.item == 0) {
        return ItemNull;
    }
    JubeRootFrame frame = {};
    if (!node_core_host->node || !node_core_host->node->roots ||
            !node_core_host->node->roots->root_frame_begin ||
            !node_core_host->node->roots->root_frame_take_slot ||
            !node_core_host->node->roots->root_frame_end ||
            !node_core_host->node->roots->root_frame_begin(&frame, 2)) return ItemNull;
    uint64_t* namespace_root = node_core_host->node->roots->root_frame_take_slot(&frame);
    uint64_t* key_root = node_core_host->node->roots->root_frame_take_slot(&frame);
    if (!namespace_root || !key_root) {
        node_core_host->node->roots->root_frame_end(&frame);
        return ItemNull;
    }
    *namespace_root = buffer_namespace.item;
    Item key = node_core_host->value->string_from_utf8_n("Buffer", 6);
    *key_root = key.item;
    // Constructing the key can compact the namespace before property lookup.
    Item result = node_core_host->value->property_get(
        (Item){.item = *namespace_root}, (Item){.item = *key_root});
    node_core_host->node->roots->root_frame_end(&frame);
    return result;
}

static const JubeGlobalDef node_core_globals[] = {
    {"os", JUBE_GLOBAL_NODE_ONLY, node_core_os_global},
    {"Buffer", JUBE_GLOBAL_NODE_ONLY, node_core_buffer_global},
};

static const char* const node_core_path_specifiers[] = {
    "path",
    "path/posix",
};

static const char* const node_core_path_win32_specifiers[] = {
    "path/win32",
};

static const char* const node_core_string_decoder_specifiers[] = {
    "string_decoder",
};

static const char* const node_core_querystring_specifiers[] = {
    "querystring",
};

static const char* const node_core_os_specifiers[] = {
    "os",
};

static const char* const node_core_url_specifiers[] = {
    "url",
};

static const char* const node_core_events_specifiers[] = {
    "events",
};

static const char* const node_core_punycode_specifiers[] = {
    "punycode",
};

static const char* const node_core_console_specifiers[] = {
    "console",
};

static const char* const node_core_process_specifiers[] = {
    "process",
};

static const char* const node_core_timers_promises_specifiers[] = {
    "timers/promises",
};

static const char* const node_core_timers_specifiers[] = {
    "timers",
};

static const char* const node_core_constants_specifiers[] = {
    "constants",
};
static const char* const node_core_v8_specifiers[] = { "v8" };
static const char* const node_core_perf_hooks_specifiers[] = { "perf_hooks" };
static const char* const node_core_workers_specifiers[] = { "worker_threads" };
static const char* const node_core_tty_specifiers[] = { "tty" };
static const char* const node_core_module_specifiers[] = { "module" };
static const char* const node_core_readline_specifiers[] = { "readline" };
static const char* const node_core_readline_promises_specifiers[] = { "readline/promises" };
static const char* const node_core_buffer_specifiers[] = { "buffer" };
static const char* const node_core_util_specifiers[] = { "util", "sys" };
static const char* const node_core_util_types_specifiers[] = { "util/types" };
static const char* const node_core_inherits_specifiers[] = { "inherits" };

static const JubeNamespaceDef node_core_namespaces[] = {
    {node_core_path_specifiers, 2, node_core_path_namespace, NULL, 0},
    {node_core_path_win32_specifiers, 1, node_core_path_win32_namespace, NULL, 0},
    {node_core_string_decoder_specifiers, 1, node_core_string_decoder_namespace, NULL, 0},
    {node_core_querystring_specifiers, 1, node_core_querystring_namespace, NULL, 0},
    {node_core_os_specifiers, 1, node_core_os_namespace, NULL, 0},
    {node_core_url_specifiers, 1, node_core_url_namespace, NULL, 0},
    {node_core_events_specifiers, 1, node_core_events_namespace, NULL, 0},
    {node_core_punycode_specifiers, 1, node_core_punycode_namespace, NULL, 0},
    {node_core_console_specifiers, 1, node_core_console_namespace, NULL, 0},
    {node_core_process_specifiers, 1, node_core_process_namespace, NULL, 0},
    {node_core_timers_promises_specifiers, 1, node_core_timers_promises_namespace, NULL, 0},
    {node_core_timers_specifiers, 1, node_core_timers_namespace, NULL, 0},
    {node_core_constants_specifiers, 1, node_core_constants_namespace, NULL, 0},
    {node_core_v8_specifiers, 1, node_core_v8_namespace, NULL, 0},
    {node_core_perf_hooks_specifiers, 1, node_core_perf_hooks_namespace, NULL, 0},
    {node_core_workers_specifiers, 1, node_core_workers_namespace, NULL, 0},
    {node_core_tty_specifiers, 1, node_core_tty_namespace, NULL, 0},
    {node_core_module_specifiers, 1, node_core_module_namespace, NULL, 0},
    {node_core_readline_specifiers, 1, node_core_readline_namespace, NULL, 0},
    {node_core_readline_promises_specifiers, 1, node_core_readline_promises_namespace, NULL, 0},
    {node_core_buffer_specifiers, 1, node_core_buffer_namespace, NULL, 0},
    {node_core_util_specifiers, 2, node_core_util_namespace, NULL, 0},
    {node_core_util_types_specifiers, 1, node_core_util_types_namespace, NULL, 0},
    {node_core_inherits_specifiers, 1, node_core_inherits_namespace, NULL, 0},
};

static const JubeModuleRequirements node_core_requirements = {
    sizeof(JubeModuleRequirements),
    JUBE_HOST_API_VERSION,
    (uint32_t)(offsetof(JubeHostAPI, node) + sizeof(((JubeHostAPI*)NULL)->node)),
    0,
    JUBE_HOST_CAP_NODE_RUNTIME,
    JUBE_HOST_SERVICE_API_VERSION,
    sizeof(JubeHostNodeAPI),
    sizeof(JubeHostValueAPI),
    sizeof(JubeHostScriptAPI),
    sizeof(JubeHostRootAPI),
};

static int node_core_init(const JubeHostAPI* host) {
    if (!host || !host->node || !host->node->runtime ||
            !host->node->runtime->resolve_host_namespace ||
            !host->node->runtime->session_process || !host->node->roots ||
            !host->node->roots->root_frame_begin || !host->node->roots->root_frame_take_slot ||
            !host->node->roots->root_frame_end || !host->value ||
            !host->value->string_from_utf8_n || !host->script ||
            !host->script->global_property) {
        return -1;
    }
    node_core_host = host;
    if (node_path_init(host) != 0) return -1;
    if (node_string_decoder_init(host) != 0) {
        node_path_shutdown();
        return -1;
    }
    if (node_querystring_init(host) != 0) {
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_os_init(host) != 0) {
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_punycode_init(host) != 0) {
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_timers_init(host) != 0) {
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_constants_init(host) != 0) {
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_v8_init(host) != 0) {
        node_constants_shutdown();
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_perf_hooks_init(host) != 0) {
        node_v8_shutdown();
        node_constants_shutdown();
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_workers_init(host) != 0) {
        node_perf_hooks_shutdown();
        node_v8_shutdown();
        node_constants_shutdown();
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_tty_init(host) != 0) {
        node_workers_shutdown();
        node_perf_hooks_shutdown();
        node_v8_shutdown();
        node_constants_shutdown();
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_process_init(host) != 0) {
        node_tty_shutdown();
        node_workers_shutdown();
        node_perf_hooks_shutdown();
        node_v8_shutdown();
        node_constants_shutdown();
        node_timers_shutdown();
        node_punycode_shutdown();
        node_os_shutdown();
        node_querystring_shutdown();
        node_string_decoder_shutdown();
        node_path_shutdown();
        return -1;
    }
    if (node_readline_init(host) != 0) return -1;
    return 0;
}

static void node_core_shutdown(void) {
    node_readline_shutdown();
    node_process_shutdown();
    node_tty_shutdown();
    node_workers_shutdown();
    node_perf_hooks_shutdown();
    node_v8_shutdown();
    node_constants_shutdown();
    node_timers_shutdown();
    node_punycode_shutdown();
    node_os_shutdown();
    node_querystring_shutdown();
    node_string_decoder_shutdown();
    node_path_shutdown();
    node_core_host = NULL;
}

static void node_core_runtime_attach(void* session) {
    if (!node_core_host || !node_core_host->node || !node_core_host->node->runtime ||
            !node_core_host->node->runtime->session_is_live ||
            !node_core_host->node->runtime->session_is_live(session)) {
        return;
    }
    if (!jube_node_session_module_state_get(session, JUBE_NODE_MODULE_STATE_CORE,
            sizeof(NodeCoreSessionState))) return;
    node_core_session_set(session);
    node_path_runtime_attach(session);
    node_string_decoder_runtime_attach(session);
    node_querystring_runtime_attach(session);
    node_os_runtime_attach(session);
    node_punycode_runtime_attach(session);
    node_timers_runtime_attach(session);
    node_constants_runtime_attach(session);
    node_v8_runtime_attach(session);
    node_perf_hooks_runtime_attach(session);
    node_workers_runtime_attach(session);
    node_tty_runtime_attach(session);
    node_process_runtime_attach(session);
    node_readline_runtime_attach(session);
    // Activate util's formatter hook before console output can observe the
    // Node profile; minimal never attaches node-core and uses the hook's
    // deliberate generic formatter fallback.
    (void)node_core_util_namespace();
}

static void node_core_runtime_reset(void* session) {
    if (session != node_core_session) return;
    // The path bridge keeps no module-owned Item cache; host path reset owns it.
    node_path_runtime_reset(session);
    node_string_decoder_runtime_reset(session);
    node_querystring_runtime_reset(session);
    node_os_runtime_reset(session);
    node_punycode_runtime_reset(session);
    node_timers_runtime_reset(session);
    node_constants_runtime_reset(session);
    node_v8_runtime_reset(session);
    node_perf_hooks_runtime_reset(session);
    node_workers_runtime_reset(session);
    node_tty_runtime_reset(session);
    node_process_runtime_reset(session);
    node_readline_runtime_reset(session);
}

static void node_core_runtime_detach(void* session) {
    node_readline_runtime_detach(session);
    node_path_runtime_detach(session);
    node_string_decoder_runtime_detach(session);
    node_querystring_runtime_detach(session);
    node_os_runtime_detach(session);
    node_punycode_runtime_detach(session);
    node_timers_runtime_detach(session);
    node_constants_runtime_detach(session);
    node_v8_runtime_detach(session);
    node_perf_hooks_runtime_detach(session);
    node_workers_runtime_detach(session);
    node_tty_runtime_detach(session);
    node_process_runtime_detach(session);
    if (session == node_core_session) node_core_session_set(NULL);
}

static const JubeModuleDef node_core_module = {
    JUBE_ABI_VERSION,
    sizeof(JubeModuleDef),
    "node-core",
    "0.1.0",
    "Node compatibility core namespace bridge",
    NULL,
    0,
    NULL,
    0,
    node_core_namespaces,
    // derive both counts from the tables: a hand-kept literal drifted to 58
    // against 57 rows and made the loader read one entry past the array.
    sizeof(node_core_namespaces) / sizeof(node_core_namespaces[0]),
    node_core_init,
    node_core_shutdown,
    NULL,
    NULL,
    0,
    NULL,
    NULL,
    &node_core_requirements,
    node_core_globals,
    sizeof(node_core_globals) / sizeof(node_core_globals[0]),
    node_core_runtime_attach,
    node_core_runtime_reset,
    node_core_runtime_detach,
};

#if !defined(LAMBDA_NODE_CORE_DYNAMIC_MODULE)
extern "C" void node_core_jube_register_static(void) {
    jube_register_static_module(&node_core_module);
}
#endif

extern "C" const JubeModuleDef* node_core_jube_module(void) {
    return &node_core_module;
}

// Dynamic module images use the generic loader entry; the static executable
// calls node_core_jube_register_static instead and never resolves this name.
#if defined(LAMBDA_NODE_CORE_DYNAMIC_MODULE)
extern "C" JUBE_MODULE_EXPORT const JubeModuleDef* jube_module(void) {
    return node_core_jube_module();
}
#endif
