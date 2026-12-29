#pragma once
#include "lambda/lambda.h"

// JS exports called from Lambda's interpreter and generated MIR (D7.4.2).
#ifdef __cplusplus
extern "C" {
#endif
Item js_call_export_into(Function* function, Item* args, int arg_count,
                         uint64_t* result_home);
Item js_call_export_0_into(Function* function, uint64_t* result_home);
Item js_call_export_1_into(Function* function, Item a, uint64_t* result_home);
Item js_call_export_2_into(Function* function, Item a, Item b, uint64_t* result_home);
Item js_call_export_3_into(Function* function, Item a, Item b, Item c,
                           uint64_t* result_home);
Item js_call_export_4_into(Function* function, Item a, Item b, Item c, Item d,
                           uint64_t* result_home);
Item js_call_export_5_into(Function* function, Item a, Item b, Item c, Item d,
                           Item e, uint64_t* result_home);
Item js_call_export_6_into(Function* function, Item a, Item b, Item c, Item d,
                           Item e, Item f, uint64_t* result_home);
Item js_call_export_7_into(Function* function, Item a, Item b, Item c, Item d,
                           Item e, Item f, Item g, uint64_t* result_home);
Item js_call_export_8_into(Function* function, Item a, Item b, Item c, Item d,
                           Item e, Item f, Item g, Item h, uint64_t* result_home);

typedef struct JsProxyData {
    uint64_t target;   // [[ProxyTarget]] — Item stored as uint64_t for C/C++ header compat
    uint64_t handler;  // [[ProxyHandler]] — Item stored as uint64_t for C/C++ header compat
    uint64_t private_slots; // engine-private slots attached to the Proxy object itself
    bool callable;     // immutable [[Call]] capability copied from the target
    bool constructable; // immutable [[Construct]] capability copied from the target
    bool revoked;      // true after Proxy.revocable().revoke() called
} JsProxyData;

// Check if an Item is a Proxy
bool js_is_proxy(Item obj);
// Get proxy data (returns NULL if not a proxy)
JsProxyData* js_get_proxy_data(Item obj);
bool js_array_runtime_items_release(Array* owner);
bool js_array_immortal_props_store(Array* owner, Map* props);
void js_array_runtime_items_cleanup_all(void);
void js_array_immortal_props_cleanup_all(void);

// Only JS knows the layouts of these optional native payloads (D6.3.3).
typedef struct gc_heap gc_heap_t;
typedef struct gc_native_seen gc_native_seen_t;
void js_async_frame_map_gc_trace(Map* map, gc_heap_t* gc);
void js_function_gc_destroy(void* data);
void js_weak_map_gc_trace(Map* map, gc_heap_t* gc);
void js_weak_map_heap_destroy(Map* map);
void js_regex_map_heap_destroy(Map* map, gc_native_seen_t* seen_native);
void js_async_frame_map_heap_destroy(Map* map);
int js_function_gc_trace(void* data, gc_heap_t* gc);
int js_function_gc_compact(void* data, gc_heap_t* gc);
#ifdef __cplusplus
}
#endif
