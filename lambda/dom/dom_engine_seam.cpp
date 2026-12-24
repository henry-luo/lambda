// The weak half of the engine seams declared in dom_engine.h. Each answers the
// "no engine linked" case: absence, zero, or nothing done. RADIANT_INPUT_VALUE_
// TEXT is 0, so the input-kind default reads as a plain text control, which is
// the benign branch at every call site.

#include "dom_engine.h"
#include "dom_graphics.h"
#include "dom_style.h"
#include "dom_host_engine.h"
#include "dom_collection_types.h"
#include "dom_event_host.h"
#include "lambda/input/css/dom_element.hpp"
#include "lib/provider.hpp"

// Native providers belong to the lower runtime; native module registration
// publishes immutable process-lifetime tables without an upward link (D9.1.3).
static const DomCanvasEngineOps* canvas_engine_operations = nullptr;
static const DomWebGlEngineOps* webgl_engine_operations = nullptr;
static const DomStyleEngineOps* style_engine_operations = nullptr;
static const DomHostEngineOps* host_engine_operations = nullptr;
static const DomCollectionHostTypes* collection_host_types = nullptr;
static const DomEventHostOps* event_host_operations = nullptr;

#define DOM_PROVIDER_MEMBER(result, name, parameters) , &Operations::name
extern "C" bool dom_canvas_register_engine(const DomCanvasEngineOps* operations) {
    using Operations = DomCanvasEngineOps;
    return lambda_provider_register(&canvas_engine_operations, operations
        DOM_CANVAS_ENGINE_OPERATIONS(DOM_PROVIDER_MEMBER));
}

extern "C" bool dom_webgl_register_engine(const DomWebGlEngineOps* operations) {
    using Operations = DomWebGlEngineOps;
    return lambda_provider_register(&webgl_engine_operations, operations
        WEBGL_ENGINE_OPERATIONS(DOM_PROVIDER_MEMBER));
}

extern "C" bool dom_style_register_engine(const DomStyleEngineOps* operations) {
    using Operations = DomStyleEngineOps;
    return lambda_provider_register(&style_engine_operations, operations
        DOM_STYLE_ENGINE_OPERATIONS(DOM_PROVIDER_MEMBER));
}
#define DOM_HOST_MEMBER(result, name, parameters, arguments, absence) , &Operations::name
extern "C" bool dom_host_register_engine(const DomHostEngineOps* operations) {
    using Operations = DomHostEngineOps;
    return lambda_provider_register(&host_engine_operations, operations
        DOM_HOST_ENGINE_OPERATIONS(DOM_HOST_MEMBER));
}
#undef DOM_HOST_MEMBER
#define DOM_COLLECTION_MEMBER(name) , &Operations::name
extern "C" bool dom_collection_register_types(const DomCollectionHostTypes* types) {
    using Operations = DomCollectionHostTypes;
    return lambda_provider_register(&collection_host_types, types
        DOM_COLLECTION_HOST_TYPES(DOM_COLLECTION_MEMBER));
}
#undef DOM_COLLECTION_MEMBER
#define DOM_EVENT_MEMBER(result, name, parameters, arguments, absence) , &Operations::name
extern "C" bool dom_event_register_host(const DomEventHostOps* operations) {
    using Operations = DomEventHostOps;
    return lambda_provider_register(&event_host_operations, operations
        DOM_EVENT_HOST_OPERATIONS(DOM_EVENT_MEMBER));
}
#undef DOM_EVENT_MEMBER
#undef DOM_PROVIDER_MEMBER

extern "C" const DomCanvasEngineOps* dom_canvas_engine_ops(void) {
    return lambda_provider_load(&canvas_engine_operations);
}

extern "C" const DomWebGlEngineOps* dom_webgl_engine_ops(void) {
    return lambda_provider_load(&webgl_engine_operations);
}

extern "C" const DomStyleEngineOps* dom_style_engine_ops(void) {
    return lambda_provider_load(&style_engine_operations);
}

extern "C" const DomHostEngineOps* dom_host_engine_ops(void) {
    return lambda_provider_load(&host_engine_operations);
}

// lower-owned catalog wrappers preserve absence without upward native imports.
#define DOM_HOST_DEFINE(result, name, parameters, arguments, absence) \
    extern "C" result dom_engine_##name parameters { \
        const DomHostEngineOps* operations = dom_host_engine_ops(); \
        return operations ? operations->name arguments : absence; \
    }
DOM_HOST_ENGINE_OPERATIONS(DOM_HOST_DEFINE)
#undef DOM_HOST_DEFINE

extern "C" const DomCollectionHostTypes* dom_collection_host_types(void) {
    return lambda_provider_load(&collection_host_types);
}

#define DOM_COLLECTION_GET(name) \
    extern "C" const void* dom_##name##_host_type(void) { \
        const DomCollectionHostTypes* types = dom_collection_host_types(); \
        return types ? types->name : nullptr; \
    }
DOM_COLLECTION_HOST_TYPES(DOM_COLLECTION_GET)
#undef DOM_COLLECTION_GET

extern "C" const DomEventHostOps* dom_event_host_ops(void) {
    return lambda_provider_load(&event_host_operations);
}

#define DOM_EVENT_DEFINE(result, name, parameters, arguments, absence) \
    extern "C" result dom_event_host_##name parameters { \
        const DomEventHostOps* operations = dom_event_host_ops(); \
        return operations ? operations->name arguments : absence; \
    }
DOM_EVENT_HOST_OPERATIONS(DOM_EVENT_DEFINE)
#undef DOM_EVENT_DEFINE

#define DOM_ENGINE_WEAK extern "C" __attribute__((weak))

DOM_ENGINE_WEAK bool dom_engine_author_template_event_live(const char* n) { (void)n; return false; }
DOM_ENGINE_WEAK void dom_engine_dispatch_author_template_participant(void* d, Item e, const char* n) {
    (void)d; (void)e; (void)n;
}
DOM_ENGINE_WEAK DocState* dom_engine_document_ensure_state(DomDocument* d, const char* o) {
    (void)d; (void)o; return nullptr;
}
DOM_ENGINE_WEAK void dom_engine_reset_wrapper_cache(void) {}
DOM_ENGINE_WEAK bool dom_engine_window_is_closed(void* u) { (void)u; return true; }
DOM_ENGINE_WEAK bool dom_engine_event_cascade_active(void) { return false; }
DOM_ENGINE_WEAK bool dom_engine_exec_command(void* d, const char* c, const char* v) {
    (void)d; (void)c; (void)v; return false;
}
DOM_ENGINE_WEAK CssFontLoad* dom_engine_css_font_load_begin(DomDocument*, const char*, size_t,
    const char*, size_t, CssFontLoadStatus* status) {
    *status = CSS_FONT_LOAD_FAILED;
    return nullptr;
}
DOM_ENGINE_WEAK CssFontLoadStatus dom_engine_css_font_load_poll(DomDocument*, CssFontLoad*) {
    return CSS_FONT_LOAD_FAILED;
}
DOM_ENGINE_WEAK bool dom_engine_css_font_load_check(const CssFontLoad*) { return false; }
DOM_ENGINE_WEAK bool dom_engine_css_font_load_face(const CssFontLoad*, size_t, CssFontLoadFaceInfo*) {
    return false;
}
DOM_ENGINE_WEAK void dom_engine_css_font_load_destroy(CssFontLoad*) {}
DOM_ENGINE_WEAK bool dom_engine_history_initialize(DomDocument* d) { (void)d; return false; }
DOM_ENGINE_WEAK int dom_engine_history_length(DomDocument* d) { (void)d; return 0; }
DOM_ENGINE_WEAK const char* dom_engine_history_scroll_restoration(DomDocument* d) { (void)d; return "auto"; }
DOM_ENGINE_WEAK bool dom_engine_history_go(DomDocument* d, int delta, RadiantHistoryTraversal* t) {
    (void)d; (void)delta; (void)t; return false;
}
DOM_ENGINE_WEAK bool dom_engine_history_set_location(DomDocument* d, const char* u, RadiantHistoryTraversal* t) {
    (void)d; (void)u; (void)t; return false;
}
DOM_ENGINE_WEAK int dom_engine_input_value_kind(const char* type) { (void)type; return 0; }
DOM_ENGINE_WEAK const char* dom_engine_input_live_value(DomElement* e) { (void)e; return nullptr; }
DOM_ENGINE_WEAK bool dom_engine_input_value_as_number(const char* t, const char* v,
                                                       double* out) {
    (void)t; (void)v; (void)out; return false;
}
DOM_ENGINE_WEAK bool dom_engine_input_set_live_value(DomElement* e, const char* v) {
    (void)e; (void)v; return false;
}
DOM_ENGINE_WEAK void dom_engine_input_reset_live_value(DomElement* e) { (void)e; }
DOM_ENGINE_WEAK bool dom_engine_input_value_sanitize(const char* t, const char* v, char* out, size_t n) {
    (void)t; (void)v; (void)out; (void)n; return false;
}
DOM_ENGINE_WEAK void dom_engine_input_value_validate(const char* t, const char* v, const char* mn,
                                                     const char* mx, const char* st,
                                                     RadiantInputValidity* out) {
    (void)t; (void)v; (void)mn; (void)mx; (void)st; (void)out;
}
DOM_ENGINE_WEAK void dom_engine_reconcile_dom_mutations(UiContext* u, DomDocument* d) { (void)u; (void)d; }
DOM_ENGINE_WEAK void* dom_engine_element_from_point(DomDocument* d, float x, float y) {
    (void)d; (void)x; (void)y; return nullptr;
}
DOM_ENGINE_WEAK void* dom_engine_subtree_element_from_point(DomElement* root, float x, float y) {
    (void)root; (void)x; (void)y; return nullptr;
}
DOM_ENGINE_WEAK bool dom_engine_hit_test_skips_subtree(DomElement* element) {
    (void)element; return false;
}
DOM_ENGINE_WEAK bool dom_engine_content_hidden_for_user_agent(DomElement* element) {
    (void)element; return false;
}
DOM_ENGINE_WEAK bool dom_engine_content_is_skipped(DomElement* element, bool include_self) {
    (void)element; (void)include_self; return false;
}
DOM_ENGINE_WEAK char* dom_engine_element_inner_text(DomElement* element) {
    (void)element; return nullptr;
}
DOM_ENGINE_WEAK void dom_engine_svg_timing_event(DomElement* target, const char* type, bool bubbles, double detail) {
    (void)target; (void)type; (void)bubbles; (void)detail;
}
DOM_ENGINE_WEAK void dom_engine_svg_timing_key(DomElement* target, const char* key) {
    (void)target; (void)key;
}
DOM_ENGINE_WEAK bool dom_engine_layout_active(DomDocument* d) { (void)d; return false; }
DOM_ENGINE_WEAK void dom_engine_resolve_scrolled_geometry(DomDocument* d) { (void)d; }
DOM_ENGINE_WEAK bool dom_engine_element_css_boxes(DomElement* e, DomCssBoxSizes* s) {
    (void)e; (void)s; return false;
}
DOM_ENGINE_WEAK bool dom_engine_element_viewport_origin(DomElement* e, float* x, float* y) {
    (void)e;
    if (x) *x = 0.0f;
    if (y) *y = 0.0f;
    return false;
}
DOM_ENGINE_WEAK bool dom_engine_attribute_has_relational_css_dependency(DomDocument* d, const char* n) {
    (void)d; (void)n; return true;
}
DOM_ENGINE_WEAK bool dom_engine_attribute_has_css_dependency(DomDocument* d, DomElement* e, const char* n) {
    (void)d; (void)e; (void)n; return true;
}
DOM_ENGINE_WEAK bool dom_engine_inline_style_has_css_dependency(DomDocument* d, DomElement* e,
        const char* old_value) {
    (void)old_value;
    return dom_engine_attribute_has_css_dependency(d, e, "style");
}
DOM_ENGINE_WEAK void dom_engine_publish_metadata_change(DomDocument* d) { (void)d; }
DOM_ENGINE_WEAK void dom_engine_sync_pseudo_state(void* v, uint32_t f, bool set) {
    (void)v; (void)f; (void)set;
}
DOM_ENGINE_WEAK bool dom_engine_set_image_source(DomElement* e, const char* s, bool* pending) {
    (void)e; (void)s; if (pending) *pending = false; return false;
}
DOM_ENGINE_WEAK bool dom_engine_image_sizes_preserve_selection(DomElement*, const char*, size_t) {
    return false;
}
DOM_ENGINE_WEAK bool dom_engine_poll_snapshot_image_work(DomDocument*) { return false; }
DOM_ENGINE_WEAK bool dom_engine_image_natural_size(DomElement* e, int* w, int* h) {
    (void)e;
    if (w) *w = 0;
    if (h) *h = 0;
    return false;
}
DOM_ENGINE_WEAK bool dom_engine_image_rendered_size(DomElement* e,int* w,int* h) {
    (void)e;(void)w;(void)h;return false;
}
DOM_ENGINE_WEAK DomImageRequestInfo dom_engine_image_request_info(DomElement* e) {
    (void)e; return {};
}
DOM_ENGINE_WEAK bool dom_engine_image_decode_request(DomElement* e, uint64_t generation) {
    (void)e; (void)generation; return false;
}
DOM_ENGINE_WEAK void dom_engine_install_animation_globals(void) {}
DOM_ENGINE_WEAK void dom_engine_animation_frame_prepare(void* d,double t,bool p) {(void)d;(void)t;(void)p;}
DOM_ENGINE_WEAK uint64_t dom_engine_frame_request(void* n, const char* e) {
    (void)n; (void)e; return 0;
}
DOM_ENGINE_WEAK uint64_t dom_engine_frame_request_once(void* n, const char* e) {
    (void)n; (void)e; return 0;
}
DOM_ENGINE_WEAK bool dom_engine_frame_cancel(void* n, uint64_t t) {
    (void)n; (void)t; return false;
}
DOM_ENGINE_WEAK bool dom_engine_window_watch(void* n, const char* e, bool enabled) {
    (void)n; (void)e; (void)enabled; return false;
}
DOM_ENGINE_WEAK uint64_t dom_engine_window_event_watermark(DomDocument* d) {
    (void)d; return 0;
}
DOM_ENGINE_WEAK void dom_engine_window_event_subscribers(DomDocument* d, const char* e, Item event, uint64_t watermark) {
    (void)d; (void)e; (void)event; (void)watermark;
}
DOM_ENGINE_WEAK bool dom_engine_history_traverse_native(void* n, int delta) {
    (void)n; (void)delta; return false;
}
DOM_ENGINE_WEAK bool dom_engine_frame_tick(DomDocument* d, double t) {
    (void)d; (void)t; return false;
}

DOM_ENGINE_WEAK int dom_engine_pointer_capture(DomElement*,int32_t,unsigned operation) { return operation==2?0:-1; }
